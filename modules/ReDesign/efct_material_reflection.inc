// Reused authorized assistant-authored Alpha reflection helpers.
struct SpriteCardConstants {
 float overbrightFactor=1,alphaTestRef=0,depthFeatherScale=0,additiveBlendWeight=0;
 bool depthFeatherUsed=false;
};
// The names a shader gives its constants: Respawn's, and those of RUT's own ports of Titanfall 2 sprite and spline
// cards (converter-prototype/*-card-pixel.hlsl), which leave out what they do not use.
struct SpriteCardNames {const char *buffer,*overbright,*alphaTest,*depthFeather,*additiveWeight;bool complete;};
inline constexpr SpriteCardNames kSpriteCardNames[]={
 {"CBufSpriteCard","c_overbrightFactor","c_alphaTestRef","c_depthFeatherScale","c_additiveBlendWeight",true},
 {"Material","overbright","cutoff","depthFeatherRcp","additiveWeight",false},
 {"Material","brightness","alphaCutoff","depthFeather","addSelf",false}};
// Reflect named, scalar fields from the loaded shader's actual material constants.
// The Microsoft decoder takes a bounded blob; no unchecked RDEF-pointer walk is added.
// This decodes these constants only, not every native particle shader branch.
inline SpriteCardConstants ReadSpriteCardConstants(const void* bytecode,size_t bytecodeSize,const void* uber,size_t uberSize,bool trail=false){
 if(!bytecode||bytecodeSize<32||bytecodeSize>32*1024*1024)throw std::runtime_error("Particle shader reflection data is absent or excessive");
 if(!uber||uberSize==0||uberSize>1024*1024)throw std::runtime_error("Particle material constants are absent or excessive");
 Microsoft::WRL::ComPtr<ID3D11ShaderReflection> reflection;
 if(FAILED(D3DReflect(bytecode,bytecodeSize,__uuidof(ID3D11ShaderReflection),reinterpret_cast<void**>(reflection.GetAddressOf())))||!reflection)throw std::runtime_error("Particle shader reflection is unavailable");
 ID3D11ShaderReflectionConstantBuffer* buffer=nullptr;D3D11_SHADER_BUFFER_DESC bufferDesc{};const SpriteCardNames* names=nullptr;
 const auto known=[&](const char* name){D3D11_SHADER_VARIABLE_DESC desc{};auto* variable=buffer->GetVariableByName(name);return variable&&SUCCEEDED(variable->GetDesc(&desc))&&desc.Name&&std::string_view(desc.Name)==name;};
 for(const auto& candidate:kSpriteCardNames){
  buffer=reflection->GetConstantBufferByName(candidate.buffer);bufferDesc={};
  if(buffer&&SUCCEEDED(buffer->GetDesc(&bufferDesc))&&bufferDesc.Name&&std::string_view(bufferDesc.Name)==candidate.buffer&&bufferDesc.Type==D3D_CT_CBUFFER&&bufferDesc.Size&&bufferDesc.Size<=uberSize&&(candidate.complete||known(candidate.overbright))){names=&candidate;break;}
 }
 if(!names)throw std::runtime_error("Particle material requires a complete reflected CBufSpriteCard");
 const auto scalar=[&](const char* name,float inactiveValue,bool* used=nullptr){
  if(!names->complete&&!known(name))return inactiveValue;
  auto* variable=buffer->GetVariableByName(name);D3D11_SHADER_VARIABLE_DESC desc{};D3D11_SHADER_TYPE_DESC type{};
  if(!variable||FAILED(variable->GetDesc(&desc))||!desc.Name||std::string_view(desc.Name)!=name||!variable->GetType()||FAILED(variable->GetType()->GetDesc(&type))||type.Class!=D3D_SVC_SCALAR||type.Type!=D3D_SVT_FLOAT||type.Rows!=1||type.Columns!=1||type.Elements!=0||type.Members!=0||desc.Size!=sizeof(float))throw std::runtime_error(std::string("Unsupported particle material scalar schema: ")+name);
  if(desc.StartOffset%sizeof(float)!=0||desc.StartOffset>bufferDesc.Size||sizeof(float)>bufferDesc.Size-desc.StartOffset||desc.StartOffset>uberSize||sizeof(float)>uberSize-desc.StartOffset)throw std::runtime_error(std::string("Particle material scalar exceeds its reflected buffer: ")+name);
  // Shared constant-buffer schemas retain inactive fields. Their UBER bits do not
  // enable a feature that this shader does not read (e.g. flash depth feathering).
  if(used)*used=(desc.uFlags&D3D_SVF_USED)!=0;
  if(!(desc.uFlags&D3D_SVF_USED))return inactiveValue;
  float value;memcpy(&value,static_cast<const uint8_t*>(uber)+desc.StartOffset,sizeof(value));
  // A local GPU work/finite-arithmetic bound, not a claimed native engine limit.
  if(!std::isfinite(value)||value<0||value>1000000.f)throw std::runtime_error(std::string("Invalid or excessive particle material scalar: ")+name);
  return value;
 };
 SpriteCardConstants out;out.overbrightFactor=scalar(names->overbright,1);out.alphaTestRef=scalar(names->alphaTest,0);out.depthFeatherScale=scalar(names->depthFeather,0,&out.depthFeatherUsed);if(trail)out.additiveBlendWeight=scalar(names->additiveWeight,0);return out;
}
// Modern VS material constants use the actual reflected CBufSpriteCard schema.
inline EfctSpriteModern::Params ReadModernSpriteParams(const void* bytes,size_t size,const void* uber,size_t uberSize){
 if(!bytes||size<32||size>32*1024*1024||!uber||uberSize==0||uberSize>1024*1024)throw std::runtime_error("Invalid modern sprite shader/material extent");
 Microsoft::WRL::ComPtr<ID3DBlob> assembly;if(FAILED(D3DDisassemble(bytes,size,0,nullptr,&assembly))||!assembly)throw std::runtime_error("Modern sprite VS disassembly unavailable");
 EfctSpriteModernContract::ValidateAssembly({static_cast<const char*>(assembly->GetBufferPointer()),assembly->GetBufferSize()});
 Microsoft::WRL::ComPtr<ID3D11ShaderReflection> reflection;if(FAILED(D3DReflect(bytes,size,__uuidof(ID3D11ShaderReflection),reinterpret_cast<void**>(reflection.GetAddressOf())))||!reflection)throw std::runtime_error("Modern sprite VS reflection unavailable");
 auto* cb=reflection->GetConstantBufferByName("CBufSpriteCard");D3D11_SHADER_BUFFER_DESC bd{};if(!cb||FAILED(cb->GetDesc(&bd))||bd.Type!=D3D_CT_CBUFFER||!bd.Size||bd.Size>uberSize)throw std::runtime_error("Modern sprite VS requires complete material constants");
 const auto scalar=[&](const char* name){auto* variable=cb->GetVariableByName(name);D3D11_SHADER_VARIABLE_DESC d{};D3D11_SHADER_TYPE_DESC t{};if(!variable||FAILED(variable->GetDesc(&d))||!d.Name||std::string_view(d.Name)!=name||!variable->GetType()||FAILED(variable->GetType()->GetDesc(&t))||t.Class!=D3D_SVC_SCALAR||t.Type!=D3D_SVT_FLOAT||t.Rows!=1||t.Columns!=1||t.Elements||t.Members||d.Size!=4||!(d.uFlags&D3D_SVF_USED)||d.StartOffset%4||d.StartOffset>bd.Size||4>bd.Size-d.StartOffset)throw std::runtime_error(std::string("Unknown modern sprite material scalar schema: ")+name);float value;memcpy(&value,static_cast<const uint8_t*>(uber)+d.StartOffset,4);if(!std::isfinite(value)||value<0||value>1000000.f)throw std::runtime_error("Invalid modern sprite material size/fade constant");return value;};
 EfctSpriteModern::Params out;out.sizeMin=scalar("c_sizeFactorMin");out.sizeMax=scalar("c_sizeFactorMax");out.sizeFadeStart=scalar("c_sizeFactorFadeStart");out.sizeFadeEnd=scalar("c_sizeFactorFadeEnd");out.farStart=scalar("c_farFadeStart");out.farFactor=scalar("c_farFadeFactor");return out;
}
inline std::array<float,6> ReadSpriteUvAffine(const void* bytes,size_t size,const void* uber,size_t uberSize){
 Microsoft::WRL::ComPtr<ID3D11ShaderReflection> reflection;if(!uber||FAILED(D3DReflect(bytes,size,__uuidof(ID3D11ShaderReflection),reinterpret_cast<void**>(reflection.GetAddressOf())))||!reflection)throw std::runtime_error("UV-affine material reflection unavailable");auto* cb=reflection->GetConstantBufferByName("CBufSpriteCard");D3D11_SHADER_BUFFER_DESC bd{};if(!cb||FAILED(cb->GetDesc(&bd))||bd.Size>uberSize)throw std::runtime_error("UV-affine material buffer incomplete");std::array<float,6> out{};size_t at=0;for(const char* name:{"c_uv1RotScaleX","c_uv1RotScaleY","c_uv1Translate"}){auto* v=cb->GetVariableByName(name);D3D11_SHADER_VARIABLE_DESC d{};D3D11_SHADER_TYPE_DESC t{};if(!v||FAILED(v->GetDesc(&d))||!d.Name||std::string_view(d.Name)!=name||!v->GetType()||FAILED(v->GetType()->GetDesc(&t))||t.Class!=D3D_SVC_VECTOR||t.Type!=D3D_SVT_FLOAT||t.Rows!=1||t.Columns!=2||t.Elements||t.Members||d.Size!=8||!(d.uFlags&D3D_SVF_USED)||d.StartOffset>bd.Size||8>bd.Size-d.StartOffset)throw std::runtime_error("Unknown UV-affine material vector schema");memcpy(out.data()+at,static_cast<const uint8_t*>(uber)+d.StartOffset,8);at+=2;}for(float value:out)if(!std::isfinite(value))throw std::runtime_error("Nonfinite material UV transform");return out;
}
