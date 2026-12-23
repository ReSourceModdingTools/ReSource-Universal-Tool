// Season 3 renderer batch ABI, shared by every instanced model program.
// COLOR1.x selects a record in t61. COLOR1.y/z are the first joints of the
// draw in the current/previous bone palettes at t60/t62.
struct ModelInstance {
    float4 modelRows[6];
    float4 diffuseModulation;
    int cubemapID;
    int lightmapID;
    float2 unused;
    float4 ambientSH[3];
    float4 skyDirSunVis;
    uint4 packedLightData;
};
StructuredBuffer<ModelInstance> instanceModels : register(t61);
