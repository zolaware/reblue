#pragma once

#include "host_bindings.hlsli"

struct PushConstants
{
    HOST_CONSTANTS_BEGIN uint ResourceDescriptorIndex;
    float Param0;
    float Param1;
};

HOST_CONSTANTS(PushConstants);
