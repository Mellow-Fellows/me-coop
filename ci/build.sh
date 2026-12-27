#!/bin/sh
# Builds ME-Coop's release files from a checkout, inside the build image (ci/Dockerfile). The one build script: the release
# workflow (.github/workflows/release.yml) and ci/reproduce.sh run exactly this, so their files can be compared byte for byte.
#
#   ci/build.sh <source dir> <out dir> [--version <x.y.z[-pre]>]
#
# <source dir>: a git checkout with its four submodules (third_party/), with no uncommitted changes. <out dir> must not exist;
# it gets the release's files (ci/package.py): MECoopLoader.asi, MECoopMod.dll, me-coop-<version>.zip, manifest.json,
# SHA256SUMS, build-inputs.txt, and symbols/ (the PDBs: not release files, but byte-identical in every rebuild, so a crash
# report from a release can be read with a rebuild's symbols). Without --version it builds <project version>-dev.
# BUILD_DIR (default <out dir>.build) is the CMake build folder; JOBS (default 2) the parallel compiles.
set -eu

die() { echo "ci/build.sh: $*" >&2; exit 1; }
[ $# -ge 2 ] || die "usage: ci/build.sh <source dir> <out dir> [--version <x.y.z[-pre]>]"
src=$(realpath "$1")
out=$(realpath -m "$2")
shift 2
version=
while [ $# -gt 0 ]; do
  case $1 in
    --version) version=$2; shift 2 ;;
    *) die "unknown argument $1" ;;
  esac
done
build=$(realpath -m "${BUILD_DIR:-$out.build}")
here=$(cd "$(dirname "$0")" && pwd)

[ -d /opt/xwin ] && [ -f /opt/ffdec/ffdec.jar ] || die "run this inside the build image (ci/Dockerfile)"
[ -e "$out" ] && die "$out exists"
git -C "$src" rev-parse --verify -q HEAD >/dev/null || die "$src is not a git checkout"
for sub in third_party/LExSDKv2 third_party/enet third_party/miniupnp third_party/libsodium; do
  [ -n "$(ls -A "$src/$sub" 2>/dev/null)" ] || die "$src/$sub is empty: clone with --recurse-submodules"
done
# A build of uncommitted changes isn't a build of the commit it names.
dirty=$(git -C "$src" status --porcelain --ignore-submodules=none)
[ -z "$dirty" ] || die "$src has uncommitted changes:
$dirty"

echo "ci/build.sh: $(git -C "$src" rev-parse HEAD) version ${version:-(dev)} in $build"
rm -rf "$build"
cmake -S "$src" -B "$build" -G Ninja -DCMAKE_TOOLCHAIN_FILE=cmake/clang-cl-xwin.cmake -DCMAKE_BUILD_TYPE=RelWithDebInfo \
  -DXWIN_DIR=/opt/xwin -DFFDEC_JAR=/opt/ffdec/ffdec.jar ${version:+-DMECOOP_VERSION="$version"}
cmake --build "$build" -j "${JOBS:-2}" --target MECoopLoader-LE1 MECoopMod-LE1
python3 -I "$here/package.py" --src "$src" --build "$build" --out "$out"
echo "ci/build.sh: done:"
cat "$out/SHA256SUMS"
