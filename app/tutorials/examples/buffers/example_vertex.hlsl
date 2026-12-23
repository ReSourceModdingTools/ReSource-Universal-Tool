// Original tutorial shader for ReSource Universal Tool. Draws 1 triangle that covers the view; no game content.
void main(uint id : SV_VertexID, out float2 uv : TEXCOORD0, out float4 position : SV_Position)
{
    uv = float2((id << 1) & 2, id & 2);
    position = float4(uv * float2(2, -2) + float2(-1, 1), 0, 1);
}
