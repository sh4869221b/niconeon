#!/usr/bin/env bash
# Build both arms sequentially after CI has installed its verified UCRT64 SDK.
set -euo pipefail

[[ "${MSYSTEM:-}" == UCRT64 ]] || { echo 'UCRT64 is required' >&2; exit 2; }
cd "$(git rev-parse --show-toplevel)"
repo_root="$PWD"
work="$(mktemp -d /tmp/niconeon-raster.XXXXXX)"
baseline=73fa859bd7580af2728452961710a2a1bbaf50ee
original_candidate=bfda3f15c5d7bde0f9005033fe6e8348c3be9727
candidate=acec664fa976f0bad1d456ff190b0daa91396b4b
git merge-base --is-ancestor "$candidate" HEAD
test "$(git rev-parse "$candidate^")" = "$baseline"

git worktree add --detach "$work/baseline" "$baseline"
git worktree add --detach "$work/candidate" "$candidate"
for source in real_render_profile.cpp bilinear_reference.hpp frame_phases.hpp comment_timing_json.hpp app_profile.hpp; do
  cmp "$work/baseline/tests/perf/$source" "$work/candidate/tests/perf/$source"
done

mkdir -p dist
{
  printf 'builder=%s\nmain=%s\noriginal_candidate=%s\n' "$(git rev-parse HEAD)" \
    bd8df4470a8efd6e95aabb95c1787a53313031d1 "$original_candidate"
  printf 'msystem=%s image=%s image_version=%s\n' "$MSYSTEM" "${ImageOS:-unknown}" "${ImageVersion:-unknown}"
  g++ --version
  cmake --version
  pacman -Q mingw-w64-ucrt-x86_64-{gcc,qt6-base,qt6-declarative,qt6-tools,mpv}
  printf 'patched_mpv_source=0.42.0\nmpv_client_pkgconfig=%s\n' "$(pkgconf --modversion mpv)"
  printf 'complete_pacman_inventory_sha256='
  pacman -Q | LC_ALL=C sort | sha256sum | cut -d' ' -f1
  sha256sum /ucrt64/bin/Qt6Core.dll /ucrt64/bin/libmpv-2.dll
  sha256sum tests/perf/real_render_profile.cpp tests/perf/run_real_render_comparison.py tests/perf/analyze_real_render.py
} > dist/windows-perf-toolchain.txt
cat dist/windows-perf-toolchain.txt

for arm in baseline candidate; do
  source_dir="$work/$arm"
  (
    cd "$source_dir"
    cmake --preset windows-release -DNICONEON_BUILD_PERF_TOOLS=ON
    cmake --build --preset windows-release --parallel 4
    ctest --preset windows-release --output-on-failure \
      --output-junit "$(cygpath -am "$repo_root/dist/raster-$arm-tests.xml")"
  )
  arm_build="$source_dir/build/windows-release"
  {
    cat "$repo_root/dist/windows-perf-toolchain.txt"
    printf 'arm=%s\nsource=%s\nsource_tree=%s\n' "$arm" \
      "$(git -C "$source_dir" rev-parse HEAD)" "$(git -C "$source_dir" rev-parse 'HEAD^{tree}')"
    (
      cd "$arm_build"
      sha256sum niconeon.exe real_render_profile.exe
    )
  } > "$arm_build/windows-perf-build.txt"
  bundle="niconeon-raster-$arm"
  NICONEON_WINDOWS_PERF_BUNDLE=1 NICONEON_RELEASE_BASENAME="$bundle" \
    NICONEON_BUILD_DIR="$arm_build" NICONEON_MPV_SOURCE_DIR=/ucrt64/share/niconeon/libmpv-source \
    scripts/release/package_windows_msys2.sh ci
  scripts/release/verify_binary_artifact_licenses.sh "dist/$bundle-binaries.zip"
  grep -F 'real_render_profile.exe' "dist/$bundle-dependency-report.txt" >/dev/null
  unzip -Z1 "dist/$bundle-binaries.zip" | grep -xF "$bundle/real_render_profile.exe"
done
