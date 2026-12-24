#pragma once

#include "host_bindings.hlsli"

struct PushConstants
{
    HOST_CONSTANTS_BEGIN float2 uScale;
    float2 uTranslate;
    uint uTexSlot;
    uint uSampSlot;
};

HOST_CONSTANTS(PushConstants);
