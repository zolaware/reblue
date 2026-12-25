// The sun test quad is 128x128. [earlydepthstencil] counts only the fragments
// that pass the depth test.
#ifdef __spirv__
[[vk::binding(0, 4)]]
#endif
RWByteAddressBuffer g_OcclusionCounter : register(u0, space4);

[earlydepthstencil]
float4 main(float4 pos : SV_Position) : SV_Target
{
    uint old;
    g_OcclusionCounter.InterlockedAdd(0, 1u, old);
    return float4(0.0, 0.0, 0.0, 0.0);
}
