#!/bin/sh
# Builds the AppImage runtime from AppImage/type2-runtime and
# automatic-extract.patch. The patched runtime runs the AppImage from an
# extracted copy when FUSE cannot mount it. The stock runtime exits instead,
# as it does inside the Steam Runtime of the 64-bit Steam client.
#
# Runs as root in Alpine Linux 3.21, the base the upstream build uses, from
# the repository root. Writes to out/appimage-runtime:
#   runtime-<arch>  the runtime that package-appimage.sh embeds
#   legal/          the license files and relink material each AppImage holds
set -eu

RUNTIME_COMMIT=8f39b89e2ac31e1640b3d3f7e9a5108e6ce805fa
RUNTIME_SHA256=c449eb42c2190820872631f5e22f8e15b1e985a36dc4a9e2de3585bb7536c785
# The releases and hashes install-dependencies.sh pins at that commit.
FUSE_TARBALL=fuse-3.15.0.tar.xz
FUSE_URL=https://github.com/libfuse/libfuse/releases/download/fuse-3.15.0/${FUSE_TARBALL}
FUSE_SHA256=70589cfd5e1cff7ccd6ac91c86c01be340b227285c5e200baa284e401eea2ca0
SQUASHFUSE_URL=https://github.com/vasi/squashfuse/archive/0.5.2.tar.gz
SQUASHFUSE_SHA256=db0238c5981dabbd80ee09ae15387f390091668ca060a7bc38047912491443d3

VERSION="${RUNTIME_COMMIT}+automatic-extract"
REPO="$(pwd)"
INPUTS="${REPO}/.github/appimage-runtime"
OUT="${REPO}/out/appimage-runtime"
LEGAL="${OUT}/legal"
RELINK="${LEGAL}/relink"
WORK="$(mktemp -d)"
trap 'rm -rf "${WORK}"' EXIT

# The package list of the upstream build container.
apk add --no-cache \
  bash alpine-sdk util-linux file autoconf automake libtool xz \
  eudev-dev gettext-dev linux-headers meson \
  zstd-dev zstd-static zlib-dev zlib-static clang musl-dev mimalloc-dev

fetch() {
  wget -q -O "$3" "$1"
  echo "$2  $3" | sha256sum -c -
}

cd "${WORK}"
fetch "https://codeload.github.com/AppImage/type2-runtime/tar.gz/${RUNTIME_COMMIT}" \
  "${RUNTIME_SHA256}" type2-runtime.tar.gz
fetch "${FUSE_URL}" "${FUSE_SHA256}" "${FUSE_TARBALL}"
fetch "${SQUASHFUSE_URL}" "${SQUASHFUSE_SHA256}" squashfuse.tar.gz

mkdir type2-runtime
tar -xzf type2-runtime.tar.gz -C type2-runtime --strip-components=1
cd type2-runtime
patch -p1 < "${INPUTS}/automatic-extract.patch"
printf '%s\n' "${VERSION}" > src/runtime/version

# Builds and installs the static libfuse and squashfuse.
bash scripts/common/install-dependencies.sh

mkdir -p "${RELINK}"
cp -r "${WORK}/type2-runtime" "${RELINK}/type2-runtime"
cp "${INPUTS}/automatic-extract.patch" "${INPUTS}/link.sh" "${RELINK}/"
cp "${WORK}/${FUSE_TARBALL}" "${RELINK}/"
cp src/runtime/data_sections.ld "${RELINK}/"
cp -L /usr/lib/libfuse3.a \
  /usr/local/lib/libsquashfuse.a /usr/local/lib/libsquashfuse_ll.a \
  /usr/lib/libzstd.a /usr/lib/libz.a /usr/lib/libmimalloc.a \
  "${RELINK}/"
apk info -v | sort > "${RELINK}/alpine-packages.txt"

# The compile flags of the type2-runtime Makefile. Compiling and linking as
# separate steps makes the runtime.o each AppImage carries the one its runtime
# is linked from.
clang -std=gnu99 -Os -D_FILE_OFFSET_BITS=64 "-DGIT_COMMIT=\"${VERSION}\"" \
  -ffunction-sections -fdata-sections -fPIE -Wall -Werror \
  -I/usr/local/include/squashfuse -I/usr/include/fuse3 \
  -c src/runtime/runtime.c -o "${RELINK}/runtime.o"
(cd "${RELINK}" && sh link.sh)
mv "${RELINK}/runtime" "${OUT}/runtime-$(uname -m)"

cp LICENSE "${LEGAL}/LICENSE-type2-runtime.txt"
tar -xOf "${WORK}/${FUSE_TARBALL}" fuse-3.15.0/LGPL2.txt > "${LEGAL}/LICENSE-libfuse.txt"
tar -xOzf "${WORK}/squashfuse.tar.gz" squashfuse-0.5.2/LICENSE > "${LEGAL}/LICENSE-squashfuse.txt"
cp "${INPUTS}"/LICENSE-*.txt "${INPUTS}/RELINK.txt" "${LEGAL}/"

ls -l "${OUT}" "${LEGAL}" "${RELINK}"
