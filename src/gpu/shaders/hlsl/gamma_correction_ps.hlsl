#include "copy_common.hlsli"

float4 main(in float4 position : SV_Position, in float2 texCoord : TEXCOORD) : SV_Target
{
    float4 sampled = g_Texture2DDescriptorHeap[g_PushConstants.ResourceDescriptorIndex]
                       .Sample(g_SamplerDescriptorHeap[0], texCoord);
    // pow() gives NaN for a negative value, which an R16F source can hold.
    float3 ramp = pow(max(sampled.rgb, 0.0), g_PushConstants.Param0);
    // D3D::GammaRampCorrected (0x8246F538) scans out
    // Rec709_encode(sRGB_decode(ramp)) on a TV.
    float3 lin = lerp(ramp / 12.92, pow((ramp + 0.055) / 1.055, 2.4),
                      step(0.04045, ramp));
    float3 corrected = lerp(lin * 4.5, 1.099 * pow(lin, 0.45) - 0.099,
                            step(0.018, lin));
    return float4(corrected, 1.0);
}
