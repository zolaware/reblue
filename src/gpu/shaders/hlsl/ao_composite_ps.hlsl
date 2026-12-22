#include "ao_common.hlsli"

float UpsampleOcclusion(float2 texCoord, float z)
{
    float2 texel = float2(g_PushConstants.InverseOcclusionWidth, g_PushConstants.InverseOcclusionHeight);
    float2 coord = texCoord / texel - 0.5;
    float2 base = floor(coord);
    float2 f = coord - base;
    float2 depthTexel = float2(g_PushConstants.InverseDepthWidth, g_PushConstants.InverseDepthHeight);
    float2 center = DepthTexelCenter(texCoord);
    float centerW = 1.0 / z;
    float2 gradient = InverseDepthGradient(center, centerW, depthTexel);
    float sum = 0.0;
    float weightSum = 0.0;
    float closest = 0.0;
    float closestOcclusion = 1.0;
    [unroll] for (int y = 0; y < 2; ++y)
    {
        [unroll] for (int x = 0; x < 2; ++x)
        {
            float2 uv = (base + float2(x, y) + 0.5) * texel;
            float bilinear = (x == 0 ? 1.0 - f.x : f.x) * (y == 0 ? 1.0 - f.y : f.y);
            float closeness = PlaneCloseness(LinearDepth(SampleDepth(uv)), DepthTexelCenter(uv),
                                             center, centerW, gradient);
            float occlusion = SampleOcclusion(uv);
            float weight = bilinear * closeness;
            sum += occlusion * weight;
            weightSum += weight;
            if (closeness > closest)
            {
                closest = closeness;
                closestOcclusion = occlusion;
            }
        }
    }
    if (weightSum >= kWeightEpsilon)
        return sum / weightSum;
    // A plain bilinear tap here would pull in the occlusion of a surface at another
    // depth. Take the texel nearest in depth, or none when no texel is close, as on
    // thin geometry no half size texel landed on.
    return closestOcclusion;
}

float4 main(in float4 position : SV_Position, in float2 texCoord : TEXCOORD) : SV_Target
{
    float d = SampleDepth(texCoord);
    if (d >= kFarDepth)
        return float4(1.0, 1.0, 1.0, 1.0);
    float z = LinearDepth(d);
    float fade = 1.0 - smoothstep(g_PushConstants.FadeStart, g_PushConstants.FadeEnd, z);
    float amount = g_PushConstants.Strength * fade;
    if (amount <= 0.0)
        return float4(1.0, 1.0, 1.0, 1.0);

    // At scene resolution the AO and color pixels already line up.
    float ao;
    [branch] if ((g_PushConstants.Flags & kFlagFullResolution) != 0u)
        ao = SampleOcclusion(texCoord);
    else
        ao = UpsampleOcclusion(texCoord, z);

    ao = lerp(1.0, ao, amount);
    return float4(ao, ao, ao, 1.0);
}
