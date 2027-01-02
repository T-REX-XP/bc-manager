#!/bin/sh
set -eu
# Debian/Ubuntu host: qtbase5-dev libssl-dev libarchive-dev g++ python3 openssl.
# Host Qt5 checks portable parsing/crypto; the release build uses BB10 Qt4.8.
root=$(CDPATH= cd "$(dirname "$0")/../../.." && pwd)
build=$(mktemp -d)
trap 'rm -rf "$build"' EXIT HUP INT TERM
moc "$root/src/native/bcm-manager/startupgate.hpp" -o "$build/moc_startupgate.cpp"
c++ -std=c++11 -fPIC -O2 -Wall -Wextra \
    $(pkg-config --cflags Qt5Core Qt5Test) -I "$root/src/native/bcm-manager" \
    "$root/src/native/bcm-manager/startupgate.cpp" "$build/moc_startupgate.cpp" "$root/tests/native/bcm/startup_fixture.cpp" \
    $(pkg-config --libs Qt5Core Qt5Test) -o "$build/bcm-startup-fixture"
for startup_state in ready error slow; do "$build/bcm-startup-fixture" "$startup_state"; done
cc -O2 -DCJSON_NESTING_LIMIT=16 -c "$root/src/native/vendor/cJSON.c" -o "$build/cJSON.o"
c++ -std=c++11 -fPIC -O2 -Wall -Wextra -Wno-deprecated-declarations \
    $(pkg-config --cflags Qt5Core openssl libarchive) \
    -I "$root/src/native/bcm-manager" \
    "$root/src/native/bcm-manager/catalog.cpp" "$root/tests/native/bcm/catalog_fixture.cpp" "$build/cJSON.o" \
    $(pkg-config --libs Qt5Core openssl libarchive) -o "$build/bcm-catalog-fixture"
"$build/bcm-catalog-fixture" registry "$root/registry/registry.json"
mkdir "$build/config"
cp "$root/scripts/package-verify.sh" "$build/config/package-verify.sh"
c++ -std=c++11 -fPIC -O2 -Wall -Wextra -Wno-deprecated-declarations \
    $(pkg-config --cflags Qt5Core openssl libarchive) -I "$root/src/native/bcm-manager" \
    "$root/src/native/bcm-manager/catalog.cpp" "$root/src/native/bcm-manager/worker.cpp" "$build/cJSON.o" \
    $(pkg-config --libs Qt5Core openssl libarchive) -o "$build/bcm-worker-fixture"
c++ -std=c++11 -fPIC -O2 -Wall -Wextra -Wno-deprecated-declarations -DBCM_TEST_PATHMGR \
    $(pkg-config --cflags Qt5Core openssl libarchive) -I "$root/src/native/bcm-manager" \
    "$root/src/native/bcm-manager/catalog.cpp" "$root/src/native/bcm-manager/worker.cpp" "$build/cJSON.o" \
    $(pkg-config --libs Qt5Core openssl libarchive) -o "$build/bcm-replace-fixture"
BCM_REPLACE_FIXTURE="$build/bcm-replace-fixture" BCM_CATALOG_FIXTURE="$build/bcm-catalog-fixture" BCM_WORKER_FIXTURE="$build/bcm-worker-fixture" \
    python3 -B -m unittest discover -s "$root/tests" -p 'test_bcm_*.py' -v
if test -n "${BCM_SMOKE_CATALOG:-}"; then
    "$build/bcm-catalog-fixture" catalog "$BCM_SMOKE_CATALOG" "$BCM_SMOKE_PUBLIC_KEY"
fi
for package do "$build/bcm-catalog-fixture" archive "$package"; done
