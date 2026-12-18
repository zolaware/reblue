#include "copy_common.hlsli"

Texture2D<float4> g_Texture2DDescriptorHeap[] : register(t0, space0);
SamplerState     g_SamplerDescriptorHeap[]   : register(s0, space3);

static const uint kMaxBoxTaps = 16u;

// A negative Param1 asks for an area-weighted average over the destination
// pixel's footprint, for a ratio that is not a whole number.
float4 AreaAverage(Texture2D<float4> tex, float2 position, float2 uvPerPixel)
{
    uint2 dims;
    tex.GetDimensions(dims.x, dims.y);
    float2 ratio = float2(dims) * uvPerPixel;
    float2 lo = floor(position) * ratio;
    float2 hi = lo + ratio;
    int2 first = int2(floor(lo));
    int2 last = min(int2(ceil(hi)) - 1, int2(dims) - 1);
    last = min(last, first + (int)kMaxBoxTaps);
    float4 acc = 0.0;
    float total = 0.0;
    [loop] for (int y = first.y; y <= last.y; ++y)
    {
        float wy = min(hi.y, y + 1.0) - max(lo.y, (float)y);
        [loop] for (int x = first.x; x <= last.x; ++x)
        {
            float w = (min(hi.x, x + 1.0) - max(lo.x, (float)x)) * wy;
            acc += tex.Load(int3(x, y, 0)) * w;
            total += w;
        }
    }
    return total > 0.0 ? acc / total : tex.Load(int3(first, 0));
}

float4 main(in float4 position : SV_Position, in float2 texCoord : TEXCOORD) : SV_Target
{
    Texture2D<float4> tex = g_Texture2DDescriptorHeap[g_PushConstants.ResourceDescriptorIndex];
    float2 uvPerPixel = abs(float2(ddx(texCoord.x), ddy(texCoord.y)));
    float3 rgb;
    float a;
    if (g_PushConstants.Param1 < 0.0)
    {
        float4 s = AreaAverage(tex, position.xy, uvPerPixel);
        rgb = s.rgb;
        a = s.a;
    }
    else
    {
        uint ratio = (uint)(g_PushConstants.Param1 + 0.5);
        if (ratio >= 2u)
        {
            uint taps = min(ratio, kMaxBoxTaps);
            int2 base = int2(position.xy) * (int)ratio;
            float4 acc = 0.0;
            [loop] for (uint y = 0u; y < taps; ++y)
            {
                int oy = (int)((y * ratio + ratio / 2u) / taps);
                [loop] for (uint x = 0u; x < taps; ++x)
                {
                    int ox = (int)((x * ratio + ratio / 2u) / taps);
                    acc += tex.Load(int3(base.x + ox, base.y + oy, 0));
                }
            }
            rgb = acc.rgb / (float)(taps * taps);
            a = acc.a / (float)(taps * taps);
        }
        else
        {
            float4 s = tex.Sample(g_SamplerDescriptorHeap[0], texCoord);
            rgb = s.rgb;
            a = s.a;
        }
    }
    return float4(rgb * g_PushConstants.Param0, a);
}
