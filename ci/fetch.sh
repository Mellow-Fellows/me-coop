#!/bin/sh
# Downloads one pinned file for the build image (ci/Dockerfile) and checks it; fails unless it has exactly the
# pinned hash. Tries each address in order. No copy of our own: a replaced or vanished upstream file fails the
# build until its pin is moved. Each file fetched is noted in /opt/build/fetched.txt with its hash and every
# address it's pinned to (not the one that answered, which may differ between builders), for the build's record.
#
#   fetch.sh <file> <sha256> <url>...
set -eu

file=$1 sha256=$2
shift 2
for url in "$@"; do
    if curl --proto '=https' --tlsv1.2 -fsSLo "$file" "$url" && echo "$sha256  $file" | sha256sum -c - >/dev/null 2>&1; then
        echo "$file: OK ($url)"
        mkdir -p /opt/build
        echo "$file $sha256 $*" >> /opt/build/fetched.txt
        exit 0
    fi
    echo "$file: not from $url" >&2
done
rm -f "$file"
echo "$file: no address gave the pinned file ($sha256)" >&2
exit 1
