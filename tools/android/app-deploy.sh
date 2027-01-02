#!/bin/bash
# Build the standalone Android app (APK) from `pipeline.py build` and install it with adb.
# Usage: app-deploy.sh [--no-build]
#   Needs JAVA_HOME (JDK 17), ANDROID_HOME (SDK) and ANDROID_NDK_ROOT; ADB_SERIAL picks a device.
#   APP_ARCH=armv82-a uses the --arch armv8.2-a build. NO_INSTALL=1 only copies the APK to dist/.
#   TEST=1 makes it a second app, "Super Paper Mario (test)", that installs beside the real one with its own files.
#   TRAINER=1 makes it the PGO recording app, "Super Paper Mario (Trainer)" (id .trainer, version -trainer).
set -e
ROOT="$(cd "$(dirname "$0")/../.." && pwd)"; APP=$ROOT/wiicompiled/android; ID=com.wiicompiled.spm${TEST:+.test}
[ -n "$TRAINER" ] && ID=com.wiicompiled.spm.trainer
ADB=(adb ${ADB_SERIAL:+-s "$ADB_SERIAL"})
APK=$APP/app/build/outputs/apk/release/app-release.apk
LOG=$ROOT/build-logs/android/app-deploy.log; mkdir -p "$(dirname "$LOG")"; : > "$LOG"
if [ "$1" != "--no-build" ]; then
  mkdir -p "$APP/native/jniLibs/arm64-v8a" "$APP/native/assets/runtime"
  "$ANDROID_NDK_ROOT"/toolchains/llvm/prebuilt/*/bin/llvm-strip --strip-unneeded -o "$APP/native/jniLibs/arm64-v8a/libmain.so" \
    "$ROOT/wiicompiled/native-build/android-app${APP_ARCH:+-$APP_ARCH}/libmain.so"
  # libmain.so can link a shared libpng: aurora's extern builds png_shared when
  # BUILD_SHARED_LIBS is not defined at its configure, and PNG_SHARED stays
  # cached ON in the reused build tree. Android only loads what the APK
  # bundles, and this folder is the APK's whole native library set, so a
  # shared libpng that libmain NEEDs has to be bundled beside it, or the app
  # dies at launch with an SDL dlopen error. Static configures link
  # libpng16.a instead; then there is nothing to bundle (and no stale copy
  # may ride along).
  PNG_SO="$ROOT/wiicompiled/native-build/android-app${APP_ARCH:+-$APP_ARCH}/_deps/png-build/libpng16.so"
  if [ -f "$PNG_SO" ]; then
    "$ANDROID_NDK_ROOT"/toolchains/llvm/prebuilt/*/bin/llvm-strip --strip-unneeded -o "$APP/native/jniLibs/arm64-v8a/libpng16.so" "$PNG_SO"
  else
    rm -f "$APP/native/jniLibs/arm64-v8a/libpng16.so"
  fi
  # Guard: every library libmain.so NEEDs must be bundled here or be an
  # Android system library, or the phone hits the same dlopen failure.
  NEEDED=$("$ANDROID_NDK_ROOT"/toolchains/llvm/prebuilt/*/bin/llvm-readelf -d "$APP/native/jniLibs/arm64-v8a/libmain.so" | sed -n 's/.*Shared library: \[\(.*\)\].*/\1/p')
  for lib in $NEEDED; do
    case "$lib" in
      libandroid.so|liblog.so|libdl.so|libz.so|libm.so|libc.so|libOpenSLES.so|libGLESv1_CM.so|libGLESv2.so|libGLESv3.so|libatomic.so) ;;
      *) [ -f "$APP/native/jniLibs/arm64-v8a/$lib" ] || { echo "app-deploy: libmain.so NEEDs $lib, which is not bundled in jniLibs" >&2; exit 1; } ;;
    esac
  done
  rsync -a --delete "$ROOT/out/android/system/spm-r8pe01/" "$APP/native/assets/runtime/"
  (cd "$APP" && ./gradlew assembleRelease -q ${TEST:+-PtestBuild} ${TRAINER:+-PtrainerBuild} >>"$LOG" 2>&1) || { grep -iE "error|what went wrong" -A3 "$LOG" | head -12; exit 1; }
  echo "APK $(du -h "$APK" | cut -f1)"
fi
if [ -n "$NO_INSTALL" ]; then
  mkdir -p "$ROOT/dist"; OUT="$ROOT/dist/spm-standalone${APP_ARCH:+-$APP_ARCH}${TEST:+-test}${TRAINER:+-trainer}.apk"
  cp "$APK" "$OUT"; echo "PASS app-package: $OUT"; exit 0
fi
"${ADB[@]}" install -r "$APK" >>"$LOG" 2>&1 || { tail -3 "$LOG"; exit 1; }
"${ADB[@]}" shell am start -n $ID/com.wiicompiled.spm.LauncherActivity >>"$LOG" 2>&1
echo "PASS app-deploy: installed and started $ID (log $LOG)"
