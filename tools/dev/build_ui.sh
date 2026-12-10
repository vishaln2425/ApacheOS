#!/bin/sh
# Build both tablet UI binaries on the Mac, matching CI:
#   build/apacheos-ui         static musl (zig), CPU-only fallback
#   build/apacheos-ui-bionic  Android NDK API 28, PowerVR GPU via gpu-env
set -eu
R=$(cd "$(dirname "$0")/../.." && pwd)
cd "$R/ui"
zig cc -target arm-linux-musleabihf -mcpu=cortex_a53 -O2 -static -s -Wall -Wextra \
    -o "$R/build/apacheos-ui" main.c car3d.c -lm -lpthread
NDK=${ANDROID_NDK_HOME:-$(ls -d /opt/homebrew/share/android-commandlinetools/ndk/* | sort -V | tail -1)}
T=$(ls -d "$NDK"/toolchains/llvm/prebuilt/*/bin)
"$T/armv7a-linux-androideabi28-clang" -O2 -mcpu=cortex-a53 -mfpu=neon-vfpv4 -Wall -Wextra -Wl,--pack-dyn-relocs=none \
    -o "$R/build/apacheos-ui-bionic" main.c car3d.c -ldl -lm
"$T/llvm-strip" "$R/build/apacheos-ui-bionic"
ls -l "$R/build/apacheos-ui" "$R/build/apacheos-ui-bionic"
