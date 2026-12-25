include("${CMAKE_CURRENT_LIST_DIR}/build_info.cmake")
include("${CMAKE_CURRENT_LIST_DIR}/embed.cmake")
include("${CMAKE_CURRENT_LIST_DIR}/shader_cache.cmake")
include("${CMAKE_CURRENT_LIST_DIR}/shaders.cmake")

# A build stamp in target_compile_definitions puts the commit on every TU's
# command line, so every commit would rebuild the whole target.
reblue_write_build_info("${REBLUE_GEN_DIR}/core/build_info.h")

reblue_shader_cache(
    RECOMP_TARGET XenosRecomp
    INPUT_DIR     "${CMAKE_CURRENT_SOURCE_DIR}/assets"
    INCLUDE_FILE  "${REBLUE_SHADER_COMMON_H}"
    OUTPUT_CPP    "${REBLUE_GEN_DIR}/shader_cache.cpp")
set(REBLUE_GENERATED_SOURCES "${REBLUE_GEN_DIR}/shader_cache.cpp")

foreach(shader IN ITEMS copy_vs imgui_vs)
    reblue_host_shader(src/gpu/shaders/hlsl ${shader} vs_6_0)
endforeach()
foreach(shader IN ITEMS
        copy_color_ps copy_depth_ps gamma_correction_ps pfx_occlusion_count_ps
        imgui_ps
        ao_occlusion_ps gtao_occlusion_ps ao_blur_ps ao_composite_ps
        resolve_msaa_color_ps resolve_msaa_depth_ps)
    reblue_host_shader(src/gpu/shaders/hlsl ${shader} ps_6_0)
endforeach()
reblue_host_shader(src/engine/graphics/hlsl bd_2d_blit_ps ps_6_0)
reblue_host_shader(src/engine/graphics/hlsl bd_2d_blit_vs vs_6_0
                   -D REBLUE_RECOMP)
foreach(shader IN ITEMS bd_pe_ps_brightpass_clamp bd_pe_ps_ms_bright_clamp)
    reblue_host_shader(src/engine/graphics/hlsl ${shader} ps_6_0
                       -D REBLUE_RECOMP)
endforeach()

if(REBLUE_BUILD_INSTALLER)
    set(embed_skip "")
else()
    set(embed_skip installer)
endif()
reblue_embed_directory(
    ROOT        "${CMAKE_CURRENT_SOURCE_DIR}/res/embed"
    HEADER      "${REBLUE_GEN_DIR}/embedded.h"
    SOURCES_VAR REBLUE_EMBEDDED_SOURCES
    SKIP_DIRS   ${embed_skip})
list(APPEND REBLUE_GENERATED_SOURCES ${REBLUE_EMBEDDED_SOURCES})

# Neither the shader cache nor the embedded blobs read REBLUE_D3D12, so both
# exes link one set of objects instead of compiling a multi-megabyte shader
# cache per backend. OBJECT and never STATIC: an archive drops the REX_HOOK
# registration symbols.
add_library(reblue_generated OBJECT ${REBLUE_GENERATED_SOURCES})
reblue_apply_includes_and_profiling(reblue_generated)
target_link_libraries(reblue_generated PRIVATE
    rex::sdk
    $<${REBLUE_PROFILING_ON}:rex::TracyClient>)
rexglue_apply_target_settings(reblue_generated)
add_dependencies(reblue_generated reblue_shader_cache_gen)
