#!/bin/sh
# Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
# SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
# See LICENSE.md.

ccache=$MECOOP_CCACHE_EXE

escape() { printf '%s' "$1" | sed 's/[][\.*^$|/]/\\&/g'; }
bin_re=$(escape "$MECOOP_CCACHE_BIN")
src_re=$(escape "$MECOOP_CCACHE_SRC")
normalize() { sed "s/$bin_re/@BUILD@/g; s/$src_re/@SOURCE@/g"; }

shared=1
compdir=0
xclang=
after_xclang=0
pch=
fi_header=
yc=0
show_includes=0
for arg do
  if [ "$after_xclang" -eq 1 ]; then
    after_xclang=0
    case $arg in
      -fdebug-prefix-map=* | -fmacro-prefix-map=* | -fno-pch-timestamp) xclang="$xclang$arg
" ;;
      *) shared=0 ;;
    esac
    continue
  fi
  case $arg in
    -Xclang) after_xclang=1 ;;
    -fdebug-compilation-dir=.) compdir=1 ;;
    -fdebug-compilation-dir=*) compdir=0 ;;  # clang takes the last
    /Yc* | -Yc*) yc=1 ;;
    /Fp* | -Fp*) pch=${arg#???} ;;
    /FI* | -FI*) fi_header=${arg#???} ;;
    /showIncludes | -showIncludes) show_includes=1 ;;
  esac
done
[ "$compdir" -eq 1 ] || shared=0
[ -z "${CL-}${_CL_-}" ] || shared=0
case $MECOOP_CCACHE_BIN in *:*) shared=0 ;; esac

if [ "$yc" -eq 1 ] && [ -n "$pch" ]; then
  rm -f "$pch.sum"
fi

if [ "$shared" -eq 0 ]; then
  unset CCACHE_NOHASHDIR CCACHE_IGNOREOPTIONS CCACHE_PCH_EXTSUM CCACHE_EXTRAFILES
  exec "$ccache" "$@"
fi

dir=$MECOOP_CCACHE_BIN/ccache-xclang
sum=$(printf '%s' "$xclang" | normalize | sha256sum | cut -d' ' -f1)
xfile=$dir/$sum
if [ ! -e "$xfile" ]; then
  mkdir -p "$dir"
  printf '%s' "$xclang" | normalize > "$xfile.$$" && mv "$xfile.$$" "$xfile"
fi
export CCACHE_NOHASHDIR=1 CCACHE_IGNOREOPTIONS='-Xclang*' CCACHE_PCH_EXTSUM=1
export CCACHE_EXTRAFILES="$xfile"

if [ "$yc" -eq 0 ] || [ -z "$pch" ]; then
  exec "$ccache" "$@"
fi

includes=$pch.includes
CCACHE_EXTRAFILES="$xfile:$MECOOP_CCACHE_DIRID" "$ccache" "$@" > "$includes"
status=$?
cat "$includes"
[ "$status" -eq 0 ] || exit "$status"
[ "$show_includes" -eq 1 ] && grep -q '^Note: including file:' "$includes" || exit 0

source=
for arg do source=$arg; done  # the last argument: the source (CMake's Ninja rule ends with `-c -- <source>`)
bad=$pch.sum.bad
rm -f "$bad"
{
  "$1" --version || : > "$bad"
  printf '%s\n' "$@"
  { printf '%s\n' "$source" "$fi_header"; sed -n 's/^Note: including file: *//p' "$includes"; } | while IFS= read -r file; do
    printf '== %s\n' "$file"
    cat "$file" || : > "$bad"
  done
} | normalize | sha256sum > "$pch.sum.$$"
if [ -e "$bad" ]; then
  rm -f "$bad" "$pch.sum.$$"
else
  mv "$pch.sum.$$" "$pch.sum"
fi
exit 0
