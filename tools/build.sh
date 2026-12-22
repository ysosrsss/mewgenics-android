#!/bin/sh
# One-shot build:
#   Clean-Room Lazy JIT APK (no PC copy needed at build time):
#     tools/build.sh --lazy                      -> out/Mewgenics-Android-Lazy-<version>.apk
#   Expert AOT APK (static recompilation from your own Mewgenics.exe):
#     tools/build.sh /path/to/Mewgenics.exe      -> out/Mewgenics-Android-AOT-<version>.apk
#
# Run inside the build image (docker/Dockerfile), or on a Linux box with Rust + aarch64-linux-android,
# clang, python3 and ANDROID_SDK pointing at an SDK with NDK 27.3.13750724 and CMake 3.31.6.
# Optional: MEW_KEYSTORE / MEW_KEYSTORE_PASSWORD / MEW_KEY_ALIAS / MEW_KEY_PASSWORD sign the
# release APK with your key (otherwise the SDK's debug key is used). JOBS sets build parallelism.
set -e
ROOT=$(cd "$(dirname "$0")/.." && pwd)
cd "$ROOT"

LAZY=0
if [ "$1" = "--lazy" ]; then
  LAZY=1
else
  EXE=${1:?usage: tools/build.sh --lazy | /path/to/Mewgenics.exe}
  WANT=4127cd6a792ae528bca6f65a8873dd61789591937d87656c2b586a5e30eb77ea
  HAVE=$(sha256sum "$EXE" | cut -d' ' -f1)
  if [ "$HAVE" != "$WANT" ]; then
    echo "Mewgenics.exe SHA-256 $HAVE"
    echo "this AOT port was made for $WANT (Steam build 1.1.21239)."
    [ -n "$FORCE" ] || { echo "other builds will most likely not work in AOT mode; use --lazy or set FORCE=1 to try anyway"; exit 1; }
  fi
fi

SDK=${ANDROID_SDK:-/sdk}
[ -d "$SDK/ndk/27.3.13750724" ] || { echo "ANDROID_SDK ($SDK) has no ndk/27.3.13750724"; exit 1; }

echo "== third-party sources"; sh tools/fetch_deps.sh

if [ "$LAZY" = "1" ]; then
  echo "== build clean-room Cranelift ARM64 JIT (libmewjit.a)"
  (cd jit && cargo build --release --target aarch64-linux-android)   # incremental: a no-op when nothing changed
  echo "== native libraries (arm64 Lazy JIT)"
  mkdir -p work
  W64_LAZY_JIT=1 sh tools/build_android_so.sh > work/android_lazy_build.log 2>&1 \
    || { tail -30 work/android_lazy_build.log; exit 1; }
else
  echo "== function catalog"; mkdir -p ref work gen; cp "$EXE" ref/Mewgenics.exe
  python3 tools/pdata_catalog.py ref/Mewgenics.exe work/funcs.txt
  echo "== lift x86-64 -> C (a few minutes)"; sh tools/regen.sh
  echo "== native libraries (arm64 AOT, ~30-60 minutes the first time)"
  W64_LAZY_JIT=0 sh tools/build_android_so.sh "$ROOT/gen" > work/android_build.log 2>&1 \
    || { tail -30 work/android_build.log; exit 1; }
fi

echo "== APK"
export MEW_LAZY_JIT=$LAZY
echo "sdk.dir=$SDK" > android/local.properties
(cd android && sh ./gradlew --no-daemon --stacktrace assembleRelease)
VER=$(grep -o 'versionName = "[^"]*"' android/app/build.gradle.kts | cut -d'"' -f2)
mkdir -p out
if [ "$LAZY" = "1" ]; then
  OUT="out/Mewgenics-Android-Lazy-$VER.apk"
else
  OUT="out/Mewgenics-Android-AOT-$VER.apk"
fi
cp android/app/build/outputs/apk/release/app-release.apk "$OUT"
ls -lh "$OUT"
echo "done. Install with: adb install -r $OUT"
