#include "ao_common.hlsli"

// A 4x4 box has no center texel, so the taps run from -2 to +1 texels to land
// on texel centers under the point sampler.
static const int kBlurFirstTap = -2;
static const int kBlurTapCount = 4;

float main(in float4 position : SV_Position, in float2 texCoord : TEXCOORD) : SV_Target
{
    float2 texel = float2(g_PushConstants.InverseOcclusionWidth, g_PushConstants.InverseOcclusionHeight);
    float zCenter = LinearDepth(SampleDepth(texCoord));
    float sum = 0.0;
    float weightSum = 0.0;
    [unroll] for (int y = 0; y < kBlurTapCount; ++y)
    {
        [unroll] for (int x = 0; x < kBlurTapCount; ++x)
        {
            float2 uv = texCoord + float2(x + kBlurFirstTap, y + kBlurFirstTap) * texel;
            float weight = DepthCloseness(LinearDepth(SampleDepth(uv)), zCenter);
            sum += SampleOcclusion(uv, kPointSampler) * weight;
            weightSum += weight;
        }
    }
    if (weightSum < kWeightEpsilon)
        return SampleOcclusion(texCoord, kPointSampler);
    return sum / weightSum;
}
