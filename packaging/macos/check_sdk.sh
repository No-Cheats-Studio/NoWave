#!/usr/bin/env bash
# packaging/macos/check_sdk.sh <sdk prefix> -- checks the Mach-O files of an installed macOS SDK
# (P3-14b, F14b). Called by .github/workflows/release.yml (job build-macos, step "Package macOS
# SDK") and .github/workflows/ci.yml (job macos) after cmake --install --component NoWave_SDK.
#   - lib/libMoltenVK.dylib is there: the pinned MoltenVK of cmake/NoWaveMacBundle.cmake.
#     core/src/sim/VulkanContext.cpp loads ./libMoltenVK.dylib relative to the image NoWave is
#     linked into, so libnowave_c_shared.dylib finds it next to itself without Homebrew Vulkan.
#   - Every dylib in lib/ is universal: arm64 and x86_64.
#   - Install names: @rpath/libMoltenVK.dylib and @rpath/libnowave_c_shared.dylib.
#   - otool -L: every dylib depends only on @rpath/, @loader_path/, /System/Library/ and /usr/lib/
#     (no Homebrew, /usr/local or build-machine path).
#   - otool -l: every LC_RPATH is relative (@loader_path or @executable_path), none absolute.
#   - MoltenVK carries a valid (ad-hoc) signature.
# Exit 0 = all checks pass; otherwise every problem is printed as a GitHub error line, exit 1.
set -euo pipefail

sdk="${1:?usage: check_sdk.sh <sdk prefix>}"
lib="$sdk/lib"
moltenvk="$lib/libMoltenVK.dylib"
shared="$lib/libnowave_c_shared.dylib"
problems=0

problem() {
  echo "::error::macOS SDK: $*"
  problems=$((problems + 1))
}

# The install name(s) of <file>: otool -D prints a header line per architecture ending in ':'.
check_install_name() {
  local file="$1" expected="$2" names
  names="$(otool -D "$file" | { grep -v ':$' || true; } | sort -u | xargs)"
  echo "${file#"$sdk"/}: install name $names"
  if [ "$names" != "$expected" ]; then
    problem "${file#"$sdk"/}: install name '$names', expected '$expected'"
  fi
}

for file in "$moltenvk" "$shared"; do
  if [ ! -f "$file" ]; then
    problem "missing: ${file#"$sdk"/}"
  fi
done

shopt -s nullglob
dylibs=("$lib"/*.dylib)
if [ "${#dylibs[@]}" -eq 0 ]; then
  problem "no dylib in $lib"
fi

for file in "${dylibs[@]}"; do
  name="${file#"$sdk"/}"
  if ! archs="$(lipo -archs "$file")"; then
    problem "$name: lipo cannot read it"
    continue
  fi
  archs="$(printf '%s\n' $archs | sort | xargs)"
  echo "$name: architectures $archs"
  if [ "$archs" != "arm64 x86_64" ]; then
    problem "$name: expected the architectures arm64 x86_64, found: $archs"
  fi

  # Dependencies: the lines of otool -L that start with a tab (the others name file and arch).
  while read -r dependency; do
    case "$dependency" in
      @rpath/* | @loader_path/* | /System/Library/* | /usr/lib/*) ;;
      *) problem "$name: depends on $dependency (allowed: @rpath/, @loader_path/, /System/Library/, /usr/lib/)" ;;
    esac
  done < <(otool -L "$file" | awk '/^\t/ { print $1 }')

  # LC_RPATH entries: "cmd LC_RPATH", "cmdsize <n>", "path <path> (offset <n>)".
  while read -r rpath; do
    echo "$name: LC_RPATH $rpath"
    case "$rpath" in
      @loader_path | @loader_path/* | @executable_path | @executable_path/*) ;;
      *) problem "$name: LC_RPATH $rpath is absolute (allowed: @loader_path, @executable_path)" ;;
    esac
  done < <(otool -l "$file" | awk '$1 == "cmd" && $2 == "LC_RPATH" { getline; getline; print $2 }')
done

if [ -f "$moltenvk" ]; then
  check_install_name "$moltenvk" "@rpath/libMoltenVK.dylib"
  if ! codesign --verify --verbose=2 "$moltenvk"; then
    problem "lib/libMoltenVK.dylib: the signature is not valid"
  fi
fi
if [ -f "$shared" ]; then
  check_install_name "$shared" "@rpath/libnowave_c_shared.dylib"
fi

if [ "$problems" -gt 0 ]; then
  echo "macOS SDK check: $problems problem(s)"
  exit 1
fi
echo "macOS SDK check: OK (${#dylibs[@]} dylibs universal, MoltenVK @rpath and signed, no absolute dependency or LC_RPATH)"
