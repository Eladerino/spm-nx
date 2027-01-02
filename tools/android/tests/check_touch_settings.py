#!/usr/bin/env python3
"""The app and the game keep one list of on-screen control settings: this fails when they differ."""
import pathlib
import re
import sys

ROOT = pathlib.Path(__file__).resolve().parents[3] / "wiicompiled"
native = (ROOT / "runtime/include/touch_settings.h").read_text()
java = (ROOT / "android/app/src/main/java/com/wiicompiled/spm/TouchSettings.java").read_text()

rows = re.findall(r'\{"(\w+)", (\d+), (\d+)\}', native)
keys = re.findall(r'"(\w+)"', re.search(r"KEY = \{(.*?)\};", java, re.S).group(1))
defaults = re.search(r"DEFAULT = \{(.*?)\};", java).group(1).split(", ")
steps = re.search(r"STEPS = \{(.*?)\};", java).group(1).split(", ")
same = rows == list(zip(keys, defaults, steps))

ids = [name.upper() for name in re.findall(r"^    k(?!Count)(\w+),", native, re.M)]
numbers = dict(re.findall(r"(\w+) = (\d+)", java.split("static final String[] KEY")[0]))
same &= len(ids) == len(rows) == int(numbers["COUNT"]) and [int(numbers[k.upper()]) for k in keys] == list(range(len(keys)))

asks = [re.sub(r"(?<!^)([A-Z])", r"_\1", n).upper() for n in
        re.search(r"enum class Request : int \{(.*?)\}", native).group(1).strip().split(", ")]
wanted = {"QUIT_TO_LAUNCHER": "QUIT", "RESTART_GAME": "RESTART"}
java_asks = re.findall(r"ASK_(\w+) = (\d+)", java)
same &= [(wanted.get(a, a), str(i)) for i, a in enumerate(asks)] == java_asks

print("touch settings:", "the same on both sides" if same else "DIFFER")
sys.exit(not same)
