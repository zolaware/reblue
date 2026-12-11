#include "ao_common.hlsli"

float UpsampleOcclusion(float2 texCoord, float z)
{
    float2 texel = float2(g_PushConstants.InverseOcclusionWidth, g_PushConstants.InverseOcclusionHeight);
    float2 coord = texCoord / texel - 0.5;
    float2 base = floor(coord);
    float2 f = coord - base;
    float sum = 0.0;
    float weightSum = 0.0;
    [unroll] for (int y = 0; y < 2; ++y)
    {
        [unroll] for (int x = 0; x < 2; ++x)
        {
            float2 uv = (base + float2(x, y) + 0.5) * texel;
            float bilinear = (x == 0 ? 1.0 - f.x : f.x) * (y == 0 ? 1.0 - f.y : f.y);
            float weight = bilinear * DepthCloseness(LinearDepth(SampleDepth(uv)), z);
            sum += SampleOcclusion(uv, kPointSampler) * weight;
            weightSum += weight;
        }
    }
    return weightSum < kWeightEpsilon ? SampleOcclusion(texCoord, kLinearSampler)
                                     : sum / weightSum;
}

float4 main(in float4 position : SV_Position, in float2 texCoord : TEXCOORD) : SV_Target
{
    float d = SampleDepth(texCoord);
    if (d >= kFarDepth)
        return float4(1.0, 1.0, 1.0, 1.0);
    float z = LinearDepth(d);

    // At scene resolution the AO and color pixels already line up.
    float ao;
    [branch] if (g_PushConstants.FullResolution != 0u)
        ao = SampleOcclusion(texCoord, kPointSampler);
    else
        ao = UpsampleOcclusion(texCoord, z);

    float fade = 1.0 - smoothstep(g_PushConstants.FadeStart, g_PushConstants.FadeEnd, z);
    ao = lerp(1.0, ao, g_PushConstants.Strength * fade);
    return float4(ao, ao, ao, 1.0);
}
