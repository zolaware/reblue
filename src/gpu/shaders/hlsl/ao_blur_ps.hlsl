#include "ao_common.hlsli"

// A 4x4 box has no center texel, so the taps run from -2 to +1 texels to land
// on texel centers under the point sampler. That is half a texel off center, so
// the second blur runs from -1 to +2 and takes it back.
static const int kBlurFirstTap = -2;
static const int kSecondBlurFirstTap = -1;
static const int kBlurTapCount = 4;

// A tap below this closeness is tested for a bend.
static const float kBendTestCloseness = 0.9;
// Farthest a bend's sides may lie off each other's plane, in plane tolerances.
static const float kBendMaxOffset = 8.0;

// True where two surfaces meet between the center and the tap, as the flat sides
// of a round shape do. Each point then lies on the same side of the other's plane.
// Across a gap, as from hair to the skin behind it, they lie on opposite sides.
bool MeetsAtBend(float z, float2 uv, float2 center, float centerW, float2 gradient, float2 texel)
{
    float tapW = 1.0 / z;
    float centerZ = 1.0 / centerW;
    float tapOffset = PlaneOffset(z, uv, center, centerW, gradient);
    float centerOffset = PlaneOffset(centerZ, center, uv, tapW,
                                     InverseDepthGradient(uv, tapW, texel));
    return tapOffset * centerOffset > 0.0 &&
           min(abs(tapOffset), abs(centerOffset)) < kBendMaxOffset * PlaneTolerance(centerZ);
}

float main(in float4 position : SV_Position, in float2 texCoord : TEXCOORD) : SV_Target
{
    float2 texel = float2(g_PushConstants.InverseOcclusionWidth, g_PushConstants.InverseOcclusionHeight);
    float2 center = DepthTexelCenter(texCoord);
    float centerW = InverseDepthAt(center);
    float2 gradient = InverseDepthGradient(center, centerW, texel);
    int firstTap = (g_PushConstants.Flags & kFlagSecondBlur) != 0u ? kSecondBlurFirstTap
                                                                   : kBlurFirstTap;
    float sum = 0.0;
    float weightSum = 0.0;
    [unroll] for (int y = 0; y < kBlurTapCount; ++y)
    {
        [unroll] for (int x = 0; x < kBlurTapCount; ++x)
        {
            float2 uv = texCoord + float2(x + firstTap, y + firstTap) * texel;
            float2 tap = DepthTexelCenter(uv);
            float z = LinearDepth(SampleDepth(uv));
            float weight = PlaneCloseness(z, tap, center, centerW, gradient);
            [branch] if (weight < kBendTestCloseness)
            {
                if (MeetsAtBend(z, tap, center, centerW, gradient, texel))
                    weight = 1.0;
            }
            sum += SampleOcclusion(uv) * weight;
            weightSum += weight;
        }
    }
    if (weightSum < kWeightEpsilon)
        return SampleOcclusion(texCoord);
    return sum / weightSum;
}
