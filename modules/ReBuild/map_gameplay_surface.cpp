// Original authored gameplay restriction edits, separate from legacy SURF flags.
#include "modules/ReBuild/map_gameplay_surface.hpp"
#include "foundation/core.hpp"
#include <algorithm>
#include <limits>
#include <set>
#include <stdexcept>
#include <unordered_set>
#include "foundation/rb_entity_schema_s3.hpp"

namespace rsr::map
{
namespace
{
// Staging is admitted against the RAM available now; validation work is set by the input itself.
struct Admission
{
    std::size_t memory_limit = std::size_t(
        (std::min<std::uint64_t>)(rsr::available_physical_memory(), (std::numeric_limits<std::size_t>::max)()));
    std::size_t bytes{}, work{};
    void memory(std::size_t count, std::size_t width = 1)
    {
        if (count > (memory_limit - bytes) / width)
            throw std::runtime_error("Gameplay edit needs more memory than is available");
        bytes += count * width;
    }
    void step(std::size_t n)
    {
        work =
            n > (std::numeric_limits<std::size_t>::max)() - work ? (std::numeric_limits<std::size_t>::max)() : work + n;
    }
};
void admit_document(const Document &d, Admission &a)
{
    a.memory(1024u * 1024u);
    a.memory(d.entities.capacity(), sizeof(Entity));
    a.memory(d.terrains.capacity(), sizeof(TerrainMesh));
    for (const auto &e : d.entities)
    {
        a.memory(e.properties.capacity(), sizeof(std::pair<std::string, std::string>));
        a.memory(e.brushes.capacity(), sizeof(Brush));
        for (const auto &p : e.properties)
        {
            a.memory(p.first.capacity() + 1);
            a.memory(p.second.capacity() + 1);
            a.memory(128);
        }
        for (const auto &b : e.brushes)
        {
            a.memory(b.faces.capacity(), sizeof(Face));
            for (const auto &f : b.faces)
                a.memory(f.material.capacity() + 64);
            const auto n = b.faces.size() + 1;
            if (n < 5 || n > 129)
                throw std::runtime_error("Gameplay edit found invalid brush planes");
            a.step(n * n * n * n / 2);
        }
    }
    for (const auto &t : d.terrains)
    {
        a.memory(t.vertices.capacity(), sizeof(TerrainVertex));
        a.memory(t.triangles.capacity(), sizeof(TerrainTriangle));
        a.memory(t.materials.capacity(), sizeof(std::string));
        for (const auto &m : t.materials)
            a.memory(m.capacity() + 64);
        a.step(t.vertices.size() + t.triangles.size());
    }
}
GameplayContents edited(GameplayContents old, const GameplayContentsEdit &edit)
{
    return static_cast<GameplayContents>((gameplay_contents_bits(old) & ~gameplay_contents_bits(edit.write_mask)) |
                                         gameplay_contents_bits(edit.values));
}
bool assign(Editor &editor, std::span<const FaceRef> faces, bool explicit_faces, const GameplayContentsEdit &edit,
            GameplayContentsStats &output, std::string &error)
{
    error.clear();
    try
    {
        if (!valid_gameplay_contents(edit.write_mask) || !valid_gameplay_contents(edit.values) ||
            (gameplay_contents_bits(edit.values) & ~gameplay_contents_bits(edit.write_mask)))
            throw std::runtime_error("Unsupported gameplay contents or values outside the write mask");
        if (edit.write_mask == GameplayContents::None)
            return false;
        Admission admission;
        admit_document(editor.document(), admission);
        std::unordered_set<ObjectId> wanted;
        std::set<std::pair<ObjectId, std::size_t>> selected_faces;
        if (explicit_faces)
        {
            if (faces.empty())
                throw std::runtime_error("Select brush faces");
            admission.memory(faces.size(), 80);
            for (auto f : faces)
                if (!f.brush_id || !selected_faces.emplace(f.brush_id, f.face_index).second)
                    throw std::runtime_error("Gameplay face targets contain zero or duplicate faces");
        }
        else
        {
            if (editor.selection().empty())
                throw std::runtime_error("Select individual brushes or solid terrain layers");
            admission.memory(editor.selection().size(), 80);
            wanted.insert(editor.selection().begin(), editor.selection().end());
            for (const auto &e : editor.document().entities)
                if (wanted.contains(e.id))
                    throw std::runtime_error(
                        "Select individual brushes or solid terrain layers; whole entities are unsupported");
        }
        // Resolve every target before copying, preventing partially applied batches.
        std::size_t matched = 0;
        for (const auto &e : editor.document().entities)
            for (const auto &b : e.brushes)
            {
                if (explicit_faces)
                {
                    auto i = selected_faces.lower_bound({b.id, 0});
                    for (; i != selected_faces.end() && i->first == b.id; ++i)
                    {
                        if (i->second >= b.faces.size())
                            throw std::runtime_error("Gameplay face index is out of range");
                        ++matched;
                    }
                }
                else
                    matched += wanted.contains(b.id);
            }
        if (!explicit_faces)
            for (const auto &t : editor.document().terrains)
                if (wanted.contains(t.id))
                {
                    if (t.kind != TerrainMeshKind::Surface)
                        throw std::runtime_error(
                            "Decals have no solid gameplay collision; select brushes or solid terrain");
                    ++matched;
                }
        if (matched != (explicit_faces ? selected_faces.size() : wanted.size()))
            throw std::runtime_error("Gameplay edit contains missing or unsupported targets");
        auto staged = editor.document();
        GameplayContentsStats stats;
        for (auto &e : staged.entities)
        {
            const auto classname = e.property("classname");
            const bool special = rb_class_is_s3("non_solid_volume", classname);
            for (auto &b : e.brushes)
                for (std::size_t index = 0; index < b.faces.size(); ++index)
                    if (explicit_faces ? selected_faces.contains({b.id, index}) : wanted.contains(b.id))
                    {
                        auto &old = b.faces[index].gameplay_contents;
                        const auto value = edited(old, edit);
                        if (special && value != GameplayContents::None)
                            throw std::runtime_error(
                                "Trigger and water volume faces do not support gameplay restrictions; clear both "
                                "restrictions or select a solid world surface");
                        if (value != old)
                        {
                            old = value;
                            ++stats.changed_faces;
                        }
                    }
        }
        if (!explicit_faces)
            for (auto &t : staged.terrains)
                if (wanted.contains(t.id))
                    for (auto &triangle : t.triangles)
                    {
                        const auto value = edited(triangle.gameplay_contents, edit);
                        if (value != triangle.gameplay_contents)
                        {
                            triangle.gameplay_contents = value;
                            ++stats.changed_triangles;
                        }
                    }
        if (!stats.changed_faces && !stats.changed_triangles)
            return false;
        if (!editor.apply_document(std::move(staged), error))
            return false;
        output = stats;
        return true;
    }
    catch (const std::exception &e)
    {
        error = e.what();
        return false;
    }
}
}
bool assign_gameplay_contents(Editor &editor, const GameplayContentsEdit &edit, GameplayContentsStats &stats,
                              std::string &error)
{
    return assign(editor, {}, false, edit, stats, error);
}
bool assign_face_gameplay_contents(Editor &editor, std::span<const FaceRef> faces, std::uint64_t revision,
                                   const GameplayContentsEdit &edit, GameplayContentsStats &stats, std::string &error)
{
    if (editor.revision() != revision)
    {
        error = "Gameplay face selection is stale; select the faces again";
        return false;
    }
    return assign(editor, faces, true, edit, stats, error);
}
}
