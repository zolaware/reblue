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

# reblue_host_shader(<folder> <stem> <profile> [dxc args...]) emits
# <folder>/<stem>.hlsl.<dxil|spirv>.h exposing g_<stem>_<dxil|spirv>, once per
# backend in the build, and adds each header to the exes that consume that form.
function(reblue_host_shader FOLDER STEM PROFILE)
    set(source "${CMAKE_CURRENT_SOURCE_DIR}/${FOLDER}/${STEM}.hlsl")
    # dxc emits no header deps, so each shader depends on every .hlsli beside
    # it.
    file(GLOB includes CONFIGURE_DEPENDS
         "${CMAKE_CURRENT_SOURCE_DIR}/${FOLDER}/*.hlsli")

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

        set(out "${REBLUE_GEN_DIR}/${FOLDER}/${STEM}.hlsl.${ext}.h")
        add_custom_command(
            OUTPUT "${out}"
            COMMAND ${REBLUE_DXC}
                    -T ${PROFILE} -HV 2021 -all-resources-bound
                    -Wno-ignored-attributes ${format_args}
                    -I "${CMAKE_CURRENT_SOURCE_DIR}"
                    -Fh "${out}" "${source}"
                    -Vn g_${STEM}_${ext} ${ARGN}
            DEPENDS "${source}" ${includes} "${REBLUE_SHADER_COMMON_H}"
            COMMENT "Compiling ${STEM}.hlsl (${PROFILE}, ${ext})"
            VERBATIM)
        foreach(target IN LISTS ${target_list})
            target_sources(${target} PRIVATE "${out}")
        endforeach()
    endforeach()
endfunction()
