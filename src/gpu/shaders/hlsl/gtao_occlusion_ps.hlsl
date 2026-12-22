#include "ao_common.hlsli"

static const float kPi = 3.14159265359;
static const float kNoisePeriod = 4.0;
static const float kMaxScreenRadius = 0.1;
static const float kMinLengthSq = 1e-8;
// Keep depth quantization and texel snapping from turning tangent samples into blockers.
static const float kSurfaceBias = 0.05;

// The normals of this many surrounding points are averaged into a pixel's own.
static const uint kNormalTapCount = 4u;
// How far those points lie, as a fraction of the AO radius.
static const float kNormalReach = 0.3;
// Cosines between two normals at which the average starts to and fully takes a point.
static const float kNormalCosStart = 0.0;
static const float kNormalCosFull = 0.4;
// Only decides where no surrounding point counts. More would keep the polygon edges.
static const float kOwnNormalWeight = 0.001;
static const float kGoldenAngle = 2.39996323;

// Steps on each side of a slice. With fewer, the gaps between far steps skip over
// thin occluders in some pixels and not in others, which the blur leaves as grain.
uint GTAOStepCount()
{
    const uint3 counts = uint3(4u, 8u, 12u);
    return counts[g_PushConstants.Quality];
}

float3 SurfaceOffset(float2 uv, float2 texel, float3 p)
{
    if (any(uv < 0.0) || any(uv >= 1.0))
        return 0.0;

    float2 center = clamp(SearchTexelCenter(uv), 0.5 * texel, 1.0 - 0.5 * texel);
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

// Normal of the polygon at p, facing the camera. Zero where the depth gives none.
float3 PolygonNormal(float2 uv, float2 texel, float3 p)
{
    float3 dx = ClosestTangent(uv, float2(texel.x, 0.0), texel, p);
    float3 dy = ClosestTangent(uv, float2(0.0, texel.y), texel, p);
    if (!any(dx) || !any(dy))
        return 0.0;

    float3 n = cross(normalize(dx), normalize(dy));
    if (dot(n, n) <= kMinLengthSq)
        return 0.0;
    n = normalize(n);
    return dot(n, p) > 0.0 ? -n : n;
}

// Depth only gives the flat normal of each polygon, so the occlusion would jump
// at every polygon edge of a round shape. Averaging the normals around the pixel
// rounds the shape again. Surfaces at a steep angle to each other stay apart.
float3 SmoothNormal(float2 uv, float2 texel, float3 p, float3 normal, float2 march,
                    float noise, float jitter)
{
    float2 reach = march * kNormalReach;
    if (all(reach < texel))
        return normal;

    float maxDistance = 1.5 * kNormalReach * g_PushConstants.Radius;
    float3 sum = normal * kOwnNormalWeight;
    for (uint tap = 0u; tap < kNormalTapCount; ++tap)
    {
        // Even steps outward put more points near the center, which thin shapes need.
        float distanceFraction = ((float)tap + jitter) / (float)kNormalTapCount;
        float angle = kGoldenAngle * (float)tap + 2.0 * kPi * noise;
        float2 axis;
        sincos(angle, axis.y, axis.x);
        float2 tapUv = uv + axis * distanceFraction * reach;
        float3 offset = SurfaceOffset(tapUv, texel, p);
        float nearness = saturate(1.0 - dot(offset, offset) / (maxDistance * maxDistance));
        if (!any(offset) || nearness <= 0.0)
            continue;

        float3 tapNormal = PolygonNormal(tapUv, texel, p + offset);
        float likeness = saturate((dot(tapNormal, normal) - kNormalCosStart) /
                                  (kNormalCosFull - kNormalCosStart));
        sum += tapNormal * (likeness * nearness * (1.0 - 0.75 * distanceFraction * distanceFraction));
    }
    return normalize(sum);
}

float SearchHorizon(float2 uv, float2 ray, float2 texel, float3 p, float3 normal,
                    float3 toCamera, float openCos, float radiusSq, uint stepCount,
                    float jitter)
{
    float horizonCos = openCos;
    // A step under one texel reads the center texel again. One texel always
    // leaves it, as the longer axis of the step then covers at least 0.7 texel.
    float minFraction = saturate(1.0 / length(ray / texel));
    for (uint step = 1u; step <= stepCount; ++step)
    {
        float fraction = ((float)step - 1.0 + jitter) / (float)stepCount;
        float3 offset = SurfaceOffset(uv + ray * max(fraction * sqrt(fraction), minFraction), texel, p);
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
    // The composite fades this pixel out entirely.
    if (p.z >= g_PushConstants.FadeEnd)
        return 1.0;
    float radius = g_PushConstants.Radius;
    float2 march = radius * float2(g_PushConstants.ProjectionM11, g_PushConstants.ProjectionM22) /
                   (2.0 * p.z);
    float longest = max(march.x, march.y);
    if (longest > kMaxScreenRadius)
        march *= kMaxScreenRadius / longest;
    if (all(march < texel))
        return 1.0;

    float3 n = PolygonNormal(uv, texel, p);
    if (!any(n))
        return 1.0;
    float jitter = StepJitter(position.xy);
    float noise = InterleavedGradientNoise(fmod(floor(position.xy), kNoisePeriod));
    n = SmoothNormal(uv, texel, p, n, march, noise, jitter);
    float3 toCamera = normalize(-p);
    if (dot(n, toCamera) < 0.0)
        n = -n;

    uint sliceCount = AODirectionCount() / 2u;
    uint stepCount = GTAOStepCount();
    float rotation = noise * (kPi / (float)sliceCount);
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
                                              openCos, radius * radius, stepCount, jitter);
        float negativeHorizon = SearchHorizon(uv, -ray, texel, p, n, toCamera,
                                              -openCos, radius * radius, stepCount, jitter);
        visible += IntegrateArc(positiveHorizon, normalView, normalSide) +
                   IntegrateArc(negativeHorizon, normalView, -normalSide);
        // The two open arc angles sum to pi, simplifying their combined integral.
        unoccluded += normalView + normalSide * asin(-openCos);
    }

    // Normalize by the same quadrature on an open surface to suppress slice-count banding.
    return unoccluded > kWeightEpsilon ? saturate(visible / unoccluded) : 1.0;
}
