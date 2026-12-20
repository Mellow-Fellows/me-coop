# ME-Coop's build environment: the same for the release workflow (.github/workflows/release.yml) and for anyone rebuilding a
# release to check it (ci/reproduce.sh).
# - Ubuntu 26.04 pinned by digest; its packages from Ubuntu's snapshot service at one moment, checked against ci/packages.lock;
# - every downloaded file by its hash (ci/fetch.sh): xwin, Microsoft's C/C++ runtime and Windows SDK splatted by xwin from a
#   saved Visual Studio channel file (the splat checked by its tree hash), JPEXS FFDec (it compiles the mod's Flash movie).
# Never published: it carries Microsoft's runtime and SDK, whose terms forbid passing them on, and GPL packages. Build it where
# you use it. Building it accepts Microsoft's terms for the runtime and SDK (xwin --accept-license):
# https://visualstudio.microsoft.com/license-terms/ (Visual Studio Community or Build Tools; see the README's "Source
# available" section).
#
#   docker build -t me-coop-build ci/
#
# The context is the ci/ folder.

# Moving these forward means a new packages.lock (its first line says how).
ARG BASE=ubuntu:26.04@sha256:a8417def3fc37c2d8cf513fe69ef871d415a45a27847779fae461c5047710edd
ARG SNAPSHOT=20261215T000000Z

FROM ${BASE} AS base
ARG SNAPSHOT
ENV DEBIAN_FRONTEND=noninteractive LC_ALL=C.UTF-8 TZ=UTC

# apt reads only the snapshot. Its https needs CA certificates, which the base image lacks: they come from the snapshot first
# without checking the certificate (the signed InRelease still checks every package), then everything with it. Without them
# `apt-get update` would fail over to nothing and still exit 0, so the lists are checked to come from the snapshot only.
RUN set -eu; \
    rm -f /etc/apt/sources.list /etc/apt/sources.list.d/*; \
    printf '%s\n' 'Types: deb' "URIs: https://snapshot.ubuntu.com/ubuntu/${SNAPSHOT}/" \
        'Suites: resolute resolute-updates resolute-security' 'Components: main universe' \
        'Signed-By: /usr/share/keyrings/ubuntu-archive-keyring.gpg' > /etc/apt/sources.list.d/snapshot.sources; \
    apt-get -o Acquire::https::Verify-Peer=false update; \
    apt-get -o Acquire::https::Verify-Peer=false install -y --no-install-recommends ca-certificates; \
    rm -rf /var/lib/apt/lists/*; \
    apt-get update; \
    if ls /var/lib/apt/lists | grep -v -e '^snapshot\.ubuntu\.com_' -e '^lock$' -e '^partial$' -e '^auxfiles$'; then \
        echo 'apt lists from somewhere other than the snapshot' >&2; exit 1; \
    fi; \
    apt-get install -y --no-install-recommends \
        clang lld llvm cmake ninja-build python3 openjdk-21-jre-headless git zip unzip curl; \
    rm -rf /var/lib/apt/lists/*

COPY fetch.sh /usr/local/bin/mecoop-fetch

# ---------- Microsoft's C/C++ runtime and Windows SDK, through xwin ----------
# xwin reads the Visual Studio channel file saved in ci/ (17.14.44), not the live one, whose servicing updates replace the
# packages under the same names; the splatted tree is checked by its hash (files and links). A new channel file means a new
# XWIN_TREE. The same pins as the Mellow Fellows launcher's build image.
FROM base AS xwin
ARG XWIN_VERSION=0.10.0
ARG XWIN_SHA256=d870eb4b2f390878af6da1ccd3cf321d22fcb72720984853b4be732ae597fc88
ARG VS_CHANNEL=vs-channel-17.14.44.json
ARG VS_CHANNEL_SHA256=b300b5af6b2056b64861c3bb0329fe3356e24cd2c4b45e9d78a9a7ec123b1ed6
ARG XWIN_TREE=1e8f801ad510ec0d466915c3895101d19bc0557f6992d6744ddbc9d8d9b3a384
COPY ${VS_CHANNEL} /tmp/xwin/channel.json
RUN set -eu; \
    cd /tmp/xwin; \
    echo "${VS_CHANNEL_SHA256}  channel.json" | sha256sum -c -; \
    mecoop-fetch xwin.tar.gz "${XWIN_SHA256}" \
        "https://github.com/Jake-Shadle/xwin/releases/download/${XWIN_VERSION}/xwin-${XWIN_VERSION}-x86_64-unknown-linux-musl.tar.gz"; \
    tar -xzf xwin.tar.gz --strip-components=1; \
    ./xwin --accept-license --manifest channel.json --crt-version 14.44.17.14 --sdk-version 10.0.26100 \
        splat --output /opt/xwin; \
    cd /opt/xwin; \
    { find . -type f -print0 | LC_ALL=C sort -z | xargs -0 sha256sum; find . -type l -printf '%p -> %l\n' | LC_ALL=C sort; } \
        | sha256sum | cut -d' ' -f1 > /opt/xwin.tree; \
    echo "xwin tree $(cat /opt/xwin.tree)"; \
    if [ "$(cat /opt/xwin.tree)" != "${XWIN_TREE}" ]; then \
        echo "the runtime/SDK files aren't the pinned ones" >&2; exit 1; \
    fi; \
    rm -rf /tmp/xwin

# ---------- JPEXS FFDec: compiles the mod's ActionScript into its Flash movie ----------
# The zip by its hash; cmake/flash-movies.cmake checks the jar's hash again at configure.
FROM base AS ffdec
ARG FFDEC_VERSION=26.4.0
ARG FFDEC_ZIP_SHA256=56ce960aeafc7caf034e2052ba49f878a883f7c7ca690da6eeffca9587b5e4b9
RUN set -eu; \
    mkdir -p /tmp/ffdec /opt/ffdec; \
    cd /tmp/ffdec; \
    mecoop-fetch ffdec.zip "${FFDEC_ZIP_SHA256}" \
        "https://github.com/jindrapetrik/jpexs-decompiler/releases/download/version${FFDEC_VERSION}/ffdec_${FFDEC_VERSION}.zip"; \
    unzip -q ffdec.zip -d /opt/ffdec; \
    rm -rf /tmp/ffdec

# ---------- The image builds run in ----------
FROM base
COPY --from=xwin /opt/xwin /opt/xwin
COPY --from=xwin /opt/xwin.tree /opt/build/xwin.tree
COPY --from=ffdec /opt/ffdec /opt/ffdec
COPY --from=xwin /opt/build/fetched.txt /opt/build/fetched-xwin.txt
COPY --from=ffdec /opt/build/fetched.txt /opt/build/fetched-ffdec.txt
ENV XWIN_DIR=/opt/xwin FFDEC_JAR=/opt/ffdec/ffdec.jar

# What the image holds, for the record next to every build (build-inputs.txt, a release asset): every input with its version
# or hash. Its packages must be exactly the locked ones (CHECK_LOCK=0 only to write a new packages.lock: its first line says how).
ARG CHECK_LOCK=1
ARG BASE
ARG SNAPSHOT
COPY packages.lock /opt/build/packages.lock
RUN set -eu; \
    dpkg-query -W -f '${Package}=${Version}\n' | LC_ALL=C sort > /opt/build/packages.now; \
    if [ "${CHECK_LOCK}" = 1 ]; then grep -v '^#' /opt/build/packages.lock | diff -u - /opt/build/packages.now; fi; \
    { \
        echo "base ${BASE}"; \
        echo "snapshot ${SNAPSHOT}"; \
        echo "xwin-tree $(cat /opt/build/xwin.tree)"; \
        cat /opt/build/fetched-*.txt | sed 's/^/fetch /'; \
        sed 's/^/package /' /opt/build/packages.now; \
    } > /opt/build/inputs.txt; \
    git config --system --add safe.directory '*'

WORKDIR /work
