#!/bin/sh
# Crossbuild auf einem lokalen ARM64-Docker-Host. Kein Installationsschritt.
set -eu
cd "$(dirname "$0")"
context=${TTYEBUS_CONTEXT:-colima-ttyebus-local}
case "$(docker context inspect "$context" --format '{{.Endpoints.docker.Host}}')" in
    unix://*) ;;
    *) echo "Lokaler Docker-Socket erforderlich" >&2; exit 1 ;;
esac
docker_local() { docker --context "$context" "$@"; }
if [ "${1:-}" = "--prepare" ]; then
    cache=${TTYEBUS_CACHE:-../packages}
    mkdir -p "$cache"
    while read -r hash file; do
        if [ ! -f "$cache/$file" ]; then
            curl -fsSL --retry 2 -o "$cache/$file.part" "https://archive.raspberrypi.com/debian/pool/main/l/linux/$file"
            mv "$cache/$file.part" "$cache/$file"
        fi
    done < packages.sha256
    cp packages.sha256 "$cache/"
    (cd "$cache" && shasum -a 256 -c packages.sha256)
    docker_local build -t ttyebus-kbuild -f Dockerfile "$cache"
fi
docker_local run --rm --pull=never --network none --cap-drop=ALL \
    --security-opt=no-new-privileges -v "$PWD:/work" ttyebus-kbuild \
    sh -ec 'make clean && make check && modinfo ttyebus.ko && sha256sum ttyebus.ko ttyebus-zero-w.dtbo'
