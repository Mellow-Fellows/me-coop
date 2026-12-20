#!/bin/sh
# Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
# SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
# See LICENSE.md.

src=$1
bin=$2
shift 2

relative() {
  case $1 in
    "$bin") out=. ;;
    "$bin"/*) out=${1#"$bin"/} ;;
    "$src") out=mecoop-src ;;
    "$src"/*) out=mecoop-src/${1#"$src"/} ;;
    *) return 1 ;;
  esac
}

n=$#
i=0
for arg do
  i=$((i + 1))
  if [ "$i" -gt 1 ]; then  # the first is the compiler (or the next launcher)
    case $arg in
      -fdebug-prefix-map=* | -fmacro-prefix-map=*) ;;
      *)
        if relative "$arg"; then
          arg=$out
        else
          for option in -imsvc /imsvc -isystem -I /I -Fp /Fp -Fo /Fo -Fd /Fd -Yc /Yc -Yu /Yu -FI /FI; do
            case $arg in
              "$option"*)
                if relative "${arg#"$option"}"; then arg=$option$out; fi
                break
                ;;
            esac
          done
        fi
        ;;
    esac
  fi
  set -- "$@" "$arg"
done
shift "$n"
exec "$@"
