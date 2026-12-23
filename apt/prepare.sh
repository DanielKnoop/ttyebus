#!/bin/bash
set -euo pipefail
version=$(dpkg-parsechangelog -SVersion)
mkdir -p site/pool/main site/dists/testing/main/binary-armhf
deb="site/pool/main/ttyebus-dkms_${version}_all.deb"
if [[ $version == 2.0~dev1 ]]; then
    curl -fsSL --retry 3 https://github.com/DanielKnoop/ttyebus/releases/download/v2.0-dev1/ttyebus-dkms_2.0.dev1_all.deb -o "$deb"
    echo "7f349d46c9674fd4ce3dec553dd42253fb538252b695824d4f1d8cfc16ebb008  $deb" | sha256sum -c -
else
    docker run --rm -v "$PWD:/src:ro" -v "$PWD/site/pool/main:/out" debian:trixie-slim sh -ec '
        apt-get update -qq
        DEBIAN_FRONTEND=noninteractive apt-get install -y --no-install-recommends build-essential debhelper dh-dkms device-tree-compiler
        mkdir /tmp/ttyebus
        cd /tmp/ttyebus
        cp -r /src/debian /src/Makefile /src/*.h /src/ttyebusm.c /src/*.dts /src/README.md .
        dpkg-buildpackage -A -us -uc
        cp ../ttyebus-dkms_*_all.deb /out/
    '
    test "$(dpkg-deb -f "$deb" Provides)" = ttyebus
fi
test "$(dpkg-deb -f "$deb" Package)" = ttyebus-dkms
test "$(dpkg-deb -f "$deb" Version)" = "$version"
test "$(dpkg-deb -f "$deb" Architecture)" = all
cp apt/ttyebus.gpg apt/index.html apt/ttyebus.sources site/
cd site
index=dists/testing/main/binary-armhf/Packages
apt-ftparchive packages pool > "$index"
grep -qx 'Package: ttyebus-dkms' "$index"
gzip -n -9c "$index" > "$index.gz"
apt-ftparchive -o APT::FTPArchive::Release::Origin=ttyebus \
    -o APT::FTPArchive::Release::Label=ttyebus \
    -o APT::FTPArchive::Release::Suite=testing \
    -o APT::FTPArchive::Release::Codename=testing \
    -o APT::FTPArchive::Release::Architectures=armhf \
    -o APT::FTPArchive::Release::Components=main \
    release dists/testing > Release
mv Release dists/testing/
