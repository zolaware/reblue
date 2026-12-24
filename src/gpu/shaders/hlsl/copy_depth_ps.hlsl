#define BINDLESS_TEXEL float
#include "copy_common.hlsli"

float main(in float4 position : SV_Position, in float2 texCoord : TEXCOORD) : SV_Depth
{
    // Sample (not Load) so dim-mismatched depth resolves (672x720 -> 1280x720) stretch instead of pasting 1:1.
    return g_Texture2DDescriptorHeap[g_PushConstants.ResourceDescriptorIndex]
        .Sample(g_SamplerDescriptorHeap[0], texCoord);
}
