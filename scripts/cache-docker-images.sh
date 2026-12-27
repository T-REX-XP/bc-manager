#!/usr/bin/env bash
# Cache immutable Docker toolchains as a compressed archive on ephemeral runners.
set -euo pipefail
mode=${1:?load or prepare}
archive=${2:?archive path}
ndk='yamsergey/bb10-ndk@sha256:ab2f7a53011ec7792c8a7bb6ec63dcfd3d124d7fe55463cc25069b2f7e37a273'
go='ghcr.io/xiazy/go-qnx:1.27.2@sha256:1915ce0568acda8de04c82be016a47fa267858aef4b7c7b77402363770c04669'
ndk_tag='bcm-ndk-cache:ab2f7a53'
go_tag='bcm-go-cache:1915ce05'
if [[ "$mode" == load ]]; then
  test -s "$archive"
  zstd -dc "$archive" | docker load
  docker image inspect "$ndk_tag" "$go_tag" >/dev/null
  rm -f "$archive"
elif [[ "$mode" == prepare ]]; then
  docker pull "$ndk"
  docker pull "$go"
  docker tag "$ndk" "$ndk_tag"
  docker tag "$go" "$go_tag"
  free_mb=$(df -Pm "$(dirname "$archive")" | awk 'NR==2 {print $4}')
  if (( free_mb < 5000 )); then
    echo "Skipping image cache: only $free_mb MiB free" >&2
    exit 0
  fi
  docker save "$ndk_tag" "$go_tag" | zstd -T0 -1 -o "$archive"
else
  echo 'Use load or prepare' >&2
  exit 2
fi
