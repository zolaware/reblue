if(REBLUE_D3D12)
    set(PLUME_D3D12_AGILITY_SDK_ENABLED ON CACHE BOOL "" FORCE)
endif()
# Linux picks X11 or Wayland at runtime, so plume builds its surface through the
# SDL3 window the SDK already owns. rexglue.cmake has imported SDL3 by now, so
# plume finds that target rather than a second copy on the system.
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    set(PLUME_SDL_VULKAN_ENABLED ON CACHE BOOL "" FORCE)
endif()
add_subdirectory(plume EXCLUDE_FROM_ALL)

add_subdirectory(XenosRecomp EXCLUDE_FROM_ALL)
target_compile_definitions(XenosRecomp PRIVATE REBLUE_RECOMP)
target_precompile_headers(XenosRecomp PRIVATE <fmt/format.h>)

if(NOT TARGET xxHash::xxhash)
    set(XXHASH_BUILD_XXHSUM OFF CACHE BOOL "" FORCE)
    set(build_shared_prev ${BUILD_SHARED_LIBS})
    set(BUILD_SHARED_LIBS OFF CACHE BOOL "" FORCE)
    add_subdirectory(XenosRecomp/thirdparty/xxHash/cmake_unofficial EXCLUDE_FROM_ALL)
    set(BUILD_SHARED_LIBS ${build_shared_prev} CACHE BOOL "" FORCE)
endif()

# OBJECT and never STATIC, like every reblue library. An exe links each group
# directly to take its objects, and reblue_common links it for the headers.

# Built as C++ so a Lua error unwinds as an exception through host code.
file(GLOB reblue_lua_sources CONFIGURE_DEPENDS lua/*.c)
# The standalone interpreter, the single-file build and the upstream test
# harness are not part of the library.
list(FILTER reblue_lua_sources EXCLUDE REGEX "/(lua|onelua|ltests)\\.c$")
set_source_files_properties(${reblue_lua_sources} PROPERTIES LANGUAGE CXX)
add_library(reblue_lua OBJECT ${reblue_lua_sources})
target_compile_definitions(reblue_lua PUBLIC
    SOL_USING_CXX_LUA=1
    SOL_ALL_SAFETIES_ON=1)
target_include_directories(reblue_lua SYSTEM PUBLIC lua sol2/include)
target_compile_options(reblue_lua PRIVATE -w)
target_link_libraries(reblue_lua PRIVATE rex::sdk)

# reblue_prelink links these objects too, so the group takes nothing from the
# SDK.
add_library(reblue_archive OBJECT
    miniz/miniz.cpp
    zstd/zstddeclib.c)
target_include_directories(reblue_archive SYSTEM PUBLIC miniz zstd)
target_compile_options(reblue_archive PRIVATE -w)

add_library(reblue_image OBJECT stb/stb_image.cpp)
target_include_directories(reblue_image SYSTEM PUBLIC stb)
target_compile_options(reblue_image PRIVATE -w)
target_link_libraries(reblue_image PRIVATE rex::sdk)

# The Vulkan exe decodes the SPIR-V in the shader cache.
if(REBLUE_VULKAN_TARGETS)
    add_library(reblue_smolv OBJECT
        XenosRecomp/thirdparty/smol-v/source/smolv.cpp)
    target_include_directories(reblue_smolv SYSTEM PUBLIC
        XenosRecomp/thirdparty/smol-v/source)
    target_compile_options(reblue_smolv PRIVATE -w)
    target_link_libraries(reblue_smolv PRIVATE rex::sdk)
endif()

add_library(reblue_picosha2 INTERFACE)
target_include_directories(reblue_picosha2 SYSTEM INTERFACE picosha2)
add_library(reblue_toml INTERFACE)
target_include_directories(reblue_toml SYSTEM INTERFACE tomlplusplus/include)
