#!/usr/bin/env bash
# Build g3hook.so and g3pad for the Goggles 3 (arm64, Android 9 / API 28). Needs ANDROID_NDK_HOME.
set -euo pipefail
cd "$(dirname "$0")"
HOST=$(uname -s | tr '[:upper:]' '[:lower:]')-x86_64
CC="$ANDROID_NDK_HOME/toolchains/llvm/prebuilt/$HOST/bin/aarch64-linux-android28-clang"
mkdir -p out
"$CC" -O2 -Wall -Wextra -std=c11 -D_GNU_SOURCE -shared -fPIC -o out/g3hook.so g3hook.c -ldl -pthread
"$CC" -O2 -Wall -Wextra -std=c11 -D_GNU_SOURCE -o out/g3pad g3pad.c -pthread
tr -d '\r' < g3pad.sh > out/g3pad.sh
ls -l out
