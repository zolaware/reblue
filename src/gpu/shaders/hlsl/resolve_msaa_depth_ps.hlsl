#include "copy_common.hlsli"

Texture2DMS<float> g_Texture2DMSDescriptorHeap[] : register(t0, space0);

float main(in float4 position : SV_Position, in float2 texCoord : TEXCOORD) : SV_Depth
{
    Texture2DMS<float> tex =
        g_Texture2DMSDescriptorHeap[g_PushConstants.ResourceDescriptorIndex];
    uint w, h, samples;
    tex.GetDimensions(w, h, samples);
    int2 coord = min(int2(texCoord * float2(w, h)), int2(w - 1, h - 1));
    float result = tex.Load(coord, 0);
    [loop] for (uint i = 1u; i < samples; ++i)
        result = min(result, tex.Load(coord, i));
    return result;
}
