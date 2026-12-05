#!/usr/bin/env python3
"""Integrate the pinned Thor renderer into the pinned Command Center APK."""
import argparse
import copy
import gzip
import io
import re
import subprocess
import tarfile
import tempfile
import zipfile
from pathlib import Path
from thor_preflight import GPU, PAYLOAD, HASH, digest, require, signature

MARKER = b"THOR_RENDER pp_clear="

def output(tool, *args):
    return subprocess.check_output([str(tool), *map(str, args)], text=True)

def abi(tool, old, new):
    def read(path):
        header = output(tool, "-h", path)
        require("AArch64" in header and "DYN " in header and "ELF64" in header,
                "not an ARM64 shared library: " + str(path))
        dynamic = output(tool, "-d", path)
        tags = {tag: re.findall(r"\(" + tag + r"\).*?\[(.*?)\]", dynamic)
                for tag in ("NEEDED", "SONAME", "RPATH", "RUNPATH")}
        exports, imports = set(), set()
        for line in output(tool, "--dyn-syms", "--wide", path).splitlines():
            fields = line.split()
            if len(fields) < 8 or not re.fullmatch(r"\d+:", fields[0]):
                continue
            _, _, _, kind, bind, vis, index, name = fields[:8]
            if not name or bind not in ("GLOBAL", "WEAK", "UNIQUE"):
                continue
            if index == "UND":
                if bind == "GLOBAL":
                    imports.add(name)
            elif vis in ("DEFAULT", "PROTECTED"):
                exports.add((name, kind, bind, vis))
        require(exports, "no dynamic exports: " + str(path))
        return tags, exports, imports
    a, b = read(old), read(new)
    require(a[0] == b[0], "dynamic dependency/SONAME/search path mismatch: " + str((a[0], b[0])))
    require(not a[1] - b[1], "missing or changed old exports: " + str(sorted(a[1] - b[1])))
    require(not b[2] - a[2], "new strong imports: " + str(sorted(b[2] - a[2])))
    print(f"ABI gate passed: {len(a[1])} original exported signatures preserved; no new strong imports")

def metadata(entry):
    return (entry.name, entry.type, entry.mode, entry.uid, entry.gid,
            entry.uname, entry.gname, entry.mtime, entry.linkname)

def change_payload(payload, replacement):
    require(MARKER in replacement, "missing Thor render marker")
    out = io.BytesIO()
    with tarfile.open(fileobj=io.BytesIO(payload), mode="r:gz") as src:
        entries = src.getmembers()
        names = [e.name for e in entries]
        require(len(names) == len(set(names)) and names.count(GPU) == 1, "bad tar membership")
        require(src.getmember(GPU).isfile(), "GPU member is not a regular file")
        require(src.extractfile(GPU).read() != replacement, "renderer unchanged")
        with gzip.GzipFile(fileobj=out, mode="wb", mtime=0) as gz:
            with tarfile.open(fileobj=gz, mode="w|", format=tarfile.PAX_FORMAT) as dst:
                for entry in entries:
                    item = copy.copy(entry)
                    if item.name == GPU:
                        item.pax_headers = dict(item.pax_headers)
                        item.pax_headers.pop("size", None)
                        item.size = len(replacement)
                        dst.addfile(item, io.BytesIO(replacement))
                    else:
                        dst.addfile(item, src.extractfile(entry) if entry.isfile() else None)
    result = out.getvalue()
    verify_payload(payload, result, replacement)
    return result

def verify_payload(old, new, replacement):
    with tarfile.open(fileobj=io.BytesIO(old), mode="r:gz") as a, \
         tarfile.open(fileobj=io.BytesIO(new), mode="r:gz") as b:
        require(a.getnames() == b.getnames(), "runtime member list changed")
        require(a.getnames().count(GPU) == 1, "GPU member not unique")
        for x, y in zip(a.getmembers(), b.getmembers()):
            require(metadata(x) == metadata(y), "runtime metadata changed: " + x.name)
            if x.isfile():
                expected = replacement if x.name == GPU else a.extractfile(x).read()
                require(b.extractfile(y).read() == expected, "unexpected runtime change: " + x.name)

def read_payload(z):
    p = z.read(PAYLOAD)
    require(z.read(HASH).decode().strip() == digest(p), "runtime SHA mismatch")
    return p

def verify(base, target, replacement):
    with zipfile.ZipFile(base) as a, zipfile.ZipFile(target) as b:
        for z in (a, b):
            require(len(z.namelist()) == len(set(z.namelist())), "duplicate ZIP entries")
            require(z.testzip() is None, "ZIP CRC failure")
        names = lambda z: {n for n in z.namelist() if not signature(n)}
        require(names(a) == names(b), "APK member list changed")
        for n in names(a) - {PAYLOAD, HASH}:
            require(a.read(n) == b.read(n), "unexpected APK change: " + n)
        verify_payload(read_payload(a), read_payload(b), replacement)
    print("APK verified: only Snapdragon GPU library and runtime checksum changed; launcher, Mali, runner and assets unchanged")

def build(base, target, replacement, tool):
    with zipfile.ZipFile(base) as a:
        require(len(a.namelist()) == len(set(a.namelist())), "duplicate baseline ZIP entries")
        old = read_payload(a)
        with tempfile.TemporaryDirectory() as d:
            old_lib, new_lib = Path(d)/"old.so", Path(d)/"new.so"
            with tarfile.open(fileobj=io.BytesIO(old), mode="r:gz") as t:
                old_lib.write_bytes(t.extractfile(GPU).read())
            new_lib.write_bytes(replacement)
            abi(tool, old_lib, new_lib)
        updated = change_payload(old, replacement)
        changes = {PAYLOAD: updated, HASH: (digest(updated) + "\n").encode()}
        with zipfile.ZipFile(target, "w", allowZip64=True) as b:
            for entry in a.infolist():
                if signature(entry.filename):
                    continue
                info = copy.copy(entry)
                info.extra = b""
                data = changes[entry.filename] if entry.filename in changes else a.read(entry)
                b.writestr(info, data)
    verify(base, target, replacement)

if __name__ == "__main__":
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("mode", choices=("build", "verify"))
    p.add_argument("baseline", type=Path)
    p.add_argument("target", type=Path)
    p.add_argument("renderer", type=Path)
    p.add_argument("--readelf", type=Path)
    a = p.parse_args()
    replacement = a.renderer.read_bytes()
    if a.mode == "build":
        require(a.readelf is not None, "--readelf required")
        build(a.baseline, a.target, replacement, a.readelf)
    else:
        verify(a.baseline, a.target, replacement)
