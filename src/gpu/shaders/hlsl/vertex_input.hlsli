#ifndef VERTEX_INPUT_HLSLI
#define VERTEX_INPUT_HLSLI

// Bits of a D3DDECLTYPE value. The fetch format is in bits 0-5, and bits 10-21
// select the source of each result component. 0-3 is a fetched component, 4 is
// zero and 5 is one.
#define VERTEX_FORMAT_8_8_8_8      6
#define VERTEX_FORMAT_16_16        25
#define VERTEX_FORMAT_16_16_16_16  26
#define VERTEX_TYPE_INTEGER        (1 << 9)

// Type 0 is an input the vertex declaration omits.
float4 decodeVertexInput(uint type, uint4 value, float omittedW)
{
    if (type == 0)
        return float4(0.0, 0.0, 0.0, omittedW);

    uint format = type & 0x3F;
    uint4 order = (type >> uint4(10, 13, 16, 19)) & 0x7;

    if (format == VERTEX_FORMAT_8_8_8_8)
        return float4((value.x >> (order * 8)) & 0xFF) / 255.0;

    float4 result = asfloat(value);
    if (format == VERTEX_FORMAT_16_16 || format == VERTEX_FORMAT_16_16_16_16)
    {
        // The 32-bit byte swap of a vertex buffer leaves the first of two 16-bit
        // values in the high half.
        result = float4(int4(value.x, value.x << 16, value.y, value.y << 16) >> 16);
        if ((type & VERTEX_TYPE_INTEGER) == 0)
            result = max(result / 32767.0, -1.0);
    }

    return select(order == 4, 0.0, select(order == 5, 1.0, result));
}

#endif
