#!/bin/sh
# The Android app's own arithmetic, tested on a computer with any JDK: no SDK, phone or game needed.
set -e
app="$(cd "$(dirname "$0")/../../../wiicompiled/android/app/src" && pwd)"
out="$(mktemp -d)"
trap 'rm -r "$out"' EXIT
src="$app/main/java/com/wiicompiled/spm"
javac -Xlint:all -d "$out" "$src/PadModel.java" "$src/TouchLayout.java" "$src/TouchStick.java" "$src/StickArea.java" \
    "$src/TouchSettings.java" "$src/ShakeSense.java" "$src/ConfigToml.java" \
    "$src/PadTilt.java" \
    "$app"/test/java/com/wiicompiled/spm/*.java
java -cp "$out" com.wiicompiled.spm.PadModelTest
java -cp "$out" com.wiicompiled.spm.ConfigTomlTest
java -cp "$out" com.wiicompiled.spm.PadTiltTest
