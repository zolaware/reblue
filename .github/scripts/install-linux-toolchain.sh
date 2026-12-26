#!/usr/bin/env bash
# Brings an ubuntu:24.04 container up to what reblue needs. 24.04 is the build
# base because the SDK's own binaries require GLIBC_2.38, which 22.04 cannot
# provide. Its stock clang is 18, so C++23 comes from apt.llvm.org.
set -eux

apt-get update
apt-get install -y --no-install-recommends \
  ca-certificates curl wget gnupg jq unzip git git-lfs file \
  software-properties-common lsb-release \
  binutils ccache ninja-build python3 \
  g++-13 libvulkan-dev pkg-config desktop-file-utils \
  libcurl4-openssl-dev

# The SDK's own tools, rexglue among them, will not load without these.
apt-get install -y --no-install-recommends \
  libgtk-3-dev libx11-xcb-dev libxss-dev \
  libwayland-dev libwayland-bin wayland-protocols libxkbcommon-dev libdecor-0-dev \
  libasound2-dev libpulse-dev libpipewire-0.3-dev

wget -qO /tmp/llvm.sh https://apt.llvm.org/llvm.sh
chmod +x /tmp/llvm.sh
/tmp/llvm.sh 19
ln -sf /usr/bin/clang-19 /usr/bin/clang
ln -sf /usr/bin/clang++-19 /usr/bin/clang++
ln -sf /usr/bin/lld-19 /usr/bin/ld.lld

# NRI needs CMake 3.30 and 24.04 has 3.28.
CMAKE_VERSION=3.31.12
CMAKE_ARCH=$(uname -m)
case "${CMAKE_ARCH}" in
  x86_64) CMAKE_SHA256=0dc2e9a6860f06bf10bd8fadc03e35d9eeb4df46e33763a7e480e987758f385c ;;
  aarch64) CMAKE_SHA256=83f8fd91d2038a56556e1400390fcfe42f79602940c494f6c6f1cdae7f9e7f40 ;;
  *) echo "no CMake package for ${CMAKE_ARCH}" >&2; exit 1 ;;
esac
wget -qO /tmp/cmake.tar.gz \
  "https://github.com/Kitware/CMake/releases/download/v${CMAKE_VERSION}/cmake-${CMAKE_VERSION}-linux-${CMAKE_ARCH}.tar.gz"
echo "${CMAKE_SHA256}  /tmp/cmake.tar.gz" | sha256sum -c -
tar -xzf /tmp/cmake.tar.gz -C /usr/local --strip-components=1

cmake --version
clang++ --version
