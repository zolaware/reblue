#include "ao_common.hlsli"

static const float kPi = 3.14159265359;
static const float kNoisePeriod = 4.0;
static const float kMaxScreenRadius = 0.1;
static const float kMinLengthSq = 1e-8;
// Keep depth quantization and texel snapping from turning tangent samples into blockers.
static const float kSurfaceBias = 0.01;

float3 SurfaceOffset(float2 uv, float2 texel, float3 p)
{
    if (any(uv < 0.0) || any(uv >= 1.0))
        return 0.0;

    float2 center = clamp(DepthTexelCenter(uv), 0.5 * texel, 1.0 - 0.5 * texel);
    float d = SampleDepth(center);
    if (d >= kFarDepth)
        return 0.0;

    return ViewPosition(center, LinearDepth(d)) - p;
}

float3 ClosestTangent(float2 uv, float2 step, float2 texel, float3 p)
{
    float3 before = SurfaceOffset(uv - step, texel, p);
    float3 after = SurfaceOffset(uv + step, texel, p);
    if (!any(before) || (any(after) && abs(after.z) < abs(before.z)))
        return after;
    return before;
}

float SearchHorizon(float2 uv, float2 ray, float2 texel, float3 p, float3 normal,
                    float3 toCamera, float openCos, float radiusSq, uint stepCount)
{
    float horizonCos = openCos;
    for (uint step = 1u; step <= stepCount; ++step)
    {
        float fraction = (float)step / (float)stepCount;
        float3 offset = SurfaceOffset(uv + ray * (fraction * fraction), texel, p);
        float distanceSq = dot(offset, offset);
        if (distanceSq <= kMinLengthSq || distanceSq >= radiusSq)
            continue;

        float3 direction = offset * rsqrt(distanceSq);
        if (dot(direction, normal) <= kSurfaceBias)
            continue;

        // Fade distant samples toward the unoccluded tangent horizon.
        float sampleCos = dot(direction, toCamera);
        float falloff = 1.0 - distanceSq / radiusSq;
        horizonCos = max(horizonCos, lerp(openCos, sampleCos, falloff));
    }
    return horizonCos;
}

// Integral from 0 to horizon of (normalView*cos(t) + normalSide*sin(t))*sin(t).
// The two normal components are the projection into this slice, including its length.
float IntegrateArc(float horizonCos, float normalView, float normalSide)
{
    float cosine = clamp(horizonCos, -1.0, 1.0);
    float sineSq = saturate(1.0 - cosine * cosine);
    return 0.5 * (normalView * sineSq +
                  normalSide * (acos(cosine) - sqrt(sineSq) * cosine));
}

float main(in float4 position : SV_Position, in float2 texCoord : TEXCOORD) : SV_Target
{
    float2 texel = float2(g_PushConstants.InverseDepthWidth, g_PushConstants.InverseDepthHeight);
    float2 uv = clamp(DepthTexelCenter(texCoord), 0.5 * texel, 1.0 - 0.5 * texel);
    float d = SampleDepth(uv);
    if (d >= kFarDepth)
        return 1.0;

    float3 p = ViewPosition(uv, LinearDepth(d));
    float radius = g_PushConstants.Radius;
    float2 march = radius * float2(g_PushConstants.ProjectionM11, g_PushConstants.ProjectionM22) /
                   (2.0 * p.z);
    float longest = max(march.x, march.y);
    if (longest > kMaxScreenRadius)
        march *= kMaxScreenRadius / longest;
    if (all(march < texel))
        return 1.0;

    float3 dx = ClosestTangent(uv, float2(texel.x, 0.0), texel, p);
    float3 dy = ClosestTangent(uv, float2(0.0, texel.y), texel, p);
    if (!any(dx) || !any(dy))
        return 1.0;

    float3 n = cross(normalize(dx), normalize(dy));
    if (dot(n, n) <= kMinLengthSq)
        return 1.0;
    n = normalize(n);
    float3 toCamera = normalize(-p);
    if (dot(n, toCamera) < 0.0)
        n = -n;

    uint sliceCount = AODirectionCount() / 2u;
    uint stepCount = AOStepCount();
    float rotation = InterleavedGradientNoise(fmod(floor(position.xy), kNoisePeriod)) *
                     (kPi / (float)sliceCount);
    float normalView = dot(n, toCamera);
    float visible = 0.0;
    float unoccluded = 0.0;
    for (uint slice = 0u; slice < sliceCount; ++slice)
    {
        float angle = rotation + kPi * (float)slice / (float)sliceCount;
        float2 axis;
        sincos(angle, axis.y, axis.x);
        float3 screenAxis = float3(axis, 0.0);
        float3 tangent = normalize(screenAxis - dot(screenAxis, toCamera) * toCamera);
        float normalSide = dot(n, tangent);
        float projectionLengthSq = normalView * normalView + normalSide * normalSide;
        if (projectionLengthSq <= kMinLengthSq)
            continue;

        // Each side begins at the tangent plane and searches toward the view vector.
        float openCos = clamp(-normalSide * rsqrt(projectionLengthSq), -1.0, 1.0);
        float2 ray = float2(axis.x, -axis.y) * march;
        float positiveHorizon = SearchHorizon(uv, ray, texel, p, n, toCamera,
                                              openCos, radius * radius, stepCount);
        float negativeHorizon = SearchHorizon(uv, -ray, texel, p, n, toCamera,
                                              -openCos, radius * radius, stepCount);
        visible += IntegrateArc(positiveHorizon, normalView, normalSide) +
                   IntegrateArc(negativeHorizon, normalView, -normalSide);
        // The two open arc angles sum to pi, simplifying their combined integral.
        unoccluded += normalView + normalSide * asin(-openCos);
    }

    // Normalize by the same quadrature on an open surface to suppress slice-count banding.
    return unoccluded > kWeightEpsilon ? saturate(visible / unoccluded) : 1.0;
}
