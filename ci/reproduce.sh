#!/bin/sh
# Rebuilds a released ME-Coop version from its public source and compares the files with the release's. Anyone can run it:
# a match means the release holds exactly what its source does.
#
#   ci/reproduce.sh v<version> [--repo <owner>/<repo>] [--keep <dir>]
#
# Needs git, curl and docker (or podman: CONTAINER=podman), about 6 GB of disk and an internet connection. It clones the tag
# with its submodules (GitHub's generated source archives lack the submodules and aren't byte-stable), builds the build image
# from that clone's ci/Dockerfile (this accepts Microsoft's license terms for the C/C++ runtime and Windows SDK the image
# downloads: see ci/Dockerfile), runs ci/build.sh in it, downloads the release's SHA256SUMS and compares the release's files:
# MECoopLoader.asi, MECoopMod.dll and the zip. manifest.json and build-inputs.txt name the commit the release workflow saw and
# aren't compared. The build files are kept in --keep's folder (default: a new temporary one, removed on success).
#
# Each release's files also carry GitHub's build attestation:
#   gh attestation verify MECoopMod.dll --repo <owner>/<repo>
set -eu

die() { echo "reproduce.sh: $*" >&2; exit 1; }
[ $# -ge 1 ] || die "usage: ci/reproduce.sh v<version> [--repo <owner>/<repo>] [--keep <dir>]"
tag=$1
shift
repo=Mellow-Fellows/me-coop
keep=
while [ $# -gt 0 ]; do
  case $1 in
    --repo) repo=$2; shift 2 ;;
    --keep) keep=$2; shift 2 ;;
    *) die "unknown argument $1" ;;
  esac
done
case $tag in v[0-9]*) ;; *) die "not a version tag: $tag" ;; esac
version=${tag#v}
engine=${CONTAINER:-docker}
command -v "$engine" >/dev/null || die "$engine not found (CONTAINER=podman for podman)"

work=${keep:-$(mktemp -d)}
mkdir -p "$work"
work=$(realpath "$work")
echo "reproduce.sh: $repo $tag in $work"

git clone --quiet --branch "$tag" --depth 1 --recurse-submodules --shallow-submodules \
  "https://github.com/$repo.git" "$work/src"
image="me-coop-build:$(git -C "$work/src" rev-parse --short=12 "HEAD:ci")"
"$engine" build --quiet -t "$image" "$work/src/ci" >/dev/null
rm -rf "$work/out" "$work/build"
"$engine" run --rm --network none -u "$(id -u):$(id -g)" -e HOME=/tmp -e BUILD_DIR=/work/build \
  -v "$work/src:/work/src:ro" -v "$work:/work/rw" "$image" \
  sh -c "BUILD_DIR=/work/rw/build /work/src/ci/build.sh /work/src /work/rw/out --version '$version'"

curl --proto '=https' -fsSL -o "$work/SHA256SUMS.release" "https://github.com/$repo/releases/download/$tag/SHA256SUMS"
fail=0
for f in MECoopLoader.asi MECoopMod.dll "me-coop-$version.zip"; do
  want=$(awk -v f="$f" '$2 == f { print $1 }' "$work/SHA256SUMS.release")
  got=$(awk -v f="$f" '$2 == f { print $1 }' "$work/out/SHA256SUMS")
  if [ -n "$want" ] && [ "$want" = "$got" ]; then
    echo "same      $f  $got"
  else
    echo "DIFFERENT $f  release ${want:-missing}, rebuild ${got:-missing}"
    fail=1
  fi
done
[ $fail = 0 ] || die "the rebuild differs from the release (files kept in $work)"
echo "reproduce.sh: $tag rebuilt byte-identical"
[ -n "$keep" ] || rm -rf "$work"
