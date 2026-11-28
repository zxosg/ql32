"""Regenerate the device and board copies of ql32.inc from the root file.

Used as a PlatformIO pre-script (applies to every environment) and runnable
directly: `python3 tools/sync_ql32_inc.py [--check]`.
"""
import os
import shutil
import sys

try:
    Import("env")  # noqa: F821 (PlatformIO/SCons)
    root = env.subst("$PROJECT_DIR")  # noqa: F821
    check = False
except NameError:
    root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
    check = "--check" in sys.argv

COPIES = ("data/ql32.inc", "data/boards/ql32_tenstar_esp32s3/ql32.inc")


def sync(root, check):
    source = os.path.join(root, "ql32.inc")
    with open(source, "rb") as handle:
        expected = handle.read()
    stale = []
    for relative in COPIES:
        target = os.path.join(root, relative)
        current = None
        if os.path.exists(target):
            with open(target, "rb") as handle:
                current = handle.read()
        if current != expected:
            stale.append(relative)
            if not check:
                os.makedirs(os.path.dirname(target), exist_ok=True)
                shutil.copyfile(source, target)
    return stale


stale = sync(root, check)
if check and stale:
    print("stale copies of ql32.inc: " + ", ".join(stale))
    sys.exit(1)
