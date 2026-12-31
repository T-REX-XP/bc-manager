#!/usr/bin/env bash
# GitHub-hosted Linux build of the BAR and matching root bootstrap.
set -euo pipefail
root=$(cd "$(dirname "$0")/.." && pwd)
build=${1:?build number required}
public_key=${2:?public PEM required}
output=${3:?output directory required}
[[ "$build" =~ ^(0|[1-9][0-9]{0,4})$ ]] && (( 10#$build <= 65535 ))
test -f "$public_key"
mkdir -p "$output"
output=$(cd "$output" && pwd)
stage="$output/stage"
test ! -e "$stage" || { echo 'Choose a clean output directory' >&2; exit 1; }
mkdir -p "$stage/config"
cp -a "$root/src/native/bcm-manager/assets" "$stage/assets"
cp "$public_key" "$stage/config/release-key.pem"
cp "$root/scripts/package-verify.sh" "$stage/config/package-verify.sh"
cp "$root/assets/isrgrootx1.pem" "$stage/config/tls-ca.pem"
python3 - "$root/src/native/bcm-manager/bar-descriptor.xml" "$stage/bar-descriptor.xml" "$build" <<'PY'
from pathlib import Path
import re
import sys
source, target, build = sys.argv[1:]
text = Path(source).read_text(encoding='utf-8')
text, count = re.subn(r'<buildId>[0-9]+</buildId>', '<buildId>' + build + '</buildId>', text)
assert count == 1
Path(target).write_text(text, encoding='utf-8')
PY

go_image='ghcr.io/xiazy/go-qnx:1.27.2@sha256:1915ce0568acda8de04c82be016a47fa267858aef4b7c7b77402363770c04669'
go_runtime_image=${BCM_GO_IMAGE:-$go_image}
go_cache=${BCM_GO_CACHE:-$stage/go-cache}
mkdir -p "$go_cache"
docker run --rm --network none --entrypoint /bin/sh \
  --mount "type=bind,source=$root/src/native/bcm-manager/fetch,target=/source,readonly" \
  --mount "type=bind,source=$stage,target=/output" \
  --mount "type=bind,source=$go_cache,target=/go-cache" \
  --env GOCACHE=/go-cache --workdir /source "$go_runtime_image" -c \
  "set -eu; CGO_ENABLED=1 go test -count=1 ./...; go vet ./...; GOOS=qnx GOARCH=arm GOARM=7 CGO_ENABLED=0 go build -trimpath -ldflags='-s -w -buildid=' -o /output/bcm-fetch ."

ndk_image='yamsergey/bb10-ndk@sha256:ab2f7a53011ec7792c8a7bb6ec63dcfd3d124d7fe55463cc25069b2f7e37a273'
ndk_runtime_image=${BCM_NDK_IMAGE:-$ndk_image}
docker run --rm --network none --entrypoint /bin/bash \
  --mount "type=bind,source=$root,target=/source,readonly" \
  --mount "type=bind,source=$stage,target=/output" \
  --workdir /output "$ndk_runtime_image" -c '
    source /root/bbndk/bbndk-env_10_3_1_995.sh >/dev/null
    set -euo pipefail
    sdk=$QNX_TARGET
    qt="$sdk/usr/include/qt4"
    qtlibs="$sdk/armle-v7/usr/lib/qt4/lib"
    mkdir -p /output/linker-libs
    ln -sf "$sdk/armle-v7/lib/libcpp.so.4" /output/linker-libs/libcpp.so
    source=/source/src/native/bcm-manager
    flags=(-V4.8.3,gcc_ntoarmv7le -lang-c++ -Wc,-std=gnu++98 -O2 -Wall -Wextra -Wc,-Werror
      -I "$qt" -I "$qt/QtCore" -I "$qt/QtNetwork" -I "$source"
      -L "$qtlibs" "-Wl,-rpath-link,$qtlibs")
    link_flags=(-V4.8.3,gcc_ntoarmv7le -lang-c++ -L /output/linker-libs -L "$qtlibs" "-Wl,-rpath-link,$qtlibs")
    libraries=(-lQtCore -lcrypto -larchive -lsocket -lz -lbz2 -lm)
    qcc -V4.8.3,gcc_ntoarmv7le -Wc,-std=gnu99 -DCJSON_NESTING_LIMIT=16 -O2 -c /source/src/native/vendor/cJSON.c -o cJSON.o
    qcc "${flags[@]}" -c "$source/catalog.cpp" -o catalog.o
    moc "$source/applicationui.hpp" -o moc_applicationui.cpp
    moc "$source/startupgate.hpp" -o moc_startupgate.cpp
    qcc "${flags[@]}" -c "$source/worker.cpp" -o worker.o
    qcc "${flags[@]}" -c "$source/qnx-compat.cpp" -o qnx-compat.o
    qcc "${link_flags[@]}" worker.o qnx-compat.o catalog.o cJSON.o "${libraries[@]}" -o bcm-worker
    for member in main applicationui startupgate; do
      qcc "${flags[@]}" -c "$source/$member.cpp" -o "$member.o"
    done
    qcc "${flags[@]}" -c moc_applicationui.cpp -o moc_applicationui.o
    qcc "${flags[@]}" -c moc_startupgate.cpp -o moc_startupgate.o
    qcc "${link_flags[@]}" main.o applicationui.o startupgate.o qnx-compat.o \
      moc_applicationui.o moc_startupgate.o catalog.o cJSON.o "${libraries[@]}" \
      -lQtNetwork -lQtDeclarative -lbbcascades -lbb -lbbdevice -o bcm-manager
    for binary in bcm-manager bcm-worker bcm-fetch; do
      ntoarm-readelf -h "$binary" | grep -q "Machine:.*ARM"
      ntoarm-readelf -h "$binary" | grep -q "Class:.*ELF32"
      ntoarm-readelf -d "$binary" > "$binary.dependencies"
    done
  '
python3 "$root/scripts/make-bcm-self-bootstrap.py" --stage "$stage"
docker run --rm --network none --entrypoint /bin/bash \
  --mount "type=bind,source=$stage,target=/output" \
  --workdir /output "$ndk_runtime_image" -c '
    source /root/bbndk/bbndk-env_10_3_1_995.sh >/dev/null
    set -euo pipefail
    blackberry-nativepackager -package bcm-manager.bar bar-descriptor.xml
  '
python3 "$root/scripts/finish-bcm-build.py" --stage "$stage" --output "$output" --build "$build" --go-image "$go_image"
