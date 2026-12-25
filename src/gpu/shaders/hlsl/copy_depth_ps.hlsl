#define BINDLESS_TEXEL float
#include "copy_common.hlsli"

float main(in float4 position : SV_Position, in float2 texCoord : TEXCOORD) : SV_Depth
{
    // Sampled, because a depth resolve can stretch 672x720 to 1280x720.
    return g_Texture2DDescriptorHeap[g_PushConstants.ResourceDescriptorIndex]
        .Sample(g_SamplerDescriptorHeap[0], texCoord);
}
