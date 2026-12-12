#!/usr/bin/env bash
# Signs the reblue.app the build produced and zips it with ditto. Wraps the
# same bundle in a drag-to-Applications disk image.
#
# In: PRESET, OUT_FILE, MAX_MACOS, SIGN_IDENTITY ('-' for ad-hoc)
set -euo pipefail

BUILD_DIR="out/build/${PRESET}"
BUILT_APP="${BUILD_DIR}/reblue.app"
DMG_FILE="${DMG_FILE:-${OUT_FILE%.zip}.dmg}"
VERSION=$(sed -nE 's/^project\(reblue VERSION ([0-9]+\.[0-9]+\.[0-9]+).*/\1/p' CMakeLists.txt | head -n1)

if [ ! -x "${BUILT_APP}/Contents/MacOS/reblue" ]; then
  echo "::error::missing executable ${BUILT_APP}/Contents/MacOS/reblue"
  exit 1
fi
if [ ! -f "${BUILT_APP}/Contents/MacOS/vulkan/lib/libMoltenVK.dylib" ]; then
  echo "::error::missing MoltenVK runtime in ${BUILT_APP}/Contents/MacOS/vulkan/lib"
  exit 1
fi

# True when dotted version $1 is greater than $2. Kept independent of GNU sort
# so this works with the stock tools on older macOS releases.
version_gt() {
  awk -v a="$1" -v b="$2" 'BEGIN {
    split(a, av, "."); split(b, bv, ".");
    for (i = 1; i <= 4; ++i) {
      ai = av[i] + 0; bi = bv[i] + 0;
      if (ai > bi) exit 0;
      if (ai < bi) exit 1;
    }
    exit 1;
  }'
}

STAGING="$(mktemp -d "${TMPDIR:-/tmp}/reblue-macos-package.XXXXXX")"
trap 'rm -rf "${STAGING}"' EXIT

APP_BUNDLE="${STAGING}/reblue.app"
CONTENTS="${APP_BUNDLE}/Contents"
MACOS_DIR="${CONTENTS}/MacOS"
VK_LIB_DIR="${MACOS_DIR}/vulkan/lib"
ditto "${BUILT_APP}" "${APP_BUNDLE}"
chmod -R u+w "${APP_BUNDLE}"
ARCHS="$(lipo -archs "${MACOS_DIR}/reblue")"

# Symlinks are deliberately excluded: codesign signs the MoltenVK target and
# the bundle seal records the alias.
macho_files=()
while IFS= read -r -d '' candidate; do
  if file "${candidate}" | grep -q 'Mach-O'; then
    macho_files+=("${candidate}")
  fi
done < <(find "${MACOS_DIR}" -type f -print0)

if [ ${#macho_files[@]} -eq 0 ]; then
  echo "::error::application contains no Mach-O files"
  exit 1
fi

minimum_macos() {
  otool -l "$1" | awk '
    $1 == "cmd" && $2 == "LC_BUILD_VERSION" { build = 1; legacy = 0; next }
    $1 == "cmd" && $2 == "LC_VERSION_MIN_MACOSX" { legacy = 1; build = 0; next }
    build && $1 == "minos" { print $2; exit }
    legacy && $1 == "version" { print $2; exit }
  '
}

package_min_macos=0.0
macos_violations=()
for binary in "${macho_files[@]}"; do
  minos="$(minimum_macos "${binary}")"
  if [ -z "${minos}" ]; then
    echo "::error::could not read the macOS deployment target from ${binary}"
    exit 1
  fi
  if version_gt "${minos}" "${package_min_macos}"; then
    package_min_macos="${minos}"
  fi
  if version_gt "${minos}" "${MAX_MACOS}"; then
    macos_violations+=("${binary#${APP_BUNDLE}/}: requires macOS ${minos}")
  fi
  for arch in ${ARCHS}; do
    if ! lipo "${binary}" -verify_arch "${arch}" >/dev/null 2>&1; then
      echo "::error::${binary#${APP_BUNDLE}/} does not contain architecture ${arch}"
      exit 1
    fi
  done
done

if [ ${#macos_violations[@]} -gt 0 ]; then
  printf '::error::%s\n' "${macos_violations[@]}"
  echo "refusing to package above the macOS ${MAX_MACOS} ceiling. Rebuild reblue" >&2
  echo "and the SDK with CMAKE_OSX_DEPLOYMENT_TARGET=${MAX_MACOS} or lower." >&2
  exit 1
fi

# Ensure no Homebrew, SDK or other build-host dependency escaped into the app.
macho_loads() {
  otool -l "$1" | awk '
    $1 == "cmd" && ($2 == "LC_LOAD_DYLIB" ||
                    $2 == "LC_LOAD_WEAK_DYLIB" ||
                    $2 == "LC_REEXPORT_DYLIB" ||
                    $2 == "LC_LOAD_UPWARD_DYLIB") { want_name = 1; next }
    want_name && $1 == "name" { print $2; want_name = 0 }
  '
}

dependency_errors=()
for binary in "${macho_files[@]}"; do
  while IFS= read -r dep; do
    case "${dep}" in
      /System/Library/*|/usr/lib/*) ;;
      @rpath/*)
        name="${dep##*/}"
        [ -e "${MACOS_DIR}/${name}" ] || [ -e "${VK_LIB_DIR}/${name}" ] ||
          dependency_errors+=("${binary#${APP_BUNDLE}/}: unresolved ${dep}")
        ;;
      @executable_path/*)
        relative="${dep#@executable_path/}"
        [ -e "${MACOS_DIR}/${relative}" ] ||
          dependency_errors+=("${binary#${APP_BUNDLE}/}: unresolved ${dep}")
        ;;
      @loader_path/*)
        relative="${dep#@loader_path/}"
        [ -e "$(dirname "${binary}")/${relative}" ] ||
          dependency_errors+=("${binary#${APP_BUNDLE}/}: unresolved ${dep}")
        ;;
      *) dependency_errors+=("${binary#${APP_BUNDLE}/}: host dependency ${dep}") ;;
    esac
  done < <(macho_loads "${binary}")
done

if [ ${#dependency_errors[@]} -gt 0 ]; then
  printf '::error::%s\n' "${dependency_errors[@]}"
  echo "application is not self-contained" >&2
  exit 1
fi

plutil -lint "${CONTENTS}/Info.plist" >/dev/null

# Strip build-host metadata, then sign nested code from the inside out. --deep
# is retained for strict verification only, never for mutation.
xattr -cr "${APP_BUNDLE}"
sign_args=(--force --sign "${SIGN_IDENTITY}")
if [ "${SIGN_IDENTITY}" != - ]; then
  sign_args+=(--options runtime --timestamp)
fi
for binary in "${macho_files[@]}"; do
  if [ "${binary}" != "${MACOS_DIR}/reblue" ]; then
    codesign "${sign_args[@]}" "${binary}"
  fi
done
codesign "${sign_args[@]}" --entitlements res/macos/reblue.entitlements "${MACOS_DIR}/reblue"
codesign "${sign_args[@]}" --entitlements res/macos/reblue.entitlements "${APP_BUNDLE}"
codesign --verify --deep --strict --verbose=2 "${APP_BUNDLE}"

# RecompLauncher reads its manifest beside the app at the top of the zip.
ZIP_STAGING="${STAGING}/zip"
mkdir -p dist "${ZIP_STAGING}"
mv "${APP_BUNDLE}" "${ZIP_STAGING}/reblue.app"
cp recomplauncher.json "${ZIP_STAGING}/recomplauncher.json"
ditto -c -k --sequesterRsrc "${ZIP_STAGING}" "dist/${OUT_FILE}"

DMG_STAGING="${STAGING}/dmg"
mkdir -p "${DMG_STAGING}"
mv "${ZIP_STAGING}/reblue.app" "${DMG_STAGING}/reblue.app"
ln -s /Applications "${DMG_STAGING}/Applications"
hdiutil create -quiet -ov -volname "reblue ${VERSION}" -srcfolder "${DMG_STAGING}" \
  -fs HFS+ -format UDZO -imagekey zlib-level=9 "dist/${DMG_FILE}"

if [ "${SIGN_IDENTITY}" != - ]; then
  codesign --force --sign "${SIGN_IDENTITY}" --timestamp "dist/${DMG_FILE}"
fi

echo "Packaged dist/${OUT_FILE} ($(du -sh "dist/${OUT_FILE}" | awk '{print $1}'); minimum macOS ${package_min_macos})"
echo "Packaged dist/${DMG_FILE} ($(du -sh "dist/${DMG_FILE}" | awk '{print $1}'))"
