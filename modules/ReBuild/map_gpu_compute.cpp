// Original D3D11 compute implementation. No CUDA/HIP or vendor-specific code.
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include "modules/ReBuild/map_compiler/original_helpers/collision_hull_tree.h"
#include <windows.h>
#include "engine/shader_compile_cache.hpp"
#include <d3d11.h>
#include <d3dcompiler.h>
#include <dxgi1_6.h>
#include <wrl/client.h>
#include "modules/ReBuild/map_gpu_compute.hpp"
#include "engine/map_graphics_device.hpp"
#include "rb_compile_lumps_s3.hpp"
#include <algorithm>
#include <array>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstring>
#include <deque>
#include <stdexcept>
#include <tuple>
#include <mutex>
#include <map>
#include <limits>
#include <numeric>
#include <span>

#pragma comment(lib, "d3d11.lib")
#pragma comment(lib, "dxgi.lib")
#pragma comment(lib, "d3dcompiler.lib")
#pragma comment(lib, "advapi32.lib")

namespace rsr::map
{
namespace
{
using Microsoft::WRL::ComPtr;
void need(bool good, const char *why)
{
    if (!good)
        throw std::runtime_error(why);
}
void check(HRESULT result, const char *why)
{
    if (FAILED(result))
        throw std::runtime_error(std::string(why) + " (HRESULT " + std::to_string(static_cast<unsigned long>(result)) +
                                 ")");
}
bool finite(Vec3 p)
{
    return std::isfinite(p.x) && std::isfinite(p.y) && std::isfinite(p.z) && std::abs(p.x) <= 1e7 &&
           std::abs(p.y) <= 1e7 && std::abs(p.z) <= 1e7;
}
struct F4
{
    float x, y, z, w;
};
F4 f4(Vec3 p, float w = 0)
{
    return {float(p.x), float(p.y), float(p.z), w};
}
F4 f4_low(Vec3 p)
{
    return f4({p.x - float(p.x), p.y - float(p.y), p.z - float(p.z)});
}
struct GpuTriangle
{
    F4 a, b, c, center, normal;
};
struct GpuLight
{
    F4 position, color, falloff; // falloff: see gpu_falloff
    F4 axis, cone;               // axis: direction the light travels, outer cosine; cone: environment_lights::cone_shape
};
struct GpuNode
{
    std::array<float, 4> low_x, high_x, low_y, high_y, low_z, high_z;
    std::array<std::uint32_t, 4> child, type;
};
struct GpuPrimitive
{
    std::uint32_t first, count, pad0{}, pad1{};
};
struct GpuOutput
{
    F4 color;
    std::uint32_t nearest, status, pad0, pad1;
};
struct Constants
{
    std::uint32_t triangles, lights, nodes, primitives, first, batch, first_light, light_batch;
};
static_assert(sizeof(GpuTriangle) == 80 && sizeof(GpuLight) == 80 && sizeof(GpuNode) == 128 &&
              sizeof(GpuPrimitive) == 16 && sizeof(GpuOutput) == 32 && sizeof(Constants) == 32);
const char shader_source[] = R"HLSL(
struct Triangle {float4 a,b,c,center,normal;};
struct Light {float4 position,color,falloff,axis,cone;};
struct Node {float4 lowX,highX,lowY,highY,lowZ,highZ;uint4 child,type;};
struct Primitive {uint first,count,pad0,pad1;};
struct Result {float4 color;uint nearest,status,pad0,pad1;};
StructuredBuffer<Triangle> triangles : register(t0);
StructuredBuffer<Light> lights : register(t1);
StructuredBuffer<Node> nodes : register(t2);
StructuredBuffer<Primitive> primitives : register(t3);
RWStructuredBuffer<Result> results : register(u0);
cbuffer Limits : register(b0) {
    uint triangleCount,lightCount,nodeCount,primitiveCount,firstTriangle,batchCount,firstLight,lightBatch;};
bool intersects(Triangle tri,float3 origin,float3 direction,float maximum){
 float3 e1=tri.b.xyz-tri.a.xyz,e2=tri.c.xyz-tri.a.xyz;
 float3 h=cross(direction,e2);float det=dot(e1,h);
 if(abs(det)<1e-10)return false;
 float inv=1/det;float3 s=origin-tri.a.xyz;float u=dot(s,h)*inv;
 if(u<0||u>1)return false;
 float3 q=cross(s,e1);float v=dot(direction,q)*inv;
 if(v<0||u+v>1)return false;
 float t=dot(e2,q)*inv;return t>1e-4&&t<maximum-1e-4;
}
bool boundsHit(Node node,uint slot,float3 origin,float3 direction,float distance){
 float3 lo=float3(node.lowX[slot],node.lowY[slot],node.lowZ[slot]);
 float3 hi=float3(node.highX[slot],node.highY[slot],node.highZ[slot]);
 float lower=0,upper=distance;
 [unroll]for(uint axis=0;axis<3;++axis){
  if(abs(direction[axis])<1e-15){if(origin[axis]<lo[axis]||origin[axis]>hi[axis])return false;}
  else{float a=(lo[axis]-origin[axis])/direction[axis],b=(hi[axis]-origin[axis])/direction[axis];
      lower=max(lower,min(a,b));upper=min(upper,max(a,b));if(lower>upper)return false;}
 }
 return true;
}
// 0 clear, 1 blocked, 2 invalid traversal. All bounds are admitted on CPU too.
uint blocked(float3 origin,float3 direction,float distance,uint ignored){
 if(nodeCount==0)return 0;
 uint stack[STACK_DEPTH];uint size=1,visited=0;stack[0]=0;
 [loop]while(size){uint at=stack[--size];if(at>=nodeCount||++visited>nodeCount)return 2;Node node=nodes[at];
  [unroll]for(uint slot=0;slot<4;++slot){uint kind=node.type[slot],child=node.child[slot];
   if(kind==1||!boundsHit(node,slot,origin,direction,distance))continue;
   if(kind==0){if(size>=STACK_DEPTH)return 2;stack[size++]=child;}
   else{if(kind!=8||child>=primitiveCount)return 2;Primitive primitive=primitives[child];
    if(primitive.first>triangleCount||primitive.count>triangleCount-primitive.first)return 2;
    [loop]for(uint j=primitive.first;j<primitive.first+primitive.count;++j)
        if(j!=ignored&&intersects(triangles[j],origin,direction,distance))return 1;
   }
  }
 }
 return 0;
}
// worldlights::attenuation. falloff.w: 0 = constant y, quadratic x; 1 = half bright, 2 = inverse square, both with
// x = 1 / range^2, y = linear factor, z = color scale.
float attenuation(float4 falloff,float d2){
 if(falloff.w==0)return falloff.z/(falloff.y+d2*falloff.x);
 if(falloff.w==1){float t2=min(1,max(d2,1)*falloff.x);return falloff.z*max(0,1-falloff.y*sqrt(t2)-(1-falloff.y)*t2);}
 float t=d2*falloff.x,window=max(0,1-t*t);return falloff.z*window*window/(d2+1);
}
// worldlights::cone_weight. cone.x is 0 for a light without a cone.
float coneWeight(Light light,float3 direction){
 if(light.cone.x==0)return 1;
 float c=saturate((-dot(light.axis.xyz,direction)-light.axis.w)*light.cone.x);return lerp(c,c*c,light.cone.y);
}
[numthreads(64,1,1)]void main(uint3 dispatch:SV_DispatchThreadID){
 if(dispatch.x>=batchCount)return;uint receiver=firstTriangle+dispatch.x;if(receiver>=triangleCount)return;
 // Lights arrive in index order over 1 or more dispatches, so the sum does not depend on the split.
 // color.w is the squared distance of the nearest light so far.
 Result result=results[receiver];
 if(firstLight==0){result.color=float4(0,0,0,3.402823e38);result.nearest=0xffffffff;result.status=result.pad0=result.pad1=0;}
 if(result.status!=0)return;
 Triangle tri=triangles[receiver];float3 origin=tri.center.xyz,normal=tri.normal.xyz;
 uint endLight=min(lightCount,firstLight+lightBatch);
 [loop]for(uint index=firstLight;index<endLight;++index){
  Light light=lights[index];float3 delta=light.position.xyz-origin;float d2=dot(delta,delta),distance=sqrt(d2);
  if(distance<1e-8)continue;float3 direction=delta/distance;float cosine=dot(direction,normal);if(cosine<=0)continue;
  float energy=light.position.w*cosine*coneWeight(light,direction)*attenuation(light.falloff,d2);if(energy<=0)continue;
  uint visibility=blocked(origin,direction,distance,receiver);if(visibility==2){result.status=1;break;}
  if(visibility==1)continue;
  result.color.xyz+=energy*light.color.xyz;
  if(d2<result.color.w){result.color.w=d2;result.nearest=index;}
 }
 results[receiver]=result;
}
)HLSL";
F4 gpu_falloff(const worldlights::AuthoredLight &light)
{
    const auto &curve = bsp::s3_lumps::profile();
    if (!(light.radius > 0))
        return {curve.light_quadratic, curve.light_constant, 1, 0};
    return {float(1 / (light.radius * light.radius)), float(worldlights::half_bright_linear(light.half_fraction)),
            float(worldlights::color_scale(light)), light.inverse_square ? 2.f : 1.f};
}
std::string utf8(const wchar_t *text)
{
    auto count = WideCharToMultiByte(CP_UTF8, 0, text, -1, nullptr, 0, nullptr, nullptr);
    if (count <= 1)
        return {};
    std::string result(std::size_t(count), 0);
    WideCharToMultiByte(CP_UTF8, 0, text, -1, result.data(), count, nullptr, nullptr);
    result.pop_back();
    return result;
}
struct Device
{
    MapComputeDeviceLease lease; // pooled device; returns (state cleared) after every resource below is released
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> context;
    DXGI_ADAPTER_DESC1 desc{};
};
Device make_device(const MapGpuComputeOptions &)
{
    Device result;
    result.lease = lease_map_compute_device(D3D11_CREATE_DEVICE_SINGLETHREADED);
    result.device = result.lease.gpu.device;
    result.context = result.lease.gpu.context;
    result.desc = result.lease.gpu.description;
    return result;
}
// D3D11 maximum size of one resource: min(max(128 MiB, 0.25 x dedicated VRAM), 2048 MiB)
// (D3D11_REQ_RESOURCE_SIZE_IN_MEGABYTES_EXPRESSION_A/B/C_TERM), also bounded by UINT ByteWidth.
std::size_t resource_limit(const Device &device)
{
    const double mib = (std::min)((std::max)(double(D3D11_REQ_RESOURCE_SIZE_IN_MEGABYTES_EXPRESSION_A_TERM),
                                             double(D3D11_REQ_RESOURCE_SIZE_IN_MEGABYTES_EXPRESSION_B_TERM) *
                                                 double(device.desc.DedicatedVideoMemory) / (1024. * 1024.)),
                                  double(D3D11_REQ_RESOURCE_SIZE_IN_MEGABYTES_EXPRESSION_C_TERM));
    return std::size_t((std::min<double>)(mib * 1024. * 1024., double((std::numeric_limits<UINT>::max)())));
}
// Memory the adapter can place resources in: dedicated video plus shared system memory.
std::size_t adapter_memory(const Device &device)
{
    const std::uint64_t total = std::uint64_t(device.desc.DedicatedVideoMemory) + device.desc.DedicatedSystemMemory +
                                device.desc.SharedSystemMemory;
    return total ? std::size_t((std::min<std::uint64_t>)(total, (std::numeric_limits<std::size_t>::max)()))
                 : (std::numeric_limits<std::size_t>::max)();
}
template <class T>
ComPtr<ID3D11ShaderResourceView> input_buffer(Device &device, const std::vector<T> &values, std::size_t &bytes)
{
    const std::size_t count = (std::max<std::size_t>)(1, values.size()), total = adapter_memory(device);
    need(count <= resource_limit(device) / sizeof(T),
         "GPU input buffer exceeds the D3D11 resource size limit of this adapter");
    need(bytes <= total && count * sizeof(T) <= total - bytes, "GPU input buffers exceed this adapter's memory");
    bytes += count * sizeof(T);
    T empty{};
    D3D11_BUFFER_DESC desc{};
    desc.ByteWidth = UINT(count * sizeof(T));
    desc.Usage = D3D11_USAGE_IMMUTABLE;
    desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    desc.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;
    desc.StructureByteStride = sizeof(T);
    D3D11_SUBRESOURCE_DATA data{};
    data.pSysMem = values.empty() ? &empty : values.data();
    ComPtr<ID3D11Buffer> buffer;
    check(device.device->CreateBuffer(&desc, &data, &buffer), "Create bounded GPU input");
    D3D11_SHADER_RESOURCE_VIEW_DESC view{};
    view.Format = DXGI_FORMAT_UNKNOWN;
    view.ViewDimension = D3D11_SRV_DIMENSION_BUFFER;
    view.Buffer.NumElements = UINT(count);
    ComPtr<ID3D11ShaderResourceView> result;
    check(device.device->CreateShaderResourceView(buffer.Get(), &view, &result), "Create GPU input view");
    return result;
}
// Returns the traversal stack depth the shader needs (same push order as the shader;
// the shader pushes a subset of these children, so this bounds its stack).
template <class Tree> std::size_t validate_tree(const Tree &scene, std::size_t triangles)
{
    need(scene.collision_bvh.size() <= (std::numeric_limits<std::uint32_t>::max)() &&
             scene.collision_primitives.size() <= (std::numeric_limits<std::uint32_t>::max)(),
         "GPU visibility tree exceeds 32-bit shader indices");
    need(std::isfinite(scene.collision_quantum) && scene.collision_quantum > 0 && scene.collision_quantum <= 1e7,
         "Invalid GPU visibility quantization");
    for (auto &primitive : scene.collision_primitives)
        need(primitive.first_triangle <= triangles &&
                 primitive.triangle_count <= triangles - primitive.first_triangle,
             "GPU visibility primitive range invalid");
    if (scene.collision_bvh.empty())
        return 1;
    std::vector<std::uint32_t> stack{0};
    std::size_t depth = 1;
    std::vector<bool> visited(scene.collision_bvh.size());
    while (!stack.empty())
    {
        auto index = stack.back();
        stack.pop_back();
        need(index < visited.size() && !visited[index],
             "GPU visibility tree contains a cycle, repeated node or invalid child");
        visited[index] = true;
        const auto &node = scene.collision_bvh[index];
        std::array<int, 4> types = {node.childType0, node.childType1, node.childType2, node.childType3};
        std::array<std::uint32_t, 4> children = {node.index0, node.index1, node.index2, node.index3};
        for (std::size_t slot = 0; slot < 4; ++slot)
        {
            need(types[slot] == 0 || types[slot] == 1 || types[slot] == 8, "Unsupported GPU visibility child type");
            if (types[slot] == 1)
                continue;
            for (std::size_t axis = 0; axis < 3; ++axis)
                need(node.bounds[axis * 8 + slot] <= node.bounds[axis * 8 + 4 + slot],
                     "Inverted active GPU visibility bounds");
            if (types[slot] == 0)
            {
                stack.push_back(children[slot]);
                depth = (std::max)(depth, stack.size());
            }
            else
                need(children[slot] < scene.collision_primitives.size(), "GPU visibility primitive index invalid");
        }
    }
    need(std::all_of(visited.begin(), visited.end(), [](bool value) { return value; }),
         "GPU visibility tree has unreachable nodes");
    return depth;
}
// Dequantized BVH in the shader layout. Callers run validate_tree first.
template <class Tree> std::vector<GpuNode> gpu_nodes(const Tree &scene)
{
    std::vector<GpuNode> nodes;
    nodes.reserve(scene.collision_bvh.size());
    for (auto &node : scene.collision_bvh)
    {
        GpuNode n{};
        std::array<float, 4> *fields[] = {&n.low_x, &n.high_x, &n.low_y, &n.high_y, &n.low_z, &n.high_z};
        for (std::size_t group = 0; group < 6; ++group)
            for (std::size_t slot = 0; slot < 4; ++slot)
                (*fields[group])[slot] = float(node.bounds[group * 4 + slot] * scene.collision_quantum);
        n.child = {node.index0, node.index1, node.index2, node.index3};
        n.type = {std::uint32_t(node.childType0), std::uint32_t(node.childType1), std::uint32_t(node.childType2),
                  std::uint32_t(node.childType3)};
        nodes.push_back(n);
    }
    return nodes;
}
template <class Tree> std::vector<GpuPrimitive> gpu_primitives(const Tree &scene)
{
    std::vector<GpuPrimitive> primitives;
    primitives.reserve(scene.collision_primitives.size());
    for (auto &p : scene.collision_primitives)
        primitives.push_back({std::uint32_t(p.first_triangle), std::uint32_t(p.triangle_count)});
    return primitives;
}
// Shape of the ray tree above its leaves.
//
// A leaf keeps the box the collision tree builder gives it, and the box of a branch is the exact union of the boxes
// below it (integers on the collision grid, so nothing rounds). The CPU box test passes a box whenever it passes one
// inside it, so a ray reaches a leaf exactly when it meets that leaf's own box, however the leaves are grouped. The GPU
// proves a ray clear or blocked box by box along the path it took and leaves every other ray to the CPU, which holds
// for any grouping as well. The grouping therefore changes what a ray costs and never what it finds, and it is chosen
// for cost: a ray enters a box in proportion to its surface, so each split takes, of the planes between even slices
// along the 3 axes, the one with the least surface x leaves on its 2 sides (the surface area heuristic). Splits then
// fold into the 4 slots of a node, largest box first.
class RayTreeBuilder
{
  public:
    struct Box
    {
        std::array<std::int16_t, 3> low{}, high{};
        bool operator==(const Box &) const = default;
    };
    RayTreeBuilder(std::vector<Box> leaves, const ParallelOptions &workers)
        : leaves_(std::move(leaves)), workers_(workers)
    {
    }
    std::vector<CompileBvhNode> build()
    {
        const std::size_t count = leaves_.size();
        if (!count)
            return {};
        need(count - 1 <= ApexCollision::MaxChildIndex, "Ray tree has more leaves than its nodes can index");
        order_.resize(count);
        std::iota(order_.begin(), order_.end(), std::uint32_t{});
        forks_.resize(2 * count - 1);
        // Twice the depth of an even tree, the bound introsort uses. Ranges below it are halved, which ends within
        // that depth once more, so the stack of a ray grows with the logarithm of the leaves whatever the map holds.
        depth_limit_ = 2 * unsigned(std::bit_width(count - 1));
        if (count == 1)
            forks_[0] = {leaves_[0], 0};
        else
            grow();
        auto nodes = fold();
        verify(nodes);
        return nodes;
    }

  private:
    static constexpr std::size_t slices = 16;
    // Leaves of 1 job of a pass over a range; a shorter pass costs less than handing it out.
    static constexpr std::size_t pass_leaves = std::size_t(1) << 14;
    static constexpr std::size_t no_axis = 3;
    struct Span // box of boxes, or of points
    {
        std::array<std::int32_t, 3> low, high;
        Span()
        {
            low.fill((std::numeric_limits<std::int32_t>::max)());
            high.fill((std::numeric_limits<std::int32_t>::min)());
        }
        void add(const std::array<std::int32_t, 3> &from, const std::array<std::int32_t, 3> &to)
        {
            for (std::size_t axis = 0; axis < 3; ++axis)
            {
                low[axis] = (std::min)(low[axis], from[axis]);
                high[axis] = (std::max)(high[axis], to[axis]);
            }
        }
        void add(const Box &leaf)
        {
            add({leaf.low[0], leaf.low[1], leaf.low[2]}, {leaf.high[0], leaf.high[1], leaf.high[2]});
        }
        void add(const Span &other) // an empty one adds nothing
        {
            add(other.low, other.high);
        }
        Box bounds() const // of a span that holds a box
        {
            Box out;
            for (std::size_t axis = 0; axis < 3; ++axis)
            {
                out.low[axis] = std::int16_t(low[axis]);
                out.high[axis] = std::int16_t(high[axis]);
            }
            return out;
        }
        // Half the surface of a span that holds a box, in grid units: the share of rays that enter it. Times the most
        // leaves the node format indexes, it stays within 64 bits.
        std::int64_t area() const
        {
            const std::int64_t x = std::int64_t(high[0]) - low[0], y = std::int64_t(high[1]) - low[1],
                               z = std::int64_t(high[2]) - low[2];
            return x * y + y * z + z * x;
        }
    };
    static std::int64_t area(const Box &leaf)
    {
        Span span;
        span.add(leaf);
        return span.area();
    }
    // Twice the centre of a leaf along an axis, which keeps it whole.
    static std::int32_t centre(const Box &leaf, std::size_t axis)
    {
        return std::int32_t(leaf.low[axis]) + leaf.high[axis];
    }
    struct Reach // box of a range, and where the centres of its leaves lie
    {
        Span box, centres;
        void add(const Box &leaf)
        {
            box.add(leaf);
            const std::array<std::int32_t, 3> at{centre(leaf, 0), centre(leaf, 1), centre(leaf, 2)};
            centres.add(at, at);
        }
        void merge(const Reach &other)
        {
            box.add(other.box);
            centres.add(other.centres);
        }
        std::size_t longest() const // no_axis when every centre is the same
        {
            std::size_t axis = no_axis;
            std::int32_t most = 0;
            for (std::size_t a = 0; a < 3; ++a)
                if (centres.high[a] - centres.low[a] > most)
                {
                    most = centres.high[a] - centres.low[a];
                    axis = a;
                }
            return axis;
        }
    };
    struct Cut // leaves whose slice along the axis lies below at go to the left part
    {
        bool found{};
        std::size_t axis{}, at{};
        std::int32_t first{}, width{1};
        std::size_t slice(std::int32_t value) const
        {
            return std::size_t(std::int64_t(value - first) * std::int64_t(slices) / width);
        }
    };
    struct Slices
    {
        std::array<std::array<Span, slices>, 3> box;
        std::array<std::array<std::uint32_t, slices>, 3> leaves{};
        void merge(const Slices &other)
        {
            for (std::size_t axis = 0; axis < 3; ++axis)
                for (std::size_t slice = 0; slice < slices; ++slice)
                {
                    box[axis][slice].add(other.box[axis][slice]);
                    leaves[axis][slice] += other.leaves[axis][slice];
                }
        }
    };
    // Node of the tree of splits. A range of n leaves fills 2n - 1 of them: its own, those of its left part, then those
    // of its right part. Every range so knows where its nodes go, and ranges are split in any order, on any worker.
    struct Fork
    {
        Box box;
        std::uint32_t left{}; // leaves of the left part; of a range of 1 leaf, the leaf
    };
    struct Range
    {
        std::uint32_t fork, first, end;
        unsigned depth;
    };
    struct Part // a subtree of splits: its fork and how many leaves it holds
    {
        std::uint32_t fork{}, leaves{};
    };
    Part left(Part part) const
    {
        return {part.fork + 1, forks_[part.fork].left};
    }
    Part right(Part part) const
    {
        const auto before = forks_[part.fork].left;
        return {part.fork + 2 * before, part.leaves - before};
    }
    // pass(first, end, sum) over a range: in pieces on the workers when asked and long enough, summed in order. Sums
    // hold counts and bounds only, so they do not depend on the pieces.
    template <class Sum, class Pass>
    Sum sweep(std::uint32_t first, std::uint32_t end, bool spread, const Pass &pass) const
    {
        Sum total;
        const std::size_t size = end - first, pieces = spread ? (size + pass_leaves - 1) / pass_leaves : 1;
        if (pieces < 2)
        {
            pass(first, end, total);
            return total;
        }
        std::vector<Sum> parts(pieces);
        const auto stats = map_parallel_for(pieces, workers_, [&](std::size_t piece) {
            const std::size_t from = first + piece * pass_leaves;
            Sum sum; // summed on the worker and stored once: neighbouring parts share cache lines
            pass(std::uint32_t(from), std::uint32_t((std::min)(std::size_t(end), from + pass_leaves)), sum);
            parts[piece] = sum;
        });
        need(stats.completed == pieces, "Ray tree build did not finish");
        for (const auto &part : parts)
            total.merge(part);
        return total;
    }
    Cut best_cut(const Range &range, const Reach &reach, bool spread) const
    {
        std::array<Cut, 3> cuts;
        if (reach.longest() == no_axis)
            return {};
        for (std::size_t axis = 0; axis < 3; ++axis)
            if (reach.centres.high[axis] > reach.centres.low[axis])
                cuts[axis] = {true, axis, 0, reach.centres.low[axis],
                              reach.centres.high[axis] - reach.centres.low[axis] + 1};
        const auto sliced =
            sweep<Slices>(range.first, range.end, spread, [&](std::uint32_t from, std::uint32_t to, Slices &sum) {
                for (auto at = from; at < to; ++at)
                {
                    const auto &leaf = leaves_[order_[at]];
                    for (std::size_t axis = 0; axis < 3; ++axis)
                        if (cuts[axis].found)
                        {
                            const auto bin = cuts[axis].slice(centre(leaf, axis));
                            sum.box[axis][bin].add(leaf);
                            ++sum.leaves[axis][bin];
                        }
                }
            });
        // The lowest and the highest centre lie in different slices, so an axis with a cut has a plane with leaves on
        // both sides. The first of equal planes is taken: the tree is the same on every run and every machine.
        Cut best;
        std::int64_t least = (std::numeric_limits<std::int64_t>::max)();
        const std::uint32_t size = range.end - range.first;
        for (std::size_t axis = 0; axis < 3; ++axis)
        {
            if (!cuts[axis].found)
                continue;
            std::array<std::int64_t, slices> above_cost{};
            Span above;
            std::uint32_t behind = 0;
            for (std::size_t slice = slices - 1; slice > 0; --slice)
            {
                above.add(sliced.box[axis][slice]);
                behind += sliced.leaves[axis][slice];
                above_cost[slice] = behind ? above.area() * behind : 0;
            }
            Span below;
            std::uint32_t before = 0;
            for (std::size_t slice = 1; slice < slices; ++slice)
            {
                below.add(sliced.box[axis][slice - 1]);
                before += sliced.leaves[axis][slice - 1];
                if (!before || before == size)
                    continue;
                if (const auto cost = below.area() * before + above_cost[slice]; cost < least)
                {
                    least = cost;
                    best = cuts[axis];
                    best.at = slice;
                }
            }
        }
        return best;
    }
    // Divides a range of 2 or more leaves, writes its fork and returns where its right part starts.
    std::uint32_t split(const Range &range, bool spread)
    {
        const auto reach =
            sweep<Reach>(range.first, range.end, spread, [&](std::uint32_t from, std::uint32_t to, Reach &sum) {
                for (auto at = from; at < to; ++at)
                    sum.add(leaves_[order_[at]]);
            });
        const std::uint32_t size = range.end - range.first;
        const auto begin = order_.begin() + std::ptrdiff_t(range.first);
        const auto end = order_.begin() + std::ptrdiff_t(range.end);
        auto middle = begin + std::ptrdiff_t(size / 2);
        if (size > 2) // 2 leaves part in 1 way
        {
            const Cut cut = range.depth < depth_limit_ ? best_cut(range, reach, spread) : Cut{};
            if (cut.found)
                middle = std::partition(begin, end, [&](std::uint32_t leaf) {
                    return cut.slice(centre(leaves_[leaf], cut.axis)) < cut.at;
                });
            else if (const auto axis = reach.longest(); axis != no_axis)
                // Halves, along the axis the centres spread most; equal centres keep the order of the leaves.
                std::nth_element(begin, middle, end, [&](std::uint32_t a, std::uint32_t b) {
                    const auto at_a = centre(leaves_[a], axis), at_b = centre(leaves_[b], axis);
                    return at_a != at_b ? at_a < at_b : a < b;
                });
        }
        const auto before = std::uint32_t(middle - begin);
        forks_[range.fork] = {reach.box.bounds(), before};
        return range.first + before;
    }
    void grow(Range root)
    {
        std::vector<Range> open{root};
        while (!open.empty())
        {
            const auto range = open.back();
            open.pop_back();
            if (range.end - range.first == 1)
            {
                const auto leaf = order_[range.first];
                forks_[range.fork] = {leaves_[leaf], leaf};
                continue;
            }
            const auto middle = split(range, false);
            open.push_back({range.fork + 1, range.first, middle, range.depth + 1});
            open.push_back({range.fork + 2 * (middle - range.first), middle, range.end, range.depth + 1});
        }
    }
    void grow()
    {
        // The longest ranges are split here, their passes on all workers, until every worker has several subtrees to
        // grow. How the work is shared does not reach the tree: a range is split the same way wherever that happens.
        const std::size_t cpus = (std::max)(1u, map_available_cpus());
        const std::size_t share = (std::max)(pass_leaves, leaves_.size() / (cpus * 8));
        std::vector<Range> ranges{Range{0, 0, std::uint32_t(leaves_.size()), 0}};
        for (;;)
        {
            const auto longest = std::max_element(ranges.begin(), ranges.end(), [](const Range &a, const Range &b) {
                return a.end - a.first < b.end - b.first;
            });
            if (longest->end - longest->first <= share)
                break;
            const Range range = *longest;
            const auto middle = split(range, true);
            *longest = {range.fork + 1, range.first, middle, range.depth + 1};
            ranges.push_back({range.fork + 2 * (middle - range.first), middle, range.end, range.depth + 1});
        }
        const auto stats = map_parallel_for(ranges.size(), workers_, [&](std::size_t job) { grow(ranges[job]); });
        need(stats.completed == ranges.size(), "Ray tree build did not finish");
    }
    static void set_child(CompileBvhNode &node, std::size_t slot, int type, std::uint32_t index)
    {
        int *const types[4]{&node.childType0, &node.childType1, &node.childType2, &node.childType3};
        std::uint32_t *const indices[4]{&node.index0, &node.index1, &node.index2, &node.index3};
        *types[slot] = type;
        *indices[slot] = index;
    }
    // Nodes of 4 slots from the tree of splits: a node starts as 1 split and opens its largest part until it holds 4.
    // A node comes before the nodes below it.
    std::vector<CompileBvhNode> fold() const
    {
        std::vector<CompileBvhNode> nodes;
        struct Waiting
        {
            Part part;
            std::uint32_t parent;
            std::size_t slot;
        };
        std::vector<Waiting> waiting;
        const auto open = [&](Part part) {
            if (nodes.size() > ApexCollision::MaxChildIndex)
                throw std::length_error("Inline collision BVH node index exceeds 24 bits");
            const auto index = std::uint32_t(nodes.size());
            std::array<Part, 4> parts{};
            std::size_t held = 0;
            if (part.leaves == 1) // the tree of 1 leaf
                parts[held++] = part;
            else
            {
                parts[held++] = left(part);
                parts[held++] = right(part);
            }
            while (held < 4)
            {
                std::size_t largest = held;
                std::int64_t most = -1;
                for (std::size_t slot = 0; slot < held; ++slot)
                    if (parts[slot].leaves > 1)
                        if (const auto size = area(forks_[parts[slot].fork].box); size > most)
                        {
                            most = size;
                            largest = slot;
                        }
                if (largest == held)
                    break;
                const auto opened = parts[largest];
                for (std::size_t slot = held; slot > largest + 1; --slot)
                    parts[slot] = parts[slot - 1];
                parts[largest] = left(opened);
                parts[largest + 1] = right(opened);
                ++held;
            }
            CompileBvhNode node;
            for (std::size_t slot = 0; slot < 4; ++slot)
            {
                if (slot >= held)
                {
                    // Strictly inverted bounds, as the collision tree builder marks an empty slot.
                    for (std::size_t axis = 0; axis < 3; ++axis)
                    {
                        node.bounds[axis * 8 + slot] = 1;
                        node.bounds[axis * 8 + 4 + slot] = -1;
                    }
                    set_child(node, slot, 1, 0); // NONE
                    continue;
                }
                const auto &fork = forks_[parts[slot].fork];
                for (std::size_t axis = 0; axis < 3; ++axis)
                {
                    node.bounds[axis * 8 + slot] = fork.box.low[axis];
                    node.bounds[axis * 8 + 4 + slot] = fork.box.high[axis];
                }
                if (parts[slot].leaves == 1)
                    set_child(node, slot, 8, fork.left); // CONVEXHULL: index of the leaf
                else
                {
                    set_child(node, slot, 0, 0); // NODE: its index follows when it is opened
                    waiting.push_back({parts[slot], index, slot});
                }
            }
            nodes.push_back(node);
            return index;
        };
        open(Part{0, std::uint32_t(leaves_.size())});
        while (!waiting.empty())
        {
            const auto next = waiting.back();
            waiting.pop_back();
            const auto index = open(next.part);
            set_child(nodes[next.parent], next.slot, 0, index);
        }
        return nodes;
    }
    // The 2 facts every answer of the tree rests on: each leaf lies under exactly 1 slot, with its own box, and each
    // branch slot holds the exact union of the node it names.
    void verify(const std::vector<CompileBvhNode> &nodes) const
    {
        std::vector<Span> whole(nodes.size());
        std::vector<std::uint8_t> held(leaves_.size()), entered(nodes.size());
        std::size_t leaves = 0, branches = 0;
        for (std::size_t index = nodes.size(); index--;) // a node comes before the nodes below it
        {
            const auto &node = nodes[index];
            const int types[4]{node.childType0, node.childType1, node.childType2, node.childType3};
            const std::uint32_t children[4]{node.index0, node.index1, node.index2, node.index3};
            for (std::size_t slot = 0; slot < 4; ++slot)
            {
                if (types[slot] == 1)
                    continue;
                Box box;
                for (std::size_t axis = 0; axis < 3; ++axis)
                {
                    box.low[axis] = node.bounds[axis * 8 + slot];
                    box.high[axis] = node.bounds[axis * 8 + 4 + slot];
                }
                const auto child = children[slot];
                if (types[slot] == 8)
                {
                    need(child < leaves_.size() && !held[child] && box == leaves_[child], "Ray tree leaf is misplaced");
                    held[child] = 1;
                    ++leaves;
                }
                else
                {
                    need(types[slot] == 0 && child > index && child < nodes.size() && !entered[child] &&
                             box == whole[child].bounds(),
                         "Ray tree branch is misplaced");
                    entered[child] = 1;
                    ++branches;
                }
                whole[index].add(box);
            }
        }
        need(leaves == leaves_.size() && branches + 1 == nodes.size(), "Ray tree is incomplete");
    }

    std::vector<Box> leaves_;
    ParallelOptions workers_;
    std::vector<std::uint32_t> order_; // leaves, each range in the order its splits left them
    std::vector<Fork> forks_;
    unsigned depth_limit_{};
};
}
MapRayTree make_ray_tree(const CompileResult &scene, const ParallelOptions &workers)
{
    MapRayTree tree;
    tree.collision_quantum = scene.collision_quantum;
    std::size_t total = 0;
    for (const auto &primitive : scene.collision_primitives)
    {
        need(primitive.first_triangle <= scene.world_triangles.size() &&
                 primitive.triangle_count <= scene.world_triangles.size() - primitive.first_triangle,
             "Invalid ray tree triangle span");
        total += primitive.triangle_count;
    }
    // A leaf takes more than 1 triangle only when the node format could not index them all.
    std::size_t step = 1;
    auto leaves = [&] {
        std::size_t count = 0;
        for (const auto &primitive : scene.collision_primitives)
            count += (primitive.triangle_count + step - 1) / step;
        return count;
    };
    while (step < total && leaves() > ApexCollision::MaxChildIndex)
        step *= 2;
    tree.collision_primitives.reserve(leaves());
    for (const auto &primitive : scene.collision_primitives)
        for (std::size_t first = 0; first < primitive.triangle_count; first += step)
            tree.collision_primitives.push_back(
                {primitive.first_triangle + first, (std::min)(step, primitive.triangle_count - first)});
    const std::size_t count = tree.collision_primitives.size();
    if (!count)
        return tree;
    // The box of a leaf is the one the collision tree builder (collision_hull_tree.h) gives a slot of 1 hull: the same
    // float bounds, the same floor and ceil onto the collision grid, and the same refusals in the same order.
    const float inverse = float(1 / scene.collision_quantum);
    if (!std::isfinite(inverse) || inverse <= 0)
        throw std::invalid_argument("Invalid inline collision BVH scale");
    ParallelOptions passes; // a few kilobytes per worker, and no cancel flag: a tree is whole or absent
    passes.workers = workers.workers;
    // 1 quantum of room on every side: a ray through the seam of 2 triangles must not round past both boxes, and the
    // GPU can then prove that it entered the box of a flat triangle.
    const double room = scene.collision_quantum;
    std::vector<RayTreeBuilder::Box> boxes(count);
    constexpr std::size_t piece = std::size_t(1) << 14; // leaves of 1 job; fewer cost less than handing them out
    const std::size_t pieces = (count + piece - 1) / piece;
    // Per job, what the builder refuses: the first leaf without finite bounds, and whether a box leaves the grid.
    std::vector<std::size_t> invalid(pieces, count);
    std::vector<std::uint8_t> beyond(pieces);
    const auto stats = map_parallel_for(pieces, passes, [&](std::size_t job) {
        for (std::size_t k = job * piece, last = (std::min)(count, (job + 1) * piece); k < last; ++k)
        {
            const auto &leaf = tree.collision_primitives[k];
            std::array<double, 3> lo, hi;
            lo.fill(std::numeric_limits<double>::infinity());
            hi.fill(-std::numeric_limits<double>::infinity());
            for (std::size_t j = leaf.first_triangle; j < leaf.first_triangle + leaf.triangle_count; ++j)
                for (const auto &vertex : scene.world_triangles[j].vertices)
                {
                    const double at[3]{vertex.position.x, vertex.position.y, vertex.position.z};
                    for (std::size_t axis = 0; axis < 3; ++axis)
                    {
                        lo[axis] = (std::min)(lo[axis], at[axis]);
                        hi[axis] = (std::max)(hi[axis], at[axis]);
                    }
                }
            std::array<float, 3> low, high;
            bool valid = true;
            for (std::size_t axis = 0; axis < 3; ++axis)
            {
                low[axis] = float(lo[axis] - room);
                high[axis] = float(hi[axis] + room);
                valid = valid && std::isfinite(low[axis]) && std::isfinite(high[axis]) && low[axis] <= high[axis];
            }
            if (!valid)
            {
                invalid[job] = (std::min)(invalid[job], k);
                continue;
            }
            for (std::size_t axis = 0; axis < 3; ++axis)
            {
                const double from = std::floor(double(low[axis]) * inverse);
                const double to = std::ceil(double(high[axis]) * inverse);
                if (from < (std::numeric_limits<std::int16_t>::min)() ||
                    from > (std::numeric_limits<std::int16_t>::max)() ||
                    to < (std::numeric_limits<std::int16_t>::min)() || to > (std::numeric_limits<std::int16_t>::max)())
                    beyond[job] = 1;
                else
                {
                    boxes[k].low[axis] = static_cast<std::int16_t>(from);
                    boxes[k].high[axis] = static_cast<std::int16_t>(to);
                }
            }
        }
    });
    need(stats.completed == pieces, "Ray tree staging did not finish");
    if (const auto first = *std::min_element(invalid.begin(), invalid.end());
        first < count && first <= ApexCollision::MaxChildIndex)
        throw std::invalid_argument("Invalid inline collision hull bounds");
    if (count - 1 > ApexCollision::MaxChildIndex)
        throw std::length_error("Inline collision hull offset exceeds 24 bits");
    if (std::find(beyond.begin(), beyond.end(), std::uint8_t(1)) != beyond.end())
        throw std::length_error("Inline collision BVH bounds exceed int16 range");
    tree.collision_bvh = RayTreeBuilder(std::move(boxes), passes).build();
    return tree;
}
bool compute_map_preview_lighting_gpu(const CompileResult &scene, const MapGpuComputeOptions &options,
                                      MapGpuLightingResult &output, std::string &error)
{
    error.clear();
    try
    {
        const auto started = std::chrono::steady_clock::now();
        need(scene.success, "GPU lighting requires a successful compiled scene");
        constexpr std::size_t shader_index_limit =
            (std::numeric_limits<std::uint32_t>::max)(); // shader indices are uint
        need(!scene.world_triangles.empty() && scene.world_triangles.size() < shader_index_limit,
             "GPU lighting needs triangles addressable by 32-bit shader indices");
        need(!scene.lights.empty() && scene.lights.size() < shader_index_limit,
             "GPU lighting needs lights addressable by 32-bit shader indices");
        // timeout_ms 0: no wall-clock deadline; cancel and device-removal (TDR) end the job.
        const bool bounded = options.timeout_ms != 0;
        const auto deadline = started + std::chrono::milliseconds(options.timeout_ms);
        auto in_time = [&]() {
            return !bounded || std::chrono::steady_clock::now() < deadline;
        };
        auto cancelled = [&]() {
            if (options.cancel && options.cancel->load(std::memory_order_relaxed))
                throw std::runtime_error("GPU lighting cancelled");
        };
        static std::timed_mutex admission;
        std::unique_lock<std::timed_mutex> lock(admission, std::defer_lock);
        while (!lock.try_lock_for(std::chrono::milliseconds(2)))
        {
            cancelled();
            need(in_time(), "GPU lighting admission deadline exceeded; another compute job is active");
        }
        cancelled();
        const std::size_t stack_depth = validate_tree(scene, scene.world_triangles.size());
        std::vector<GpuTriangle> triangles;
        triangles.reserve(scene.world_triangles.size());
        for (const auto &triangle : scene.world_triangles)
        {
            for (const auto &v : triangle.vertices)
                need(finite(v.position), "GPU triangle has nonfinite/out-of-profile coordinates");
            auto a = triangle.vertices[0].position, b = triangle.vertices[1].position,
                 c = triangle.vertices[2].position;
            auto normal = normalized(cross(b - a, c - a));
            need(finite(normal) && length(normal) > .99, "GPU triangle is degenerate");
            auto center = (a + b + c) * (1. / 3) + normal * .001;
            triangles.push_back({f4(a), f4(b), f4(c), f4(center), f4(normal)});
        }
        const auto &curve = bsp::s3_lumps::profile();
        std::vector<GpuLight> lights;
        lights.reserve(scene.lights.size());
        double total_energy = 0;
        for (auto &light : scene.lights)
        {
            need(finite(light.position) && std::isfinite(light.intensity) && light.intensity >= 0 &&
                     light.intensity <= 1e9,
                 "GPU light has invalid position/intensity");
            for (float color : light.color)
                need(std::isfinite(color) && color >= 0 && color <= 1, "GPU light color outside0..1");
            F4 axis{}, cone{};
            if (const auto &spot = light.authored.cone)
            {
                const auto shape = environment_lights::cone_shape(*spot);
                axis = f4(spot->forward, float(spot->outer));
                cone = {float(shape[0]), float(shape[1]), 0, 0};
            }
            lights.push_back({f4(light.position, float(light.intensity)),
                              {light.color[0], light.color[1], light.color[2], 0},
                              gpu_falloff(light.authored), axis, cone});
            total_energy += light.intensity * worldlights::attenuation(light.authored, 0, curve.light_constant,
                                                                       curve.light_quadratic);
        }
        const auto nodes = gpu_nodes(scene);
        const auto primitives = gpu_primitives(scene);
        cancelled();
        Device device = make_device(options);
        cancelled();
        MapGpuLightingResult staged;
        staged.adapter_name = utf8(device.desc.Description);
        staged.vendor_id = device.desc.VendorId;
        staged.device_id = device.desc.DeviceId;
        staged.triangle_count = triangles.size();
        staged.light_count = lights.size();
        // Immutable DXBC is safe across devices and threads. C++ static
        // initialization serializes first compilation; a failure can retry.
        // The traversal stack is sized to the measured tree depth. It lives in indexable temp registers,
        // whose D3D11 total is D3D11_COMMONSHADER_TEMP_REGISTER_COUNT (1 register per element).
        need(stack_depth <= D3D11_COMMONSHADER_TEMP_REGISTER_COUNT,
             "GPU lighting visibility stack exceeds the D3D11 shader temp register limit");
        // Immutable DXBC is safe across devices and threads; one compile per array sizing.
        static std::mutex bytecode_lock;
        static std::map<std::size_t, ComPtr<ID3DBlob>> bytecode_cache;
        ComPtr<ID3DBlob> bytecode;
        {
            std::lock_guard guard(bytecode_lock);
            auto &cached = bytecode_cache[stack_depth];
            if (!cached)
            {
                ComPtr<ID3DBlob> diagnostics;
                const std::string depth_text = std::to_string(stack_depth);
                const D3D_SHADER_MACRO defines[] = {{"STACK_DEPTH", depth_text.c_str()}, {nullptr, nullptr}};
                HRESULT compiled = rsr::compile_shader_cached(
                    shader_source, sizeof(shader_source) - 1, "resource-map-lighting", defines, nullptr, "main",
                    "cs_5_0", D3DCOMPILE_ENABLE_STRICTNESS | D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &cached, &diagnostics);
                if (FAILED(compiled))
                {
                    cached.Reset();
                    std::string reason = diagnostics
                                             ? std::string(static_cast<const char *>(diagnostics->GetBufferPointer()),
                                                           diagnostics->GetBufferSize())
                                             : "Unknown HLSL compiler failure";
                    throw std::runtime_error("GPU lighting shader compilation failed: " + reason);
                }
            }
            bytecode = cached;
        }
        ComPtr<ID3D11ComputeShader> shader;
        check(device.device->CreateComputeShader(bytecode->GetBufferPointer(), bytecode->GetBufferSize(), nullptr,
                                                 &shader),
              "Create GPU lighting shader");
        need(triangles.size() <= resource_limit(device) / sizeof(GpuOutput),
             "GPU lighting output exceeds the D3D11 resource size limit of this adapter");
        std::size_t bytes = triangles.size() * sizeof(GpuOutput) * 2 + sizeof(Constants);
        auto triangle_view = input_buffer(device, triangles, bytes), light_view = input_buffer(device, lights, bytes),
             node_view = input_buffer(device, nodes, bytes), primitive_view = input_buffer(device, primitives, bytes);
        D3D11_BUFFER_DESC result_desc{};
        result_desc.ByteWidth = UINT(triangles.size() * sizeof(GpuOutput));
        result_desc.Usage = D3D11_USAGE_DEFAULT;
        result_desc.BindFlags = D3D11_BIND_UNORDERED_ACCESS;
        result_desc.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;
        result_desc.StructureByteStride = sizeof(GpuOutput);
        ComPtr<ID3D11Buffer> result_buffer;
        check(device.device->CreateBuffer(&result_desc, nullptr, &result_buffer), "Create GPU lighting output");
        D3D11_UNORDERED_ACCESS_VIEW_DESC uav_desc{};
        uav_desc.Format = DXGI_FORMAT_UNKNOWN;
        uav_desc.ViewDimension = D3D11_UAV_DIMENSION_BUFFER;
        uav_desc.Buffer.NumElements = UINT(triangles.size());
        ComPtr<ID3D11UnorderedAccessView> uav;
        check(device.device->CreateUnorderedAccessView(result_buffer.Get(), &uav_desc, &uav),
              "Create GPU lighting output view");
        D3D11_BUFFER_DESC constant_desc{};
        constant_desc.ByteWidth = sizeof(Constants);
        constant_desc.Usage = D3D11_USAGE_DEFAULT;
        constant_desc.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
        ComPtr<ID3D11Buffer> constants;
        check(device.device->CreateBuffer(&constant_desc, nullptr, &constants), "Create GPU lighting constants");
        ID3D11ShaderResourceView *views[] = {triangle_view.Get(), light_view.Get(), node_view.Get(),
                                             primitive_view.Get()};
        auto *target = uav.Get();
        auto *constant = constants.Get();
        device.context->CSSetShader(shader.Get(), nullptr, 0);
        device.context->CSSetShaderResources(0, 4, views);
        device.context->CSSetUnorderedAccessViews(0, 1, &target, nullptr);
        device.context->CSSetConstantBuffers(0, 1, &constant);
        // Every light reaches every receiver. A dispatch covers up to 4 thread groups of receivers and a slice of the
        // lights. queued_pairs is the number of receiver-light pairs in flight: it starts from the triangle tests
        // a tree-less trace would need and then follows the measured dispatch time. It changes only the split.
        constexpr std::size_t receiver_block = 256, flight_limit = 4;
        const std::size_t most_pairs = flight_limit * receiver_block * lights.size();
        std::size_t queued_pairs_limit = std::clamp<std::size_t>(std::size_t(8 * 1024 * 1024) / triangles.size(),
                                                                 receiver_block, most_pairs);
        MapGpuCompletion completion(device.device.Get(), device.context.Get());
        auto poll = [&]() {
            cancelled();
            need(in_time(), "GPU lighting exceeded its completion deadline; CPU fallback is required");
        };
        auto wait = [&]() {
            cancelled();
            need(in_time(), "GPU lighting exceeded its completion deadline; CPU fallback is required");
            completion.wait(completion.mark(), poll);
        };
        // The oldest dispatch is retired as soon as it completes, so the GPU has queued work while the CPU submits more.
        struct InFlight
        {
            unsigned long long marker;
            std::size_t pairs;
            std::chrono::steady_clock::time_point submitted;
        };
        std::deque<InFlight> in_flight;
        std::size_t queued_pairs = 0;
        auto last_retired = std::chrono::steady_clock::now();
        auto retire_oldest = [&]() {
            completion.wait(in_flight.front().marker, poll);
            ++staged.completion_waits;
            const auto now = std::chrono::steady_clock::now();
            const auto busy = now - (std::max)(in_flight.front().submitted, last_retired);
            last_retired = now;
            if (busy < std::chrono::milliseconds(8))
                queued_pairs_limit = (std::min)(most_pairs, queued_pairs_limit * 2);
            else if (busy > std::chrono::milliseconds(32))
                queued_pairs_limit = (std::max)(receiver_block, queued_pairs_limit / 2);
            queued_pairs -= in_flight.front().pairs;
            in_flight.pop_front();
        };
        for (std::size_t first = 0; first < triangles.size(); first += receiver_block)
        {
            const auto count = std::min(receiver_block, triangles.size() - first);
            for (std::size_t first_light = 0, slice = 0; first_light < lights.size(); first_light += slice)
            {
                cancelled();
                need(in_time(), "GPU lighting deadline reached before dispatch");
                slice = std::clamp<std::size_t>(queued_pairs_limit / count, 1, lights.size() - first_light);
                while (!in_flight.empty() &&
                       (in_flight.size() == flight_limit || queued_pairs + count * slice > queued_pairs_limit))
                    retire_oldest();
                const Constants values{UINT(triangles.size()),  UINT(lights.size()), UINT(nodes.size()),
                                       UINT(primitives.size()), UINT(first),         UINT(count),
                                       UINT(first_light),       UINT(slice)};
                device.context->UpdateSubresource(constants.Get(), 0, nullptr, &values, 0, 0);
                device.context->Dispatch((values.batch + 63) / 64, 1, 1);
                ++staged.dispatches;
                in_flight.push_back({completion.mark(), count * slice, std::chrono::steady_clock::now()});
                queued_pairs += count * slice;
                staged.max_in_flight_dispatches = std::max(staged.max_in_flight_dispatches, in_flight.size());
            }
        }
        // The readback below is queued behind the last dispatches, so its single completion wait also
        // retires the remaining group (no separate drain round trip).
        if (!in_flight.empty())
            ++staged.completion_waits;
        in_flight.clear();
        ID3D11UnorderedAccessView *null_uav = nullptr;
        device.context->CSSetUnorderedAccessViews(0, 1, &null_uav, nullptr);
        ID3D11ShaderResourceView *null_views[4]{};
        device.context->CSSetShaderResources(0, 4, null_views);
        result_desc.Usage = D3D11_USAGE_STAGING;
        result_desc.BindFlags = 0;
        result_desc.MiscFlags = 0;
        result_desc.StructureByteStride = 0;
        result_desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        ComPtr<ID3D11Buffer> staging;
        check(device.device->CreateBuffer(&result_desc, nullptr, &staging), "Create GPU lighting readback");
        device.context->CopyResource(staging.Get(), result_buffer.Get());
        wait();
        D3D11_MAPPED_SUBRESOURCE mapped{};
        check(device.context->Map(staging.Get(), 0, D3D11_MAP_READ, D3D11_MAP_FLAG_DO_NOT_WAIT, &mapped),
              "Map completed GPU lighting output");
        try
        {
            staged.samples.reserve(triangles.size());
            const auto *results = static_cast<const GpuOutput *>(mapped.pData);
            for (std::size_t i = 0; i < triangles.size(); ++i)
            {
                auto &row = results[i];
                need(row.status == 0, "GPU visibility traversal refused invalid source");
                need(row.nearest == UINT32_MAX || row.nearest < lights.size(),
                     "GPU returned out-of-range nearest light");
                MapGpuLightingSample sample{{row.color.x, row.color.y, row.color.z},
                                            row.nearest == UINT32_MAX ? std::numeric_limits<std::size_t>::max()
                                                                      : row.nearest};
                for (float color : sample.color)
                    need(std::isfinite(color) && color >= 0 && color <= 2 * total_energy, "GPU returned invalid lighting energy");
                staged.samples.push_back(sample);
            }
        }
        catch (...)
        {
            device.context->Unmap(staging.Get(), 0);
            throw;
        }
        device.context->Unmap(staging.Get(), 0);
        cancelled();
        staged.total_ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started).count();
        output = std::move(staged);
        return true;
    }
    catch (const std::exception &e)
    {
        error = e.what();
        return false;
    }
}
namespace
{
// Exact-output shadow-ray filter for bakes. Each GPU float quantity carries a first-order bound on
// its distance from the CPU double value (EPS = float unit roundoff, K = safety factor); a ray is
// reported clear/blocked only when every bounded test agrees, else 3 (uncertain, CPU decides).
// Boxes are tested expanded (never cull what the CPU visits) and shrunk (surely visited); hits
// under a box the CPU may cull are uncertain. Rays: r = source * sampleCount + sample.
const char visibility_source[] = R"HLSL(
struct Tri {float4 a,e1,e2,aLow;};
struct Node {float4 lowX,highX,lowY,highY,lowZ,highZ;uint4 child,type;};
struct Primitive {uint first,count,pad0,pad1;};
struct Sample {float4 origin,originLow;float3 normal;uint ignored;};
struct Source {float4 position,low;};
StructuredBuffer<Tri> tris:register(t0);
StructuredBuffer<Node> nodes:register(t1);
StructuredBuffer<Primitive> prims:register(t2);
StructuredBuffer<Sample> samples:register(t3);
StructuredBuffer<Source> sources:register(t4);
RWBuffer<uint> states:register(u0);
cbuffer Limits:register(b0){uint triCount,nodeCount,primCount,sampleCount,sourceCount,firstRay,rayCount,pad0;
 float radius,pad1,pad2,pad3;};
static const float EPS=1.1920929e-7,K=8;
// a+aLow - (b+bLow): positions are float pairs, so the error of a difference follows its own length and not how far
// from the map center both points are.
float3 between(float3 a,float3 aLow,float3 b,float3 bLow){precise float3 d=(a-b)+(aLow-bLow);return d;}
float betweenErr(float size,float la,float lb){return 2*EPS*size+4*EPS*EPS*(la+lb);}
uint triangleState(Tri t,float3 o,float3 oLow,float lo,float3 d,float maxg,float me,float dirErr){
 float3 e1=t.e1.xyz,e2=t.e2.xyz;float la=t.a.w,le1=t.e1.w,le2=t.e2.w;
 float de1=EPS*le1,de2=EPS*le2;
 float3 h=cross(d,e2);float lh=length(h);
 float dh=dirErr*le2+de2+3*EPS*le2;
 float det=dot(e1,h),adet=abs(det);
 float ddet=K*(de1*lh+le1*dh+3*EPS*le1*lh);
 if(adet+ddet<1e-10)return 0;
 if(adet<=2*ddet||adet-ddet<1e-10)return 2;
 float denom=adet-ddet,inv=1/det;
 float3 s=between(o,oLow,t.a.xyz,t.aLow.xyz);float ls=length(s);
 float ds=betweenErr(ls,la,lo);
 float u=dot(s,h)*inv;
 float du=(K*(ds*lh+ls*dh+3*EPS*ls*lh)+abs(u)*ddet)/denom+4*EPS*abs(u);
 if(u+du<0||u-du>1)return 0;
 float3 q=cross(s,e1);float lq=length(q);
 float dq=ds*le1+ls*de1+3*EPS*ls*le1;
 float v=dot(d,q)*inv;
 float dv=(K*(dirErr*lq+dq+3*EPS*lq)+abs(v)*ddet)/denom+4*EPS*abs(v);
 if(v+dv<0||u+v-du-dv>1)return 0;
 float tt=dot(e2,q)*inv;
 float dt=(K*(de2*lq+le2*dq+3*EPS*le2*lq)+abs(tt)*ddet)/denom+4*EPS*abs(tt);
 if(tt+dt<=1e-4||tt-dt>=maxg+me-1e-4)return 0;
 if(u-du>=0&&u+du<=1&&v-dv>=0&&u+v+du+dv<=1&&tt-dt>1e-4&&tt+dt<maxg-me-1e-4)return 1;
 return 2;
}
bool slab(float3 lo,float3 hi,float3 o,float3 d,float upper){
 float lower=0;
 [unroll]for(uint axis=0;axis<3;++axis){
  if(abs(d[axis])<1e-15){if(o[axis]<lo[axis]||o[axis]>hi[axis])return false;}
  else{float a=(lo[axis]-o[axis])/d[axis],b=(hi[axis]-o[axis])/d[axis];
   lower=max(lower,min(a,b));upper=min(upper,max(a,b));if(lower>upper)return false;}
 }
 return true;
}
uint boxState(Node n,uint slot,float3 o,float3 d,float maxg,float me,float m){
 float3 lo=float3(n.lowX[slot],n.lowY[slot],n.lowZ[slot]),hi=float3(n.highX[slot],n.highY[slot],n.highZ[slot]);
 if(!slab(lo-m,hi+m,o,d,maxg+me))return 0;
 float3 sl=lo+m,sh=hi-m;
 if(any(sl>sh)||!slab(sl,sh,o,d,maxg-me))return 1;
 return 2;
}
uint trace(float3 o,float3 oLow,float lo,float3 d,float maxg,float me,float m,uint ignored,float dirErr){
 if(nodeCount==0)return 1;
 uint stack[STACK_DEPTH];uint size=1,visited=0,result=1;stack[0]=0;
 [loop]while(size){uint entry=stack[--size],at=entry&0x7fffffffu;bool marginal=(entry>>31)!=0;
  if(at>=nodeCount||++visited>nodeCount)return 3;Node node=nodes[at];
  [unroll]for(uint slot=0;slot<4;++slot){uint kind=node.type[slot],child=node.child[slot];
   if(kind==1)continue;uint box=boxState(node,slot,o,d,maxg,me,m);if(box==0)continue;
   bool edge=marginal||box==1;
   if(kind==0){if(size>=STACK_DEPTH)return 3;stack[size++]=child|(edge?0x80000000u:0u);}
   else{if(kind!=8||child>=primCount)return 3;Primitive p=prims[child];
    if(p.first>triCount||p.count>triCount-p.first)return 3;
    [loop]for(uint j=p.first;j<p.first+p.count;++j){if(j==ignored)continue;
     uint c=triangleState(tris[j],o,oLow,lo,d,maxg,me,dirErr);
     if(c==1&&!edge&&tris[j].aLow.w==0)return 2;if(c!=0)result=3;}
   }
  }
 }
 return result;
}
[numthreads(64,1,1)]void main(uint3 id:SV_DispatchThreadID){
 if(id.x>=rayCount)return;uint r=firstRay+id.x;
 uint source=r/sampleCount,index=r%sampleCount,slot=index*sourceCount+source;
 Sample s=samples[index];float4 l=sources[source].position;
 float3 o=s.origin.xyz,n=s.normal;float lo=s.origin.w,originErr=EPS*lo;
 if(lo<0){states[slot]=0;return;}
 float3 d;float maxg,maxErr,dirErr;
 if(l.w==0){float3 delta=between(l.xyz,sources[source].low.xyz,o,s.originLow.xyz);float dist=length(delta),ll=length(l.xyz);
  maxErr=betweenErr(dist,ll,lo)+2*EPS*dist;
  if(dist<=1e-6+K*maxErr){states[slot]=0;return;}
  d=delta/dist;maxg=dist;dirErr=2*maxErr/dist+3*EPS;}
 else{d=l.xyz;maxg=asfloat(0x7f800000u);maxErr=0;dirErr=2*EPS;}
 if(dot(n,n)>0&&dot(n,d)+K*(dirErr+4*EPS)<0){states[slot]=0;return;}
 float me=K*maxErr,reach=min(maxg+me,length(o)+radius);
 float m=K*(originErr+reach*dirErr+2*EPS*(radius+length(o)));
 states[slot]=trace(o,s.originLow.xyz,lo,d,maxg,me,m,s.ignored,dirErr);
}
)HLSL";
struct VisTriangle
{
    F4 a, e1, e2; // w: |a|, |e1|, |e2| for the error bounds
    F4 a_low;     // what rounding a to float left off; w: 1 when it lets light through, so a hit is left to the CPU
};
struct VisSource
{
    F4 position, low; // position.w: 1 for a direction
};
struct VisSample
{
    F4 origin; // w: |origin|
    F4 origin_low;
    float normal[3];
    std::uint32_t ignored;
};
struct VisConstants
{
    std::uint32_t triangles, nodes, primitives, samples, sources, first, rays, pad{};
    float radius, pad1{}, pad2{}, pad3{};
};
static_assert(sizeof(VisTriangle) == 64 && sizeof(VisSample) == 48 && sizeof(VisConstants) == 48);
// D3D11 hardware limits: threads in one Dispatch (x groups x 64) and elements of a typed buffer.
constexpr std::size_t dispatch_group = 64; // threads of 1 group (numthreads of the kernel)
constexpr std::size_t dispatch_rays = std::size_t(D3D11_CS_DISPATCH_MAX_THREAD_GROUPS_PER_DIMENSION) * dispatch_group;
constexpr std::size_t typed_elements = std::size_t(1) << D3D11_REQ_BUFFER_RESOURCE_TEXEL_COUNT_2_TO_EXP;
// Seconds the OS lets the GPU work on 1 command before it resets the adapter: TdrDelay of the graphics drivers key,
// 2 when the key is absent (the documented default).
double gpu_command_timeout()
{
    DWORD value = 0, size = sizeof(value);
    if (RegGetValueW(HKEY_LOCAL_MACHINE, L"SYSTEM\\CurrentControlSet\\Control\\GraphicsDrivers", L"TdrDelay",
                     RRF_RT_REG_DWORD, nullptr, &value, &size) == ERROR_SUCCESS &&
        value)
        return double(value);
    return 2;
}
}
struct MapGpuVisibility::Impl
{
    Device device;
    MapGpuComputeOptions options;
    // slice: rays of 1 dispatch. It follows the measured time of a dispatch (finish()) and starts at 1 ray per thread
    // group of a full dispatch: a dispatch that takes longer than the OS allows loses the device, one that is short
    // only costs another dispatch. most: samples of 1 upload.
    std::size_t slice{dispatch_rays / dispatch_group}, most{};
    double timeout{2};
    Counters counters;
    ComPtr<ID3D11ComputeShader> shader;
    ComPtr<ID3D11ShaderResourceView> triangles, nodes, primitives, sources;
    ComPtr<ID3D11Buffer> constants;
    std::unique_ptr<MapGpuCompletion> completion;
    // The samples and states of 1 upload. There are 2, so the GPU works on the next upload while the states of this
    // one are read. Buffers are reused across uploads and regrown only when one exceeds their capacity.
    struct Lane
    {
        ComPtr<ID3D11Buffer> sample_buffer, output, staging;
        ComPtr<ID3D11ShaderResourceView> sample_view;
        ComPtr<ID3D11UnorderedAccessView> output_view;
        std::size_t sample_capacity{}, state_capacity{};
        // The upload it holds, from start() to finish().
        std::vector<VisSample> rows;
        std::size_t rays{}, dispatches{};
        unsigned long long marker{};
        std::chrono::steady_clock::time_point submitted;
    };
    std::array<Lane, 2> lanes;
    std::size_t oldest{}, started{}; // `started` lanes hold an upload, lanes[oldest] the one started first
    std::chrono::steady_clock::time_point last_finished;
    std::size_t triangle_count{}, node_count{}, primitive_count{}, source_count{}, resident{}, batch{};
    float radius{};

    static std::vector<VisSample> rows_of(std::span<const MapVisibilitySample> samples);
    void start(std::vector<VisSample> rows);
    void finish(std::vector<std::uint8_t> &states, std::chrono::steady_clock::time_point began);
};
// Samples as the shader reads them.
std::vector<VisSample> MapGpuVisibility::Impl::rows_of(std::span<const MapVisibilitySample> samples)
{
    std::vector<VisSample> rows;
    rows.reserve(samples.size());
    for (const auto &sample : samples)
        if (finite(sample.origin) && finite(sample.normal))
            rows.push_back({f4(sample.origin, float(length(sample.origin))), f4_low(sample.origin),
                            {float(sample.normal.x), float(sample.normal.y), float(sample.normal.z)},
                            sample.ignored});
        else
            rows.push_back({{0, 0, 0, -1}, {}, {0, 0, 0}, sample.ignored}); // untraced: the CPU decides
    return rows;
}
// Uploads the rows to a free lane and queues their rays behind what was started before.
void MapGpuVisibility::Impl::start(std::vector<VisSample> rows)
{
    need(started < lanes.size(), "GPU visibility has no free lane");
    auto &lane = lanes[(oldest + started) % lanes.size()];
    const std::size_t rays = rows.size() * source_count;
    // most keeps samples and states inside the resource and memory limits.
    if (rows.size() > lane.sample_capacity)
    {
        lane.sample_view.Reset();
        lane.sample_buffer.Reset();
        lane.sample_capacity = 0;
        D3D11_BUFFER_DESC desc{};
        desc.ByteWidth = UINT(rows.size() * sizeof(VisSample));
        desc.Usage = D3D11_USAGE_DEFAULT;
        desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        desc.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;
        desc.StructureByteStride = sizeof(VisSample);
        check(device.device->CreateBuffer(&desc, nullptr, &lane.sample_buffer), "Create GPU visibility samples");
        D3D11_SHADER_RESOURCE_VIEW_DESC view{};
        view.Format = DXGI_FORMAT_UNKNOWN;
        view.ViewDimension = D3D11_SRV_DIMENSION_BUFFER;
        view.Buffer.NumElements = UINT(rows.size());
        check(device.device->CreateShaderResourceView(lane.sample_buffer.Get(), &view, &lane.sample_view),
              "Create GPU visibility sample view");
        lane.sample_capacity = rows.size();
    }
    if (rays > lane.state_capacity)
    {
        lane.output_view.Reset();
        lane.output.Reset();
        lane.staging.Reset();
        lane.state_capacity = 0;
        D3D11_BUFFER_DESC desc{};
        desc.ByteWidth = UINT(rays);
        desc.Usage = D3D11_USAGE_DEFAULT;
        desc.BindFlags = D3D11_BIND_UNORDERED_ACCESS;
        check(device.device->CreateBuffer(&desc, nullptr, &lane.output), "Create GPU visibility states");
        D3D11_UNORDERED_ACCESS_VIEW_DESC uav_desc{};
        uav_desc.Format = DXGI_FORMAT_R8_UINT;
        uav_desc.ViewDimension = D3D11_UAV_DIMENSION_BUFFER;
        uav_desc.Buffer.NumElements = UINT(rays);
        check(device.device->CreateUnorderedAccessView(lane.output.Get(), &uav_desc, &lane.output_view),
              "Create GPU visibility state view");
        desc.Usage = D3D11_USAGE_STAGING;
        desc.BindFlags = 0;
        desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        check(device.device->CreateBuffer(&desc, nullptr, &lane.staging), "Create GPU visibility readback");
        lane.state_capacity = rays;
    }
    // The shader writes every state slot below rays, so reused buffers never leak an earlier upload.
    const D3D11_BOX sample_box{0, 0, 0, UINT(rows.size() * sizeof(VisSample)), 1, 1};
    auto &context = device.context;
    context->UpdateSubresource(lane.sample_buffer.Get(), 0, &sample_box, rows.data(), 0, 0);
    VisConstants values{UINT(triangle_count), UINT(node_count), UINT(primitive_count),
                        UINT(rows.size()),    UINT(source_count), 0,
                        0,                    0,                 radius};
    ID3D11ShaderResourceView *views[] = {triangles.Get(), nodes.Get(), primitives.Get(), lane.sample_view.Get(),
                                         sources.Get()};
    auto *target = lane.output_view.Get();
    auto *constant = constants.Get();
    context->CSSetShader(shader.Get(), nullptr, 0);
    context->CSSetShaderResources(0, 5, views);
    context->CSSetUnorderedAccessViews(0, 1, &target, nullptr);
    context->CSSetConstantBuffers(0, 1, &constant);
    // The rays run as dispatches of `slice` rays, queued one behind the other: nothing waits between them.
    lane.dispatches = 0;
    for (std::size_t first = 0; first < rays; ++lane.dispatches)
    {
        const std::size_t count = (std::min)(slice, rays - first);
        values.first = UINT(first);
        values.rays = UINT(count);
        context->UpdateSubresource(constants.Get(), 0, nullptr, &values, 0, 0);
        context->Dispatch(UINT((count + dispatch_group - 1) / dispatch_group), 1, 1);
        first += count;
    }
    ID3D11UnorderedAccessView *null_uav = nullptr;
    ID3D11ShaderResourceView *null_views[5]{};
    context->CSSetUnorderedAccessViews(0, 1, &null_uav, nullptr);
    context->CSSetShaderResources(0, 5, null_views);
    const D3D11_BOX state_box{0, 0, 0, UINT(rays), 1, 1};
    context->CopySubresourceRegion(lane.staging.Get(), 0, 0, 0, 0, lane.output.Get(), 0, &state_box);
    lane.marker = completion->mark();
    lane.submitted = std::chrono::steady_clock::now();
    lane.rays = rays;
    lane.rows = std::move(rows);
    ++started;
}
// Waits for the upload that was started first and adds its states to the end of `states`, which has room for them.
// began: when the trace that asks began.
void MapGpuVisibility::Impl::finish(std::vector<std::uint8_t> &states, std::chrono::steady_clock::time_point began)
{
    need(started > 0, "GPU visibility has no upload to finish");
    auto &lane = lanes[oldest];
    const auto asked = std::chrono::steady_clock::now();
    // The deadline is that of the rays of 1 full dispatch. An upload has it once for each such part of its rays, from
    // when the trace began or, when that is later, the upload before it ended.
    const auto since = (std::max)(began, last_finished);
    const double allowed =
        double(options.timeout_ms) / 1000 * double((lane.rays + dispatch_rays - 1) / dispatch_rays);
    completion->wait(lane.marker, [&]() {
        if (options.cancel && options.cancel->load(std::memory_order_relaxed))
            throw std::runtime_error("GPU visibility cancelled");
        need(!options.timeout_ms ||
                 std::chrono::duration<double>(std::chrono::steady_clock::now() - since).count() < allowed,
             "GPU visibility exceeded its completion deadline; CPU fallback is required");
    });
    // 1 dispatch has to end well inside the time the OS gives 1 GPU command, and a cancel is seen between
    // dispatches. The wait is time the GPU certainly spent on this upload, and it had no more than the time since the
    // upload was queued and the one before it ended: half as many rays in a dispatch when the first shows more than
    // 1/8 of the timeout for each, twice as many (up to 1 full dispatch) when the second shows less than 1/32.
    const auto now = std::chrono::steady_clock::now();
    const std::chrono::duration<double> waited = now - asked,
                                        at_most = now - (std::max)(lane.submitted, last_finished);
    last_finished = now;
    if (waited.count() / double(lane.dispatches) > timeout / 8)
        slice = (std::max)(dispatch_group, slice / 2);
    else if (at_most.count() / double(lane.dispatches) < timeout / 32)
        slice = (std::min)(dispatch_rays, slice * 2);
    D3D11_MAPPED_SUBRESOURCE mapped{};
    check(device.context->Map(lane.staging.Get(), 0, D3D11_MAP_READ, D3D11_MAP_FLAG_DO_NOT_WAIT, &mapped),
          "Map completed GPU visibility states");
    const auto *bytes_out = static_cast<const std::uint8_t *>(mapped.pData);
    states.insert(states.end(), bytes_out, bytes_out + lane.rays);
    device.context->Unmap(lane.staging.Get(), 0);
    counters.dispatches += lane.dispatches;
    lane.rows = {};
    oldest = (oldest + 1) % lanes.size();
    --started;
}
MapGpuVisibility::MapGpuVisibility(std::unique_ptr<Impl> value) : impl(std::move(value)) {}
MapGpuVisibility::~MapGpuVisibility() = default;
std::size_t MapGpuVisibility::max_batch_samples() const
{
    return impl->batch;
}
std::size_t MapGpuVisibility::source_count() const
{
    return impl->source_count;
}
MapGpuVisibility::Counters MapGpuVisibility::counters() const
{
    return impl->counters;
}
std::unique_ptr<MapGpuVisibility> MapGpuVisibility::create(const CompileResult &scene, const MapRayTree &tree,
                                                           std::vector<MapVisibilitySource> sources,
                                                           const MapGpuComputeOptions &options, std::string &error)
{
    error.clear();
    try
    {
        need(!sources.empty() && sources.size() <= dispatch_rays, "GPU visibility needs 1 ray source per dispatch");
        need(scene.world_triangles.size() < (std::numeric_limits<std::uint32_t>::max)(),
             "GPU visibility triangles exceed 32-bit shader indices");
        need(tree.collision_bvh.size() < 0x80000000u, "GPU visibility BVH exceeds the shader stack flag range");
        // The shader is compiled once per stack depth, and the depth of a tree shaped for cost moves with the geometry.
        // The stack is therefore declared at the next power of 2: a deeper stack than a ray needs changes no answer,
        // and few depths are ever compiled. The register limit is a power of 2, so no depth within it rounds past it.
        static_assert(std::has_single_bit(unsigned(D3D11_COMMONSHADER_TEMP_REGISTER_COUNT)));
        const std::size_t stack_depth = std::bit_ceil(validate_tree(tree, scene.world_triangles.size()));
        need(stack_depth <= D3D11_COMMONSHADER_TEMP_REGISTER_COUNT,
             "GPU visibility stack exceeds the D3D11 shader temp register limit");
        auto impl = std::make_unique<Impl>();
        impl->options = options;
        std::vector<VisTriangle> triangles;
        triangles.reserve(scene.world_triangles.size());
        const auto masks = world_light_masks(scene);
        for (const auto &triangle : scene.world_triangles)
        {
            const auto a = triangle.vertices[0].position, e1 = triangle.vertices[1].position - a,
                       e2 = triangle.vertices[2].position - a;
            need(finite(a) && finite(e1) && finite(e2), "GPU visibility triangle has nonfinite coordinates");
            auto low = f4_low(a);
            low.w = !masks.empty() && masks[triangles.size()] ? 1.f : 0.f;
            triangles.push_back({f4(a, float(length(a))), f4(e1, float(length(e1))), f4(e2, float(length(e2))), low});
        }
        std::vector<VisSource> rays;
        rays.reserve(sources.size());
        for (const auto &source : sources)
        {
            need(finite(source.position), "GPU visibility source has nonfinite coordinates");
            rays.push_back({f4(source.position, source.directional ? 1.f : 0.f), f4_low(source.position)});
        }
        double radius = 0;
        for (const auto &node : tree.collision_bvh)
        {
            const std::array<int, 4> types{node.childType0, node.childType1, node.childType2, node.childType3};
            for (std::size_t slot = 0; slot < 4; ++slot)
                if (types[slot] != 1)
                    for (unsigned corner = 0; corner < 8; ++corner)
                        radius = (std::max)(
                            radius, length(Vec3{double(node.bounds[(corner & 1 ? 4 : 0) + slot]),
                                                double(node.bounds[8 + (corner & 2 ? 4 : 0) + slot]),
                                                double(node.bounds[16 + (corner & 4 ? 4 : 0) + slot])} *
                                           tree.collision_quantum));
        }
        impl->radius = float(radius);
        impl->device = make_device(options);
        static std::mutex bytecode_lock;
        static std::map<std::size_t, ComPtr<ID3DBlob>> bytecode_cache;
        ComPtr<ID3DBlob> bytecode;
        {
            std::lock_guard guard(bytecode_lock);
            auto &cached = bytecode_cache[stack_depth];
            if (!cached)
            {
                ComPtr<ID3DBlob> diagnostics;
                const std::string depth_text = std::to_string(stack_depth);
                const D3D_SHADER_MACRO defines[] = {{"STACK_DEPTH", depth_text.c_str()}, {nullptr, nullptr}};
                if (FAILED(rsr::compile_shader_cached(visibility_source, sizeof(visibility_source) - 1,
                                                      "resource-map-visibility", defines, nullptr, "main", "cs_5_0",
                                                      D3DCOMPILE_ENABLE_STRICTNESS | D3DCOMPILE_OPTIMIZATION_LEVEL3, 0,
                                                      &cached, &diagnostics)))
                {
                    cached.Reset();
                    throw std::runtime_error(
                        "GPU visibility shader compilation failed: " +
                        (diagnostics ? std::string(static_cast<const char *>(diagnostics->GetBufferPointer()),
                                                   diagnostics->GetBufferSize())
                                     : std::string("Unknown HLSL compiler failure")));
                }
            }
            bytecode = cached;
        }
        auto &device = impl->device;
        check(device.device->CreateComputeShader(bytecode->GetBufferPointer(), bytecode->GetBufferSize(), nullptr,
                                                 &impl->shader),
              "Create GPU visibility shader");
        impl->triangles = input_buffer(device, triangles, impl->resident);
        impl->nodes = input_buffer(device, gpu_nodes(tree), impl->resident);
        impl->primitives = input_buffer(device, gpu_primitives(tree), impl->resident);
        impl->sources = input_buffer(device, rays, impl->resident);
        D3D11_BUFFER_DESC constant_desc{};
        constant_desc.ByteWidth = sizeof(VisConstants);
        constant_desc.Usage = D3D11_USAGE_DEFAULT;
        constant_desc.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
        check(device.device->CreateBuffer(&constant_desc, nullptr, &impl->constants), "Create GPU visibility constants");
        impl->completion = std::make_unique<MapGpuCompletion>(device.device.Get(), device.context.Get());
        impl->triangle_count = triangles.size();
        impl->node_count = tree.collision_bvh.size();
        impl->primitive_count = tree.collision_primitives.size();
        impl->source_count = sources.size();
        // The samples and states of the 2 uploads on the GPU at a time (and their readback) share what is left of the
        // adapter and must each fit one D3D11 resource. The rays of an upload run as several dispatches, so the thread
        // groups of 1 dispatch bound only the batch unit, and a trace runs as many uploads as it needs.
        const std::size_t limit = resource_limit(device), memory = adapter_memory(device);
        need(impl->resident < memory, "GPU visibility scene exceeds this adapter's memory");
        const std::size_t per_sample = sizeof(VisSample) + 2 * sources.size();
        impl->most = (std::min)({typed_elements / sources.size(), limit / sizeof(VisSample), limit / sources.size(),
                                 (memory - impl->resident) / (impl->lanes.size() * per_sample)});
        impl->batch = (std::min)(dispatch_rays / sources.size(), impl->most);
        need(impl->batch > 0, "GPU visibility batch does not fit this adapter");
        impl->timeout = gpu_command_timeout();
        return std::unique_ptr<MapGpuVisibility>(new MapGpuVisibility(std::move(impl)));
    }
    catch (const std::exception &e)
    {
        error = e.what();
        return nullptr;
    }
}
bool MapGpuVisibility::trace(const std::vector<MapVisibilitySample> &samples, std::vector<std::uint8_t> &states,
                             std::string &error, const std::vector<MapVisibilitySample> *next)
{
    error.clear();
    try
    {
        auto &state = *impl;
        need(!samples.empty(), "GPU visibility trace has no samples");
        const auto began = std::chrono::steady_clock::now();
        const std::span<const MapVisibilitySample> all(samples);
        std::vector<std::uint8_t> traced;
        traced.reserve(all.size() * state.source_count);
        // The first upload is on the GPU already when the trace before named these samples as its next.
        auto rows = Impl::rows_of(all.first((std::min)(state.most, all.size())));
        const auto &ahead = state.lanes[state.oldest].rows;
        if (!(state.started && ahead.size() == rows.size() &&
              !std::memcmp(ahead.data(), rows.data(), rows.size() * sizeof(VisSample))))
        {
            state.started = 0; // what else was started is not asked for; the GPU ends its commands in order
            state.start(std::move(rows));
        }
        // 1 upload holds `most` samples (the adapter's limits): more are traced as several, 1 on the GPU while the
        // states of the one before are read, and their states follow each other.
        std::size_t mine = 1;
        for (std::size_t first = state.most; first < all.size(); first += state.most)
        {
            if (state.started == state.lanes.size())
            {
                state.finish(traced, began);
                --mine;
            }
            state.start(Impl::rows_of(all.subspan(first, (std::min)(state.most, all.size() - first))));
            ++mine;
        }
        // What the caller traces next goes behind these, so the GPU works on while the caller uses these states.
        if (next && !next->empty() && next->size() <= state.most && state.started < state.lanes.size())
            state.start(Impl::rows_of(*next));
        for (; mine; --mine)
            state.finish(traced, began);
        std::size_t proven = 0, invalid = 0;
        for (const std::uint8_t s : traced)
        {
            proven += s == map_visibility_clear || s == map_visibility_blocked;
            invalid += s > map_visibility_uncertain;
        }
        need(!invalid, "GPU visibility returned an invalid state");
        const std::chrono::duration<double> spent = std::chrono::steady_clock::now() - began;
        ++state.counters.traces;
        state.counters.rays += traced.size();
        state.counters.proven += proven;
        state.counters.seconds += spent.count();
        states = std::move(traced);
        return true;
    }
    catch (const std::exception &e)
    {
        impl->started = 0; // nothing that was started is used after a failure
        error = e.what();
        return false;
    }
}
}
