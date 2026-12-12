# DIRECTX_DXC_TOOL is a plain path from vcpkg on Windows and a two-element
# "LD_LIBRARY_PATH=...;<dxc>" list from the vendored dxc-bin elsewhere, which
# works because Ninja runs commands through /bin/sh.
if(NOT REBLUE_DXC)
    if(DIRECTX_DXC_TOOL)
        set(REBLUE_DXC "${DIRECTX_DXC_TOOL}" CACHE STRING "dxc compiler command" FORCE)
    else()
        find_program(REBLUE_DXC NAMES dxc dxc.exe REQUIRED)
    endif()
endif()
message(STATUS "reblue: dxc at ${REBLUE_DXC}")

set(REBLUE_HLSL_DIR "${CMAKE_CURRENT_SOURCE_DIR}/src/gpu/shaders/hlsl")
# dxc emits no header deps, so each shader depends on every .hlsli beside it.
file(GLOB REBLUE_HLSL_INCLUDES "${REBLUE_HLSL_DIR}/*.hlsli")

# reblue_host_shader(<stem> <profile> [dxc args...]) emits
# <stem>.hlsl.<dxil|spirv>.h exposing g_<stem>_<dxil|spirv>, once per backend
# in the build, and adds each header to the exes that consume that form.
function(reblue_host_shader STEM PROFILE)
    foreach(target_list IN ITEMS REBLUE_D3D12_TARGETS REBLUE_VULKAN_TARGETS)
        if(NOT ${target_list})
            continue()
        endif()

        if(target_list STREQUAL "REBLUE_D3D12_TARGETS")
            set(ext dxil)
            set(format_args "")
        else()
            set(ext spirv)
            # Keep cbuffer byte offsets identical to D3D, and match D3D clip space.
            set(format_args -spirv -fvk-use-dx-layout)
            if(PROFILE MATCHES "^vs")
                list(APPEND format_args -fvk-invert-y)
            endif()
        endif()

        set(out "${REBLUE_GEN_DIR}/src/gpu/shaders/hlsl/${STEM}.hlsl.${ext}.h")
        add_custom_command(
            OUTPUT "${out}"
            COMMAND ${REBLUE_DXC}
                    -T ${PROFILE} -HV 2021 -all-resources-bound
                    -Wno-ignored-attributes ${format_args}
                    -I "${CMAKE_CURRENT_SOURCE_DIR}"
                    -Fh "${out}" "${REBLUE_HLSL_DIR}/${STEM}.hlsl"
                    -Vn g_${STEM}_${ext} ${ARGN}
            DEPENDS "${REBLUE_HLSL_DIR}/${STEM}.hlsl" ${REBLUE_HLSL_INCLUDES}
                    "${REBLUE_SHADER_COMMON_H}"
            COMMENT "Compiling ${STEM}.hlsl (${PROFILE}, ${ext})"
            VERBATIM)
        foreach(target IN LISTS ${target_list})
            target_sources(${target} PRIVATE "${out}")
        endforeach()
    endforeach()
endfunction()

# Sets out_var to the DXC libraries the runtime shader linker and
# reblue_prelink both load.
function(reblue_dxc_runtime_files out_var)
    get_filename_component(dxc_dir "${DIRECTX_DXC_TOOL}" DIRECTORY)
    set(${out_var} "${dxc_dir}/dxcompiler.dll" "${dxc_dir}/dxil.dll" PARENT_SCOPE)
endfunction()
