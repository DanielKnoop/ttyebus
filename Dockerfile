FROM debian:trixie-slim
RUN apt-get update && apt-get install -y --no-install-recommends gcc-arm-linux-gnueabihf libc6-dev-armhf-cross gcc libc6-dev make kmod device-tree-compiler python3 libelf1t64 libssl3t64 && apt-get clean
RUN apt-get install -y --no-install-recommends qemu-user && apt-get clean
COPY packages.sha256 *.deb /tmp/kernel/
RUN set -e; cd /tmp/kernel; sha256sum -c packages.sha256; \
    while read -r hash f; do \
      case "$f" in linux-kbuild*armhf*) dest=/opt/armhf ;; *) dest=/ ;; esac; \
      dpkg-deb -x "$f" "$dest"; \
    done < packages.sha256
ENV KDIR=/usr/src/linux-headers-6.18.65+rpt-rpi-v6 ARCH=arm CROSS_COMPILE=arm-linux-gnueabihf- DTBDIR=/usr/lib/modules/6.18.65+rpt-rpi-v6/dtb
# Die Device-ID-Tabellen müssen für 32-Bit-Zeiger ausgewertet werden.
RUN printf '%s\n' '#!/bin/sh' 'exec qemu-arm -L /usr/arm-linux-gnueabihf /opt/armhf/usr/lib/linux-kbuild-6.18.65+rpt/scripts/mod/modpost.real-lsb-32 "$@"' > "$KDIR/scripts/mod/modpost"
WORKDIR /work
