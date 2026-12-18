cmake_minimum_required(VERSION 3.25)
project(reblue VERSION 1.6.0 LANGUAGES C CXX)

include(CMakeDependentOption)

cmake_dependent_option(REBLUE_D3D12
    "Build the D3D12 renderer backend (OFF selects Vulkan)" ON "WIN32" OFF)
cmake_dependent_option(REBLUE_VULKAN_EXE
    "Build reblue_vk.exe alongside the D3D12 one" ON "WIN32;REBLUE_D3D12" OFF)
option(REBLUE_BUILD_INSTALLER "Build the built-in first-run disc installer" ON)
option(REBLUE_PSO_CAP "Compile in the PSO predictor miss capture" OFF)
option(REBLUE_PROFILING "Compile in Tracy zones (never in Release)" ON)
option(REBLUE_PCH "Precompile the hot shared headers" ON)
option(REBLUE_ALLOW_EMPTY_SHADER_CACHE "Configure with no .vso/.pso blobs in assets/, accepting an executable that draws nothing but menus" OFF)

set(REBLUE_TARGETS reblue)
set(REBLUE_D3D12_TARGETS "")
if(REBLUE_D3D12)
    set(REBLUE_D3D12_TARGETS reblue)
endif()
if(REBLUE_VULKAN_EXE)
    list(APPEND REBLUE_TARGETS reblue_vk)
endif()
set(REBLUE_VULKAN_TARGETS ${REBLUE_TARGETS})
if(REBLUE_D3D12)
    list(REMOVE_ITEM REBLUE_VULKAN_TARGETS reblue)
endif()

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
if(WIN32)
    enable_language(RC)
endif()

# Match the SDK's x86-64 baseline in every target, the recompiled code included.
if(NOT MSVC AND CMAKE_SYSTEM_PROCESSOR MATCHES "x86_64|AMD64")
    add_compile_options(-march=x86-64-v2)
endif()

set(REBLUE_GEN_DIR "${CMAKE_CURRENT_BINARY_DIR}/generated")
set(REBLUE_SHADER_COMMON_H
    "${CMAKE_CURRENT_SOURCE_DIR}/thirdparty/XenosRecomp/XenosRecomp/shader_common.h")
cmake_path(GET REBLUE_SHADER_COMMON_H PARENT_PATH REBLUE_SHADER_COMMON_DIR)

# Release is what ships, and a shipped build carries no profiler.
set(REBLUE_PROFILING_ON
    "$<AND:$<BOOL:${REBLUE_PROFILING}>,$<NOT:$<CONFIG:Release>>>")

set(REXSDK_DIR "" CACHE PATH "Path to the rexglue-sdk source tree, empty for an installed SDK")
if(REXSDK_DIR)
    add_subdirectory("${REXSDK_DIR}" rexglue-sdk)
else()
    find_package(rexglue 0.15.0 REQUIRED CONFIG)
endif()
rexglue_project(reblue)
if(WIN32)
    find_package(directx-dxc CONFIG REQUIRED)
endif()
add_subdirectory(thirdparty)

foreach(target IN LISTS REBLUE_TARGETS)
    add_executable(${target})
    set_target_properties(${target} PROPERTIES WIN32_EXECUTABLE ON)
endforeach()

# One library per module directory under src/, lowest layer first. Each links
# the modules below it, and the exes link every one of them. They are OBJECT
# and never STATIC. A static archive omits the REX_HOOK symbols.
set(REBLUE_MODULES core platform vfs audio gpu engine ui installer)
set(REBLUE_MODULE_TARGETS "")
foreach(module IN LISTS REBLUE_MODULES)
    add_library(reblue_${module} OBJECT)
    target_link_libraries(reblue_${module} PRIVATE ${REBLUE_MODULE_TARGETS})
    list(APPEND REBLUE_MODULE_TARGETS reblue_${module})
endforeach()

function(reblue_add_sources target_list)
    set(files ${ARGN})
    list(TRANSFORM files PREPEND "${CMAKE_CURRENT_SOURCE_DIR}/")
    foreach(target IN LISTS ${target_list})
        target_sources(${target} PRIVATE ${files})
    endforeach()
    source_group(TREE "${PROJECT_SOURCE_DIR}/src" PREFIX src FILES ${files})
endfunction()

# Adds each source to the library of the module directory that holds it. The
# app sources at the src/ root go to every exe.
function(reblue_sources)
    set(root_files "")
    foreach(module IN LISTS REBLUE_MODULES)
        set(${module}_files "")
    endforeach()
    foreach(file IN LISTS ARGN)
        if(NOT file MATCHES "^([^/]+)/")
            list(APPEND root_files "${file}")
        elseif(CMAKE_MATCH_1 IN_LIST REBLUE_MODULES)
            list(APPEND ${CMAKE_MATCH_1}_files "${file}")
        else()
            message(FATAL_ERROR "src/${file} is in no module directory. "
                "Add its directory to REBLUE_MODULES.")
        endif()
    endforeach()
    foreach(module IN LISTS REBLUE_MODULES)
        if(${module}_files)
            set(module_target reblue_${module})
            reblue_add_sources(module_target ${${module}_files})
        endif()
    endforeach()
    if(root_files)
        reblue_add_sources(REBLUE_TARGETS ${root_files})
    endif()
endfunction()

# For sources that reach a backend-conditional header.
function(reblue_backend_sources)
    reblue_add_sources(REBLUE_TARGETS ${ARGN})
endfunction()

# For sources that only compile against the D3D12 backend.
function(reblue_d3d12_sources)
    reblue_add_sources(REBLUE_D3D12_TARGETS ${ARGN})
endfunction()

# The include directories and profiling define every reblue target compiles
# with. shader_common.h is the one source of the SPEC_CONSTANT_* values, shared
# with the recompiler and the host HLSL.
function(reblue_apply_includes_and_profiling target)
    target_include_directories(${target} PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}" src "${REBLUE_GEN_DIR}"
        "${REBLUE_SHADER_COMMON_DIR}" "${REXGLUE_ENTRYPOINT_INCLUDE_DIR}")
    target_compile_definitions(${target} PRIVATE
        $<${REBLUE_PROFILING_ON}:REXGLUE_ENABLE_PROFILING>)
endfunction()

# reblue_stage_files(TARGETS <target>... FILES <file>...
#                    [DESTINATION <subfolder>] [LIST <variable>])
# Copies each file next to every target after it links, and appends the name
# each file has there to the list in <variable>.
function(reblue_stage_files)
    cmake_parse_arguments(PARSE_ARGV 0 ARG "" "DESTINATION;LIST" "TARGETS;FILES")
    set(names "")
    foreach(file IN LISTS ARG_FILES)
        cmake_path(GET file FILENAME name)
        if(ARG_DESTINATION)
            set(name "${ARG_DESTINATION}/${name}")
        endif()
        list(APPEND names "${name}")
    endforeach()

    foreach(target IN LISTS ARG_TARGETS)
        set(commands "")
        foreach(file name IN ZIP_LISTS ARG_FILES names)
            list(APPEND commands
                COMMAND ${CMAKE_COMMAND} -E copy_if_different
                    "${file}" "$<TARGET_FILE_DIR:${target}>/${name}")
        endforeach()
        add_custom_command(TARGET ${target} POST_BUILD ${commands} VERBATIM)
    endforeach()

    if(ARG_LIST)
        set(${ARG_LIST} ${${ARG_LIST}} ${names} PARENT_SCOPE)
    endif()
endfunction()

add_subdirectory(src)
include(cmake/generated.cmake)

if(WIN32)
    set_source_files_properties(res/windows/reblue.rc PROPERTIES COMPILE_DEFINITIONS
        "REBLUE_VER_MAJOR=${reblue_VERSION_MAJOR};REBLUE_VER_MINOR=${reblue_VERSION_MINOR};REBLUE_VER_PATCH=${reblue_VERSION_PATCH}")
endif()

# Anything listed here rebuilds the whole target when it changes, so only hot
# and stable headers belong. The COMPILE_LANGUAGE genex keeps the C sources out.
if(REBLUE_PCH)
    foreach(header IN ITEMS
            algorithm atomic chrono cstddef cstdint cstdio cstdlib cstring
            filesystem format functional memory mutex optional string
            string_view unordered_map unordered_set utility vector
            rex/ppc/hook.h rex/types.h)
        list(APPEND pch_headers "$<$<COMPILE_LANGUAGE:CXX>:<${header}$<ANGLE-R>>")
    endforeach()
    foreach(header IN ITEMS core/logging.h core/mem.h)
        list(APPEND pch_headers
            "$<$<COMPILE_LANGUAGE:CXX>:${CMAKE_CURRENT_SOURCE_DIR}/src/${header}>")
    endforeach()
endif()

# The update check speaks HTTPS: WinHTTP on Windows, libcurl elsewhere. Only
# the headers are a build dependency, since http.cpp dlopens the library. A
# build with no endpoint to ask may go without them.
if(NOT WIN32)
    find_package(CURL QUIET)
    if(NOT CURL_FOUND)
        if(REBLUE_UPDATE_BASE)
            message(FATAL_ERROR
                "libcurl headers not found, but REBLUE_UPDATE_BASE is set.")
        endif()
        message(WARNING
            "libcurl headers not found: the update and content checks compile "
            "to a stub in this build.")
    endif()
endif()

foreach(target IN LISTS REBLUE_MODULE_TARGETS)
    # Orders the library after codegen, whose reblue_funcs.h the hooks include.
    rexglue_setup_host_library(${target})
    # gpu/backend.h and gpu/gpu_profiling.h #error on this.
    target_compile_definitions(${target} PRIVATE REBLUE_SHARED_TU)
endforeach()

foreach(target IN LISTS REBLUE_MODULE_TARGETS REBLUE_TARGETS)
    reblue_apply_includes_and_profiling(${target})

    target_compile_definitions(${target} PRIVATE
        $<$<BOOL:${REBLUE_BUILD_INSTALLER}>:REBLUE_BUILD_INSTALLER>
        $<$<BOOL:${REBLUE_PSO_CAP}>:REBLUE_PSO_CAP=1>)

    # Named for their headers: an OBJECT library links nothing itself.
    target_link_libraries(${target} PRIVATE
        plume
        reblue_thirdparty
        SDL3::SDL3
        xxHash::xxhash
        # The SDK only links TracyClient into non-Release configs, so a Release
        # build that forces zones on has to pull it in itself.
        $<${REBLUE_PROFILING_ON}:rex::TracyClient>)

    # The module libraries need this for platform/update/http.cpp.
    if(NOT WIN32 AND CURL_FOUND)
        # Config mode sets the target, module mode the variable.
        if(TARGET CURL::libcurl)
            target_include_directories(${target} PRIVATE
                $<TARGET_PROPERTY:CURL::libcurl,INTERFACE_INCLUDE_DIRECTORIES>)
        else()
            target_include_directories(${target} PRIVATE ${CURL_INCLUDE_DIRS})
        endif()
        target_link_libraries(${target} PRIVATE ${CMAKE_DL_LIBS})
        target_compile_definitions(${target} PRIVATE REBLUE_HAVE_CURL)
    endif()

    # The module libraries compile with identical options and share the header
    # reblue_core builds. A define or option on one module alone breaks the
    # reuse. Each exe adds its backend define and builds its own.
    if(REBLUE_PCH)
        if(target IN_LIST REBLUE_MODULE_TARGETS AND NOT target STREQUAL reblue_core)
            target_precompile_headers(${target} REUSE_FROM reblue_core)
        else()
            target_precompile_headers(${target} PRIVATE ${pch_headers})
        endif()
    endif()
endforeach()

set(reblue_sdk_excluded
    rexgpu-xenos-null rexgpu-xenos-vulkan rexgpu-xenos-d3d12 rexhid-xinput)
# Nothing links Tracy in Release, and the app bundle holds only what it loads.
if(APPLE AND CMAKE_BUILD_TYPE STREQUAL "Release")
    list(APPEND reblue_sdk_excluded TracyClient)
endif()

foreach(target IN LISTS REBLUE_TARGETS)
    if(WIN32)
        target_sources(${target} PRIVATE res/windows/reblue.rc res/windows/reblue.manifest)
    endif()

    rexglue_setup_target(${target} EXCLUDE ${reblue_sdk_excluded})

    target_link_libraries(${target} PRIVATE ${REBLUE_MODULE_TARGETS} reblue_generated)
    if(WIN32)
        target_link_libraries(${target} PRIVATE
            winmm ole32 uuid winhttp shell32 gdi32)
    endif()
endforeach()

# rexglue_setup_target builds the recompiled code into one library both exes
# link, from the first configure after codegen has run. The SDK headers include
# tracy/Tracy.hpp when zones are on, so these objects take the headers and the
# profiling define the exes compile with.
if(TARGET reblue_recompiled)
    reblue_apply_includes_and_profiling(reblue_recompiled)
    target_link_libraries(reblue_recompiled PRIVATE
        $<${REBLUE_PROFILING_ON}:rex::TracyClient>)
endif()

# The build produces the finished reblue.app, and every file staged beside the
# exe goes to Contents/MacOS. Packaging signs and zips the bundle as it is.
if(APPLE)
    set(icon_source "${CMAKE_CURRENT_BINARY_DIR}/reblue-icon-source.png")
    set(iconset "${CMAKE_CURRENT_BINARY_DIR}/reblue.iconset")
    set(icns "${CMAKE_CURRENT_BINARY_DIR}/reblue.icns")
    # sips can decode ICO but cannot resize it, so the largest frame becomes a
    # PNG first. The source is 256px, so the Retina slots are upscaled to give
    # Finder a complete icon family.
    set(icon_commands
        COMMAND ${CMAKE_COMMAND} -E make_directory "${iconset}"
        COMMAND sips -s format png "${CMAKE_CURRENT_SOURCE_DIR}/res/reblue.ico"
                --out "${icon_source}")
    foreach(icon IN ITEMS
            16:16x16 32:16x16@2x 32:32x32 64:32x32@2x 128:128x128
            256:128x128@2x 256:256x256 512:256x256@2x 512:512x512
            1024:512x512@2x)
        string(REPLACE ":" ";" icon "${icon}")
        list(GET icon 0 size)
        list(GET icon 1 slot)
        list(APPEND icon_commands COMMAND sips -z ${size} ${size} "${icon_source}"
            --out "${iconset}/icon_${slot}.png")
    endforeach()
    # Some beta macOS toolchains reject an otherwise valid iconset.
    add_custom_command(OUTPUT "${icns}"
        ${icon_commands}
        COMMAND sh -c "iconutil -c icns \"$0\" -o \"$1\" 2>/dev/null || (echo '::warning::iconutil rejected the iconset, using the largest ICO frame' && sips -s format icns \"$2\" --out \"$1\")"
                "${iconset}" "${icns}" "${icon_source}"
        DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/res/reblue.ico"
        COMMENT "Generating reblue.icns"
        VERBATIM)
    target_sources(reblue PRIVATE "${icns}")
    set_source_files_properties("${icns}" PROPERTIES MACOSX_PACKAGE_LOCATION Resources)

    set_target_properties(reblue PROPERTIES
        MACOSX_BUNDLE ON
        MACOSX_BUNDLE_INFO_PLIST "${CMAKE_CURRENT_SOURCE_DIR}/res/macos/Info.plist.in"
        MACOSX_BUNDLE_BUNDLE_NAME "re:Blue"
        MACOSX_BUNDLE_GUI_IDENTIFIER com.zolaware.reblue
        MACOSX_BUNDLE_ICON_FILE reblue.icns
        MACOSX_BUNDLE_SHORT_VERSION_STRING "${reblue_VERSION}"
        MACOSX_BUNDLE_BUNDLE_VERSION "${reblue_VERSION}")

    # The SDK stages the Vulkan loader and its ICD manifest. volk opens
    # libvulkan.dylib before libMoltenVK.dylib, so the bundle answers both
    # names with MoltenVK and needs neither.
    add_custom_command(TARGET reblue POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E rm -rf
                "$<TARGET_FILE_DIR:reblue>/vulkan/lib/libvulkan.1.dylib"
                "$<TARGET_FILE_DIR:reblue>/vulkan/share"
        COMMAND ${CMAKE_COMMAND} -E create_symlink libMoltenVK.dylib
                "$<TARGET_FILE_DIR:reblue>/vulkan/lib/libvulkan.dylib"
        VERBATIM)
endif()

# The SDK stages the same runtime DLLs next to every host exe it configures, so
# serialize the links to keep those POST_BUILD copies off each other.
if(TARGET reblue_vk AND TARGET reblue)
    add_dependencies(reblue_vk reblue)
endif()

foreach(target IN LISTS REBLUE_D3D12_TARGETS)
    target_compile_definitions(${target} PRIVATE REBLUE_D3D12)
    target_link_libraries(${target} PRIVATE d3d12 dxgi Microsoft::DirectXShaderCompiler)
    if(PLUME_D3D12_AGILITY_SDK_ENABLED)
        find_package(directx-headers CONFIG REQUIRED)
        target_link_libraries(${target} PRIVATE Microsoft::DirectX-Headers)
    endif()
endforeach()

foreach(target IN LISTS REBLUE_VULKAN_TARGETS)
    if(WIN32)
        # plume builds VK_KHR_win32_surface straight off the HWND and reaches
        # vulkan-1.dll through volk, so this backend needs no extra libraries. The
        # D3D12 and Vulkan exes coexist in one install, so rename this one.
        set_target_properties(${target} PROPERTIES OUTPUT_NAME reblue_vk)
    elseif(APPLE)
        # plume builds VK_EXT_metal_surface straight off the CAMetalLayer and
        # reaches libMoltenVK/libvulkan through volk, so no find_package(Vulkan)
        # or X11 here either.
        target_compile_definitions(${target} PRIVATE REBLUE_MVK)
        target_link_libraries(${target} PRIVATE
            "-framework Cocoa"
            "-framework QuartzCore"
            "-framework Metal"
            "-framework Foundation"
            "-framework IOKit"
            "-framework IOSurface"
            "-framework CoreGraphics")
    else()
        # plume builds the surface through SDL3, which dlopen's the X11 or Wayland
        # client libraries itself, so nothing here links a window system.
        find_package(Vulkan REQUIRED)
        target_link_libraries(${target} PRIVATE Vulkan::Vulkan)
    endif()
endforeach()

# Only CMake knows the per-config runtime library names, so it renders the
# shipped-file list twice: a header the self-installer and the updater compile
# in, and a list the packaging script reads. Neither is part of the tree that
# ships.
set(reblue_program_files "$<TARGET_FILE_NAME:reblue>")
# SDL controller mappings, reached through the hid.sdl.mappings_file setting.
set(controller_db "${CMAKE_CURRENT_SOURCE_DIR}/thirdparty/gamecontrollerdb/gamecontrollerdb.txt")
if(APPLE)
    # codesign takes every file in Contents/MacOS for code, so the data file
    # sits in Resources and Contents/MacOS links to it.
    target_sources(reblue PRIVATE "${controller_db}")
    set_source_files_properties("${controller_db}" PROPERTIES
        MACOSX_PACKAGE_LOCATION Resources)
    add_custom_command(TARGET reblue POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E create_symlink ../Resources/gamecontrollerdb.txt
                "$<TARGET_FILE_DIR:reblue>/gamecontrollerdb.txt"
        VERBATIM)
    list(APPEND reblue_program_files gamecontrollerdb.txt)
else()
    reblue_stage_files(TARGETS ${REBLUE_TARGETS} LIST reblue_program_files
        FILES "${controller_db}")
endif()
rexglue_get_runtime_files(reblue reblue_sdk_files)
# Only a profiled build stages Tracy, so its entry is emitted whole or left out.
set(reblue_tracy_files "")
foreach(f IN LISTS reblue_sdk_files)
    if(f MATCHES "TracyClient")
        list(APPEND reblue_tracy_files "$<PATH:GET_FILENAME,${f}>")
    else()
        list(APPEND reblue_program_files "$<PATH:GET_FILENAME,${f}>")
    endif()
endforeach()
if(REBLUE_VULKAN_EXE)
    list(APPEND reblue_program_files "$<TARGET_FILE_NAME:reblue_vk>")
endif()
if(REBLUE_D3D12_TARGETS)
    reblue_dxc_runtime_files(dxc_files)
    reblue_stage_files(TARGETS ${REBLUE_D3D12_TARGETS} LIST reblue_program_files
        FILES ${dxc_files})
    # The Agility loader (D3D12SDKPath = ".\\D3D12\\") picks D3D12Core.dll up
    # from there before the system d3d12.dll.
    reblue_stage_files(TARGETS ${REBLUE_D3D12_TARGETS} LIST reblue_program_files
        DESTINATION D3D12
        FILES "${VCPKG_INSTALLED_DIR}/${VCPKG_TARGET_TRIPLET}/bin/D3D12Core.dll")
endif()

set(reblue_program_files_cxx "")
foreach(f IN LISTS reblue_program_files)
    string(APPEND reblue_program_files_cxx "    \"${f}\",\n")
endforeach()
foreach(f IN LISTS reblue_tracy_files)
    string(APPEND reblue_program_files_cxx
           "    $<${REBLUE_PROFILING_ON}:\"${f}\",>\n")
endforeach()

# The updater moves these aside so a stale copy cannot sit next to rexbase.
set(reblue_retired_files rexruntime.dll)
if(WIN32)
    # hid.drivers selects SDL3 pads, so the XInput provider never loads.
    list(APPEND reblue_retired_files "$<TARGET_FILE_NAME:rex::hid-xinput>")
endif()
if(WIN32 AND NOT REBLUE_VULKAN_EXE)
    list(APPEND reblue_retired_files reblue_vk.exe)
endif()
list(LENGTH reblue_retired_files reblue_retired_count)
set(reblue_retired_files_cxx "")
foreach(f IN LISTS reblue_retired_files)
    string(APPEND reblue_retired_files_cxx "    \"${f}\",\n")
endforeach()

file(GENERATE OUTPUT "${REBLUE_GEN_DIR}/core/program_files.h" CONTENT
"// Generated by CMakeLists.txt - do not edit.
#pragma once

#include <array>

inline constexpr const char *kProgramFiles[] = {
${reblue_program_files_cxx}
};

inline constexpr std::array<const char *, ${reblue_retired_count}> kRetiredFiles = {
${reblue_retired_files_cxx}
};
")

# The package also carries files the program never reads. They stay out of
# kProgramFiles, where a missing one would fail a self-install.
set(reblue_package_files ${reblue_program_files})
if(WIN32)
    # RecompLauncher reads this beside the exe, so its "Add a build" works on
    # the build folder itself.
    reblue_stage_files(TARGETS ${REBLUE_TARGETS} LIST reblue_package_files
        FILES "${CMAKE_CURRENT_SOURCE_DIR}/recomplauncher.json")
endif()
list(JOIN reblue_package_files "\n" reblue_program_files_txt)
list(JOIN reblue_tracy_files "\n" reblue_tracy_txt)
file(GENERATE OUTPUT "${CMAKE_BINARY_DIR}/packaging/program_files.txt"
     CONTENT "${reblue_program_files_txt}\n$<${REBLUE_PROFILING_ON}:${reblue_tracy_txt}\n>")
