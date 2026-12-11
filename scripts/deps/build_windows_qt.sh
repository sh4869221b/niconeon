#!/usr/bin/env bash
# Rebuild the official UCRT64 recipe, retaining platform patches and features.
set -Eeuo pipefail
trap 'status=$?; printf "Windows Qt build failed (exit %s) at line %s: %s\n" "$status" "$LINENO" "$BASH_COMMAND" >&2; exit "$status"' ERR
qtbase_package=mingw-w64-ucrt-x86_64-qt6-base
qt_version=6.12.1
qtbase_version=$qt_version-2
# Explicit binary markers keep sha256sum --check in binary mode on MSYS.
[[ ${MSYSTEM:-} == UCRT64 && ${MINGW_PREFIX:-} == /ucrt64 ]] || { echo 'UCRT64 shell required' >&2; exit 1; }
require_package_version() {
  local package=$1 expected=$2 installed
  if ! installed=$(pacman -Q "$package") || [[ $installed != "$package $expected" ]]; then
    printf 'Review Qt recipe/security pins before replacing %s (expected %s; found: %s)\n' \
      "$package" "$expected" "${installed:-not installed}" >&2
    exit 1
  fi
}
require_package_version "$qtbase_package" "$qtbase_version"
# MSYS2 package revisions are independent across Qt modules.
require_package_version mingw-w64-ucrt-x86_64-qt6-declarative "$qt_version-1"
require_package_version mingw-w64-ucrt-x86_64-qt6-tools "$qt_version-1"
here=$(cd "$(dirname "$0")" && pwd)
work=${NICONEON_WINDOWS_QT_WORK_DIR:-"$here/../../build/windows-qt"}
mkdir -p "$work"
work=$(cd "$work" && pwd)
source_dir="$work/source"
recipe="$work/recipe"
commit=60a2509982147c5313e53e9f5899fd8ace2fd0a1
inventory=$(pacman -Q | LC_ALL=C sort | sha256sum | cut -d' ' -f1)
identity=$(cat "$0" "$here/windows-qt-recipe.sha256" "$here/windows-qt-sources.sha256" | sha256sum | cut -d' ' -f1)
fetch() { curl --fail --location --retry 3 --output "$2" "$1"; }
if [[ -f "$work/complete" ]]; then
  [[ $(cat "$work/complete") == "$identity $inventory" ]] || { echo 'Qt cache inventory/script mismatch: use a new cache directory' >&2; exit 1; }
  (cd "$work" && sha256sum --check packages.sha256)
else
  # Never reuse an interrupted extraction or a partially packaged attempt.
  # Only fully verified outputs are promoted into the stable cache paths below.
  attempt=$(mktemp -d "$work/attempt.XXXXXX")
  recipe="$attempt/recipe"
  source_dir="$attempt/source"
  package_dir="$attempt/packages"
  mkdir -p "$recipe" "$source_dir/recipe" "$package_dir"
  # Git autocrlf may affect checksum manifests on Windows. Normalize only
  # trailing CR, then use the same normalized bytes for downloads and checks.
  sed 's/\r$//' "$here/windows-qt-recipe.sha256" > "$source_dir/windows-qt-recipe.sha256"
  sed 's/\r$//' "$here/windows-qt-sources.sha256" > "$source_dir/qt-sources.sha256"
  while read -r digest name; do
    [[ -n $name ]] || continue
    fetch "https://raw.githubusercontent.com/msys2/MINGW-packages/$commit/mingw-w64-qt6-base/$name" "$recipe/$name"
  done < "$source_dir/windows-qt-recipe.sha256"
  (cd "$recipe" && sha256sum --check "$source_dir/windows-qt-recipe.sha256")
  cp "$recipe/PKGBUILD" "$source_dir/PKGBUILD.upstream"
  while read -r digest name; do
    [[ "$name" == "qtbase-everywhere-src-$qt_version.tar.xz" ]] || {
      echo "Unexpected Windows Qt source: $name" >&2
      exit 1
    }
    fetch "https://download.qt.io/official_releases/qt/${qt_version%.*}/$qt_version/submodules/$name" "$recipe/$name"
  done < "$source_dir/qt-sources.sha256"
  (cd "$recipe" && sha256sum --check "$source_dir/qt-sources.sha256")
  # Qt 6.12.1 already includes the security fixes we applied to 6.12.0.
  # Keep this verified upstream MSYS2 recipe and all its platform patches unchanged.
  cp "$recipe/PKGBUILD" "$source_dir/PKGBUILD"
  cp "$recipe/"*.patch "$source_dir/recipe/"
  cp "$source_dir/PKGBUILD.upstream" "$source_dir/recipe/PKGBUILD"
  cp "$recipe/qtbase-everywhere-src-$qt_version.tar.xz" "$source_dir/"
  cp "$0" "$source_dir/build_windows_qt.sh"
  pacman -Q | LC_ALL=C sort > "$source_dir/package-inventory.txt"
  (cd "$recipe" && MINGW_ARCH=ucrt64 PKGDEST="$package_dir" makepkg-mingw --noconfirm --force) 2>&1 | tee "$source_dir/build.log"
  cp -R "$recipe/src/qtbase-everywhere-src-$qt_version/LICENSES" "$source_dir/"
  cp "$recipe/src/build-UCRT64/CMakeCache.txt" "$source_dir/CMakeCache.txt"
  for directory in source packages; do
    if [[ -e "$work/$directory" ]]; then
      mv "$work/$directory" "$attempt/previous-$directory"
    fi
    mv "$attempt/$directory" "$work/$directory"
  done
  source_dir="$work/source"
  (cd "$work" && sha256sum --binary packages/*.pkg.tar.* > packages.sha256)
fi
# Always reinstall the verified package, including on a cache hit. No --needed.
mapfile -t packages < <(find "$work/packages" -maxdepth 1 -name "$qtbase_package-$qtbase_version-*.pkg.tar.*" ! -name '*.sig' | sort)
[[ ${#packages[@]} == 1 ]] || { echo 'expected exactly one QtBase binary package' >&2; exit 1; }
pacman --noconfirm -U "${packages[0]}"
installed=$(pacman -Q "$qtbase_package")
[[ $installed == "$qtbase_package $qtbase_version" ]] || {
  echo "Unexpected installed QtBase package after reinstall: $installed" >&2; exit 1;
}
if [[ -f "$work/complete" ]]; then
  (cd /ucrt64 && sha256sum --check "$source_dir/runtime.sha256")
else
  # Includes Base plugins as well as Qt6Core/Network and other Base DLLs.
  pacman -Qlq "$qtbase_package" | grep -E '^/ucrt64/.*\.dll$' | LC_ALL=C sort | while read -r dll; do
    (cd /ucrt64 && sha256sum --binary "${dll#/ucrt64/}")
  done > "$source_dir/runtime.sha256"
  for required_dll in Qt6Core.dll Qt6Network.dll; do
    grep -Eq "^[0-9a-f]{64} [ *]bin/${required_dll//./[.]}$" "$source_dir/runtime.sha256" || {
      echo "Missing required runtime manifest entry: bin/$required_dll" >&2
      cat "$source_dir/runtime.sha256" >&2
      exit 1
    }
  done
  cp "$work/packages.sha256" "$source_dir/"
  cat > "$source_dir/README.txt" <<README
QtBase $qtbase_version UCRT64 rebuilt from MSYS2 recipe $commit.
Official recipe: https://github.com/msys2/MINGW-packages/tree/$commit/mingw-w64-qt6-base
All upstream MSYS2 patches/features retained. Qt 6.12.1 incorporates the
fixes for CVE-2026-105924 and CVE-2026-116337; the 6.12.0 backports are not reapplied.
Same-version QtDeclarative and QtTools packages are retained; Windows
integration tests must pass.
Source, original recipe, platform patches, licenses, build log, toolchain
inventory and installed Base DLL hashes are retained here. Package archives
are in the build cache alongside this source directory. This is a local
rebuild, not an official MSYS2 published binary.
README
  (cd "$source_dir" && find . -type f ! -name evidence.sha256 -print0 | LC_ALL=C sort -z | xargs -0 sha256sum --binary > evidence.sha256)
  printf '%s %s\n' "$identity" "$inventory" > "$work/complete"
fi
(cd "$source_dir" && sha256sum --check evidence.sha256)
mkdir -p /ucrt64/share/niconeon/windows-qt-source
cp -R "$source_dir/." /ucrt64/share/niconeon/windows-qt-source/
