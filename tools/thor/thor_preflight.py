#!/usr/bin/env python3
"""Build a single-variable prewarm experiment from the verified official APK.
Preserves every native binary, the Mali payload, game patches and launcher.
The result is unsigned and must be aligned/signed with Android build tools.
"""
import copy
import gzip
import hashlib
import io
import re
import sys
import tarfile
import zipfile
from pathlib import Path

BASE = "69d5bbcbdc41663a98ecfb5cc0dc081742f1a26263fad6692ce0a51d666bea2a"
RUNNER = "9ed308fab70db2ad956e42c445ce3620922c150a6cc2b58eac693199483921a2"
PAYLOAD = "assets/runtime.payload"
HASH = "assets/runtime.sha256"
SCRIPT = "gow3port/run-bionic.sh"
GPU = "gow3port/arm64/lib/libgow3gpu.so"
ANCHOR = b"eval \"$launch_env\"\n"
INSERT = b'''# Thor 0.1: prepare known cached pipelines before gameplay, not concurrently.
export GOW3_BACKGROUND_WARMUP=0
# Use serial prewarm to avoid a six-worker startup burst.
export GOW3_PARALLEL_WARMUP=0
echo "THOR_PREWARM experiment=01 background=0 parallel=0"
'''

def digest(data):
    return hashlib.sha256(data).hexdigest()

def require(condition, message):
    if not condition:
        raise ValueError(message)

def modify_payload(original):
    with tarfile.open(fileobj=io.BytesIO(original), mode="r:gz") as src:
        entries = src.getmembers()
        names = [e.name for e in entries]
        require(len(names) == len(set(names)), "duplicate tar names")
        runner = src.extractfile(SCRIPT).read()
        require(digest(runner) == RUNNER, "unexpected runner")
        require(runner.count(ANCHOR) == 1, "unexpected launch anchor")
        gpu = src.extractfile(GPU).read()
        for flag in (b"GOW3_BACKGROUND_WARMUP\0", b"GOW3_PARALLEL_WARMUP\0"):
            require(flag in gpu, "renderer flag missing")
        patched = runner.replace(ANCHOR, ANCHOR + INSERT, 1)
        out = io.BytesIO()
        with gzip.GzipFile(fileobj=out, mode="wb", mtime=0) as compressed:
            with tarfile.open(fileobj=compressed, mode="w|", format=tarfile.PAX_FORMAT) as dst:
                for entry in entries:
                    new = copy.copy(entry)
                    if entry.name == SCRIPT:
                        new.size = len(patched)
                        dst.addfile(new, io.BytesIO(patched))
                    else:
                        dst.addfile(new, src.extractfile(entry) if entry.isfile() else None)
        result = out.getvalue()
    with tarfile.open(fileobj=io.BytesIO(original), mode="r:gz") as a, tarfile.open(fileobj=io.BytesIO(result), mode="r:gz") as b:
        require(a.getnames() == b.getnames(), "tar member list changed")
        for old, new in zip(a.getmembers(), b.getmembers()):
            require((old.name, old.type, old.mode, old.linkname, old.uid, old.gid) ==
                    (new.name, new.type, new.mode, new.linkname, new.uid, new.gid), "tar metadata changed")
            if old.isfile():
                before, after = a.extractfile(old).read(), b.extractfile(new).read()
                require(after == (patched if old.name == SCRIPT else before),
                        "unexpected runtime change: " + old.name)
    return result

def signature(name):
    return bool(re.fullmatch(r"META-INF/(?:MANIFEST\.MF|[^/]+\.(?:SF|RSA|DSA|EC))", name, re.I))

def build(source, target):
    require(digest(source.read_bytes()) == BASE, "official APK SHA-256 mismatch")
    with zipfile.ZipFile(source) as src:
        entries = src.infolist()
        require(len({e.filename for e in entries}) == len(entries), "duplicate APK names")
        old = src.read(PAYLOAD)
        require(src.read(HASH).decode().strip() == digest(old), "runtime checksum mismatch")
        new = modify_payload(old)
        replacements = {PAYLOAD: new, HASH: (digest(new) + "\n").encode()}
        with zipfile.ZipFile(target, "w", allowZip64=True) as dst:
            for entry in entries:
                if signature(entry.filename):
                    continue
                info = copy.copy(entry)
                info.extra = b""  # alignment is recreated by zipalign
                data = replacements.get(entry.filename)
                if data is None:
                    data = src.read(entry)
                dst.writestr(info, data)
        with zipfile.ZipFile(target) as dst:
            require(dst.testzip() is None, "ZIP CRC verification failed")
            require(set(dst.namelist()) == {e.filename for e in entries if not signature(e.filename)}, "APK member list changed")
            for name in dst.namelist():
                expected = replacements[name] if name in replacements else src.read(name)
                require(dst.read(name) == expected, "unexpected APK change: " + name)
    print("Verified: only Snapdragon launch policy and its payload checksum changed; native binaries preserved.")

if __name__ == "__main__":
    if len(sys.argv) != 3:
        raise SystemExit("usage: thor_preflight.py OFFICIAL.apk UNSIGNED.apk")
    build(Path(sys.argv[1]), Path(sys.argv[2]))
