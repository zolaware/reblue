# NRI holds both backends in one static library, and each exe picks one when it
# creates the device.
set(NRI_STATIC_LIBRARY ON CACHE BOOL "" FORCE)
set(NRI_ENABLE_D3D11_SUPPORT OFF CACHE BOOL "" FORCE)
set(NRI_ENABLE_METAL_SUPPORT OFF CACHE BOOL "" FORCE)
set(NRI_ENABLE_WGPU_SUPPORT OFF CACHE BOOL "" FORCE)
set(NRI_ENABLE_IMGUI_EXTENSION OFF CACHE BOOL "" FORCE)
set(NRI_ENABLE_NVTX_SUPPORT OFF CACHE BOOL "" FORCE)
set(NRI_ENABLE_NVAPI OFF CACHE BOOL "" FORCE)
set(NRI_ENABLE_AMDAGS OFF CACHE BOOL "" FORCE)
if(APPLE)
    # NRI requires a Vulkan package here but opens the loader at runtime. Linking
    # it would make the app fail to launch, since dyld cannot find MoltenVK
    # before the app sets its search path.
    set(Vulkan_INCLUDE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/NRI/Include" CACHE PATH "" FORCE)
    set(Vulkan_LIBRARY "-framework Metal" CACHE STRING "" FORCE)
endif()
add_subdirectory(NRI EXCLUDE_FROM_ALL)
# Milliseconds. NRI returns success when an acquire times out, and the frame then
# waits on a semaphore nothing signals.
target_compile_definitions(NRI_VK PRIVATE NRI_TIMEOUT_PRESENT=0xFFFFFFFFu)
if(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND
   NOT (NRI_ENABLE_XLIB_SUPPORT AND NRI_ENABLE_WAYLAND_SUPPORT))
    message(FATAL_ERROR
        "The X11 and Wayland client headers are needed for the window surface.")
endif()
if(REBLUE_D3D12)
    # The Agility SDK NRI builds against. The exe stages its D3D12Core.dll and
    # exports its version, so both come from one place.
    include(FetchContent)
    FetchContent_GetProperties(agilitysdk)
    set(agilitysdk_SOURCE_DIR "${agilitysdk_SOURCE_DIR}" PARENT_SCOPE)
    set(REBLUE_AGILITY_SDK_VERSION "${NRI_AGILITY_SDK_VERSION_MAJOR}" PARENT_SCOPE)
endif()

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

add_library(reblue_thirdparty OBJECT
    miniz/miniz.cpp
    stb/stb_image.cpp
    zstd/zstddeclib.c)

if(REBLUE_VULKAN_TARGETS)
    target_sources(reblue_thirdparty PRIVATE
        XenosRecomp/thirdparty/smol-v/source/smolv.cpp)
endif()

# Built as C++ so a Lua error unwinds as an exception through host code.
file(GLOB reblue_lua_sources CONFIGURE_DEPENDS lua/*.c)
# The standalone interpreter, the single-file build and the upstream test
# harness are not part of the library.
list(FILTER reblue_lua_sources EXCLUDE REGEX "/(lua|onelua|ltests)\\.c$")
set_source_files_properties(${reblue_lua_sources} PROPERTIES LANGUAGE CXX)
target_sources(reblue_thirdparty PRIVATE ${reblue_lua_sources})
target_compile_definitions(reblue_thirdparty PUBLIC
    SOL_USING_CXX_LUA=1
    SOL_ALL_SAFETIES_ON=1)

target_include_directories(reblue_thirdparty SYSTEM PUBLIC
    lua
    sol2/include
    miniz
    picosha2
    stb
    tomlplusplus/include
    zstd
    XenosRecomp/thirdparty/smol-v/source)
target_compile_options(reblue_thirdparty PRIVATE -w)
target_link_libraries(reblue_thirdparty PRIVATE rex::sdk)
