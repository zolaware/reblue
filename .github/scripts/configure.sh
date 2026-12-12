#!/usr/bin/env bash
# Configures a reblue preset against a downloaded SDK slice. The build runs
# codegen and configures again when codegen changes the source list.
#
# REBLUE_PCH=OFF: neither sccache nor ccache caches a precompiled-header
# compilation, so the PCH would cost every run a full rebuild. It also hides a
# TU that stopped including what it uses.
#
# In: PRESET, SDK_SLICE, COMPILER_LAUNCHER (optional, e.g. ccache),
#     REBLUE_UPDATE_BASE (optional), REBLUE_UPDATE_CHANNEL,
#     REBLUE_VERSION_SUFFIX (optional)
set -euo pipefail

sdk_dir="${PWD}/sdk/${SDK_SLICE}"
# Git Bash on Windows hands the native cmake a POSIX path otherwise.
if command -v cygpath >/dev/null; then
  sdk_dir=$(cygpath -m "${sdk_dir}")
fi

args=(--preset "${PRESET}" "-DCMAKE_PREFIX_PATH=${sdk_dir}" -DREBLUE_PCH=OFF
      "-DREBLUE_UPDATE_BASE=${REBLUE_UPDATE_BASE:-}"
      "-DREBLUE_UPDATE_CHANNEL=${REBLUE_UPDATE_CHANNEL:-stable}"
      "-DREBLUE_VERSION_SUFFIX=${REBLUE_VERSION_SUFFIX:-}"
      -DREBLUE_OFFICIAL_BUILD=1)
if [ -n "${COMPILER_LAUNCHER:-}" ]; then
  args+=("-DCMAKE_C_COMPILER_LAUNCHER=${COMPILER_LAUNCHER}"
         "-DCMAKE_CXX_COMPILER_LAUNCHER=${COMPILER_LAUNCHER}")
fi
# The SDK Linux package is built against the GCC 13 libstdc++, so reblue must match it.
case "${PRESET}" in
  linux-*)
    gcc_dir="/usr/lib/gcc/$(gcc-13 -dumpmachine)/13"
    args+=("-DCMAKE_C_FLAGS=--gcc-install-dir=${gcc_dir}"
           "-DCMAKE_CXX_FLAGS=--gcc-install-dir=${gcc_dir}")
    ;;
esac

cmake "${args[@]}"
