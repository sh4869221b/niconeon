#!/usr/bin/env bash
# Install a pinned, signed UCRT64 QtBase package and retain its corresponding source.
set -Eeuo pipefail
[[ ${MSYSTEM:-} == UCRT64 && ${MINGW_PREFIX:-} == /ucrt64 ]] || { echo 'UCRT64 shell required' >&2; exit 1; }
here=$(cd "$(dirname "$0")" && pwd)
commit=60a2509982147c5313e53e9f5899fd8ace2fd0a1
qt_version=6.12.1
qtbase=mingw-w64-ucrt-x86_64-qt6-base
binary="$qtbase-$qt_version-2-any.pkg.tar.zst"
source_archive="qtbase-everywhere-src-$qt_version.tar.xz"
destination=/ucrt64/share/niconeon/windows-qt-source
[[ ! -e $destination && ! -L $destination ]] || { echo 'unexpected existing Qt evidence' >&2; exit 1; }
work=$(mktemp -d /tmp/niconeon-qt-prebuilt.XXXXXX)
trap 'rm -rf -- "$work"' EXIT
evidence="$work/evidence"
reference="$work/reference"
downloads=${NICONEON_WINDOWS_QT_DOWNLOADS_DIR:-"$work/downloads"}
mkdir -p "$evidence/recipe" "$reference" "$downloads"
[[ ! -L $downloads ]] || { echo 'Unexpected Qt cache path type' >&2; exit 1; }

require_versions() {
  local entry module version name
  for entry in "base $qt_version-2" "declarative $qt_version-1" "tools $qt_version-1"; do
    read -r module version <<< "$entry"
    name="mingw-w64-ucrt-x86_64-qt6-$module"
    [[ $(pacman -Q "$name") == "$name $version" ]] || { echo "Unexpected installed $name version" >&2; return 1; }
  done
}
require_versions

fetch_pinned() {
  local url=$1 target=$2 digest=$3 cached candidate
  [[ $digest =~ ^[0-9a-f]{64}$ ]] || { echo 'Invalid Qt input digest' >&2; return 1; }
  cached="$downloads/${target##*/}"
  if [[ -f $cached && ! -L $cached ]] && printf '%s *%s\n' "$digest" "$cached" | sha256sum --check --status; then
    printf 'Verified cached Qt input: %s\n' "${target##*/}"
  else
    candidate=$(mktemp "$work/input.XXXXXX")
    curl --fail --location --retry 3 --max-time 180 --output "$candidate" "$url"
    printf '%s *%s\n' "$digest" "$candidate" | sha256sum --check
    mv -fT -- "$candidate" "$cached"
  fi
  cp -- "$cached" "$target"
}

# Pin the exact binary and detached signature. Require a trusted local-package
# signature rather than relying on the system's optional local-file policy.
sed 's/\r$//' "$here/windows-qt-prebuilt.sha256" > "$evidence/published-package.sha256"
while read -r digest name; do
  name=${name#\*}
  [[ $name == "$binary" || $name == "$binary.sig" ]] || { echo 'Unexpected Qt binary pin' >&2; exit 1; }
  fetch_pinned "https://repo.msys2.org/mingw/ucrt64/$name" "$work/$name" "$digest"
done < "$evidence/published-package.sha256"
(cd "$work" && sha256sum --check "$evidence/published-package.sha256")
sed -E '/^[[:space:]#]*LocalFileSigLevel[[:space:]]*=/d; /^\[options\][[:space:]]*$/a LocalFileSigLevel = Required TrustedOnly' \
  /etc/pacman.conf > "$work/pacman.conf"
# pacman-conf prints per-package names, not the alias used in pacman.conf.
effective_siglevel=$(pacman-conf --config "$work/pacman.conf" LocalFileSigLevel | tr -d '\r' | paste -sd ' ' -)
[[ $effective_siglevel == 'PackageRequired PackageTrustedOnly' ]] || {
  printf 'Unexpected local package signature policy: %s\n' "$effective_siglevel" >&2
  exit 1
}
printf '%s\n' "$effective_siglevel" > "$evidence/signature-policy.txt"
# The local install transaction validates the adjacent pinned .sig against the
# runner's keyring. Do not use pacman-key's keyring-management wrapper: even
# its --verify mode requires write access that this MSYS2 runner does not grant.
pacman --config "$work/pacman.conf" --noconfirm -U "$work/$binary" 2>&1 | tee "$evidence/install.log"
cp "$work/$binary.sig" "$evidence/"
require_versions

# The signed package identifies the exact PKGBUILD. Check it against our
# existing source-rebuild recipe and use that same verified source archive.
tar -xf "$work/$binary" -C "$reference"
cp "$reference/.BUILDINFO" "$evidence/published.BUILDINFO"
sed 's/\r$//' "$here/windows-qt-recipe.sha256" > "$evidence/windows-qt-recipe.sha256"
while read -r digest name; do
  fetch_pinned "https://raw.githubusercontent.com/msys2/MINGW-packages/$commit/mingw-w64-qt6-base/$name" "$evidence/recipe/$name" "$digest"
done < "$evidence/windows-qt-recipe.sha256"
(cd "$evidence/recipe" && sha256sum --check "$evidence/windows-qt-recipe.sha256")
recipe_sha=$(sha256sum "$evidence/recipe/PKGBUILD" | cut -d' ' -f1)
grep -Fxq "pkgname = $qtbase" "$evidence/published.BUILDINFO"
grep -Fxq "pkgver = $qt_version-2" "$evidence/published.BUILDINFO"
grep -Fxq "pkgbuild_sha256sum = $recipe_sha" "$evidence/published.BUILDINFO"
cp "$evidence/recipe/PKGBUILD" "$evidence/PKGBUILD"
cp "$evidence/recipe/PKGBUILD" "$evidence/PKGBUILD.upstream"
sed 's/\r$//' "$here/windows-qt-sources.sha256" > "$evidence/qt-sources.sha256"
read -r digest name < "$evidence/qt-sources.sha256"
[[ $name == "$source_archive" ]] || { echo 'Unexpected Qt source archive' >&2; exit 1; }
fetch_pinned "https://download.qt.io/official_releases/qt/6.12/$qt_version/submodules/$source_archive" "$evidence/$source_archive" "$digest"
(cd "$evidence" && sha256sum --check qt-sources.sha256)
tar -xJf "$evidence/$source_archive" -C "$work" "qtbase-everywhere-src-$qt_version/LICENSES"
mv "$work/qtbase-everywhere-src-$qt_version/LICENSES" "$evidence/LICENSES"
for required in Qt6Core.dll Qt6Network.dll; do
  [[ -f "$reference/ucrt64/bin/$required" ]] || { echo "missing $required in signed archive" >&2; exit 1; }
done
(cd "$reference/ucrt64" && find bin lib share -type f -name '*.dll' -print0 |
  LC_ALL=C sort -z | xargs -0 sha256sum --binary) > "$evidence/runtime.sha256"
(cd /ucrt64 && sha256sum --check "$evidence/runtime.sha256")
pacman -Q | LC_ALL=C sort > "$evidence/package-inventory.txt"
cat > "$evidence/README.txt" <<EOF
QtBase $qt_version-2: signed official MSYS2 UCRT64 package, not a local rebuild.
Archive: https://repo.msys2.org/mingw/ucrt64/$binary
Recipe: https://github.com/msys2/MINGW-packages/tree/$commit/mingw-w64-qt6-base
The signed package's .BUILDINFO pins the identical PKGBUILD. Retained source,
patches and licenses are verified against the existing QtBase source pins.
Base DLL hashes are derived from the signed archive and checked before deployment.
Matching MSYS2 QtDeclarative and QtTools packages are unchanged.
EOF
(cd "$evidence" && find . -type f ! -name evidence.sha256 -print0 |
  LC_ALL=C sort -z | xargs -0 sha256sum --binary > evidence.sha256 &&
  sha256sum --check evidence.sha256)
mkdir -p "$(dirname "$destination")"
mv "$evidence" "$destination"
