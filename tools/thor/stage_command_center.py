#!/usr/bin/env python3
"""Stage the exact released native runtime for the rebuilt Command Center launcher."""
import argparse
import hashlib
from pathlib import Path, PurePosixPath
import zipfile
from thor_preflight import BASE, PAYLOAD, HASH, digest, modify_payload, require

JNI = ("libbbrecomp.so", "libgow3present.so", "libgow3present_mali.so")

def pinned(base):
    with base.open("rb") as f:
        require(hashlib.file_digest(f, "sha256").hexdigest() == BASE, "wrong official APK")

def stage(base, root):
    pinned(base)
    assets = root / "out/android-release/assets"
    jni = root / "out/bionic/apk-jni/arm64-v8a"
    jni.mkdir(parents=True, exist_ok=True)
    source_assets = root / "android-launcher/app/src/main/assets"
    with zipfile.ZipFile(base) as z:
        for name in z.namelist():
            if name.endswith("/") or not name.startswith("assets/") or name.startswith("assets/dexopt/"):
                continue
            relative = PurePosixPath(name).relative_to("assets")
            require(".." not in relative.parts and not relative.is_absolute(), "unsafe asset")
            content = z.read(name)
            if name in (PAYLOAD, HASH):
                continue
            existing = source_assets.joinpath(*relative.parts)
            if existing.is_file():
                require(existing.read_bytes() == content, "static source asset differs: " + name)
            else:
                dest = assets.joinpath(*relative.parts)
                dest.parent.mkdir(parents=True, exist_ok=True)
                dest.write_bytes(content)
        payload = z.read(PAYLOAD)
        require(digest(payload) == z.read(HASH).decode().strip(), "base runtime checksum")
        changed = modify_payload(payload)
        (assets / "runtime.payload").write_bytes(changed)
        (assets / "runtime.sha256").write_text(digest(changed) + "\n")
        for name in JNI:
            (jni / name).write_bytes(z.read("lib/arm64-v8a/" + name))
    print("Staged native payloads from exact official 3.0.0; Snapdragon prewarm experiment only")

def verify(base, apk):
    pinned(base)
    with zipfile.ZipFile(base) as a, zipfile.ZipFile(apk) as b:
        require(b.testzip() is None, "APK CRC failure")
        require(len(b.namelist()) == len(set(b.namelist())), "duplicate APK entries")
        def relevant(z):
            return {n for n in z.namelist() if not n.endswith("/") and n.startswith(("assets/", "lib/")) and not n.startswith("assets/dexopt/")}
        require(relevant(a) == relevant(b), "native/static asset membership differs: " + str(relevant(a) ^ relevant(b)))
        for name in relevant(a) - {PAYLOAD, HASH}:
            require(a.read(name) == b.read(name), "unexpected native/static change: " + name)
        expected = modify_payload(a.read(PAYLOAD))
        require(expected == b.read(PAYLOAD), "unexpected Snapdragon payload")
        require(digest(expected) == b.read(HASH).decode().strip(), "runtime checksum")
        require(a.read("classes.dex") != b.read("classes.dex"), "launcher unchanged")
    print("Verified rebuilt launcher, exact native libraries, exact Mali payload, exact static assets, and only the approved Snapdragon runner change")

if __name__ == "__main__":
    p = argparse.ArgumentParser()
    p.add_argument("mode", choices=("stage", "verify"))
    p.add_argument("base", type=Path)
    p.add_argument("target", type=Path)
    a = p.parse_args()
    if a.mode == "stage":
        stage(a.base, a.target)
    else:
        verify(a.base, a.target)
