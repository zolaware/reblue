#include "copy_common.hlsli"

Texture2DMS<float4> g_Texture2DMSDescriptorHeap[] : register(t0, space0);

float4 main(in float4 position : SV_Position, in float2 texCoord : TEXCOORD) : SV_Target
{
    Texture2DMS<float4> tex =
        g_Texture2DMSDescriptorHeap[g_PushConstants.ResourceDescriptorIndex];
    uint w, h, samples;
    tex.GetDimensions(w, h, samples);
    int2 coord = min(int2(texCoord * float2(w, h)), int2(w - 1, h - 1));
    float4 result = tex.Load(coord, 0);
    [loop] for (uint i = 1u; i < samples; ++i)
        result += tex.Load(coord, i);
    result /= (float)samples;
    // Param0 is the scale of the X360 resolve exponent bias.
    return float4(result.rgb * g_PushConstants.Param0, 1.0);
}
