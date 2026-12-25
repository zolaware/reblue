# Codegen and the host shaders compile with the dxc in this folder, the
# dxc_directory of reblue_manifest.toml. DIRECTX_DXC_TOOL is a plain path from
# vcpkg on Windows and a two-element "LD_LIBRARY_PATH=...;<dxc>" list from
# thirdparty/dxc-bin elsewhere.
set(dxc_dir "${CMAKE_CURRENT_SOURCE_DIR}/out/dxc")
if(WIN32)
    cmake_path(GET DIRECTX_DXC_TOOL PARENT_PATH dxc_tool_dir)
    file(COPY "${DIRECTX_DXC_TOOL}" "${dxc_tool_dir}/dxcompiler.dll"
              "${dxc_tool_dir}/dxil.dll"
         DESTINATION "${dxc_dir}")
    set(REBLUE_DXC "${dxc_dir}/dxc.exe")
else()
    list(GET DIRECTX_DXC_TOOL 0 dxc_library_path)
    list(GET DIRECTX_DXC_TOOL 1 dxc_tool)
    string(REPLACE "=" "='" dxc_library_path "${dxc_library_path}'")
    set(REBLUE_DXC "${dxc_dir}/dxc")
    file(CONFIGURE OUTPUT "${REBLUE_DXC}" @ONLY NEWLINE_STYLE UNIX CONTENT
"#!/bin/sh
export @dxc_library_path@
exec '@dxc_tool@' \"$@\"
")
    file(CHMOD "${REBLUE_DXC}" PERMISSIONS
        OWNER_READ OWNER_WRITE OWNER_EXECUTE GROUP_READ GROUP_EXECUTE
        WORLD_READ WORLD_EXECUTE)
endif()
message(STATUS "reblue: dxc at ${REBLUE_DXC}")

# reblue_host_shader(<folder> <stem> <profile> [dxc args...]) emits
# <folder>/<stem>.hlsl.<dxil|spirv>.h exposing g_<stem>_<dxil|spirv>, once per
# backend in the build, and adds each header to the exes that consume that form.
function(reblue_host_shader FOLDER STEM PROFILE)
    set(source "${CMAKE_CURRENT_SOURCE_DIR}/${FOLDER}/${STEM}.hlsl")
    # dxc emits no header deps, so each shader depends on every .hlsli beside
    # it and every .hlsli of the gpu module.
    file(GLOB includes CONFIGURE_DEPENDS
         "${CMAKE_CURRENT_SOURCE_DIR}/${FOLDER}/*.hlsli"
         "${CMAKE_CURRENT_SOURCE_DIR}/src/gpu/shaders/hlsl/*.hlsli")
    list(REMOVE_DUPLICATES includes)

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
            DEPENDS "${source}" ${includes}
            COMMENT "Compiling ${STEM}.hlsl (${PROFILE}, ${ext})"
            VERBATIM)
        foreach(target IN LISTS ${target_list})
            target_sources(${target} PRIVATE "${out}")
        endforeach()
    endforeach()
endfunction()
