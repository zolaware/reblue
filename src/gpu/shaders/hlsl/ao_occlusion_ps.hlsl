#include "ao_common.hlsli"

static const uint  kDirectionCount   = 6u;
static const uint  kStepCount        = 4u;
static const float kTwoPi            = 6.28318530718;
static const float kNoisePeriod      = 4.0;
// Largest march length, as a fraction of the screen.
static const float kMaxScreenRadius  = 0.1;
static const float kBias             = 0.1;
static const float kIntensity        = 1.5;
static const float kMinDistanceSq    = 1e-8;

float InterleavedGradientNoise(float2 p)
{
    return frac(52.9829189 * frac(dot(p, float2(0.06711056, 0.00583715))));
}

float3 PositionAt(float2 uv)
{
    float2 center = DepthTexelCenter(uv);
    return ViewPosition(center, LinearDepth(SampleDepth(center)));
}

float main(in float4 position : SV_Position, in float2 texCoord : TEXCOORD) : SV_Target
{
    texCoord = DepthTexelCenter(texCoord);
    float d = SampleDepth(texCoord);
    if (d >= kFarDepth)
        return 1.0;

    float2 texel = float2(g_PushConstants.InverseDepthWidth, g_PushConstants.InverseDepthHeight);
    float3 p = ViewPosition(texCoord, LinearDepth(d));

    float3 toLeft  = PositionAt(texCoord - float2(texel.x, 0.0)) - p;
    float3 toRight = PositionAt(texCoord + float2(texel.x, 0.0)) - p;
    float3 toUp    = PositionAt(texCoord - float2(0.0, texel.y)) - p;
    float3 toDown  = PositionAt(texCoord + float2(0.0, texel.y)) - p;
    float3 dx = abs(toRight.z) < abs(toLeft.z) ? toRight : toLeft;
    float3 dy = abs(toDown.z) < abs(toUp.z) ? toDown : toUp;
    float3 n = normalize(cross(dx, dy));
    if (dot(n, p) > 0.0)
        n = -n;

    float radius = g_PushConstants.Radius;
    float2 march = float2(radius * g_PushConstants.ProjectionM11,
                          radius * g_PushConstants.ProjectionM22) / p.z * 0.5;
    float longest = max(march.x, march.y);
    if (longest > kMaxScreenRadius)
        march *= kMaxScreenRadius / longest;
    if (all(march < texel))
        return 1.0;

    float rotation = InterleavedGradientNoise(fmod(floor(position.xy), kNoisePeriod)) * kTwoPi;
    float radiusSq = radius * radius;
    float total = 0.0;
    for (uint i = 0u; i < kDirectionCount; ++i)
    {
        float angle = rotation + kTwoPi * (float)i / (float)kDirectionCount;
        float2 direction = float2(cos(angle), sin(angle)) * march;
        float best = 0.0;
        for (uint j = 1u; j <= kStepCount; ++j)
        {
            float2 uv = texCoord + direction * ((float)j / (float)kStepCount);
            if (any(uv < 0.0) || any(uv > 1.0))
                continue;
            float3 v = PositionAt(uv) - p;
            float distanceSq = dot(v, v);
            float facing = dot(v * rsqrt(max(distanceSq, kMinDistanceSq)), n);
            float contribution = max(0.0, facing - kBias) * saturate(1.0 - distanceSq / radiusSq);
            best = max(best, contribution);
        }
        total += best;
    }
    float occlusion = saturate(total / (float)kDirectionCount * kIntensity);
    return 1.0 - occlusion;
}
