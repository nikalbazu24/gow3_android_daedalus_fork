#!/usr/bin/env python3
"""Thor 0.4 recovery: preserve every native/static byte of official 3.0.0.

No render/prewarm experiments. The original runtime identity records component
provenance, not the APK applicationId; it must remain hash-verifiable.
"""
import argparse
import hashlib
from pathlib import Path, PurePosixPath
import zipfile

BASE_SHA256 = '69d5bbcbdc41663a98ecfb5cc0dc081742f1a26263fad6692ce0a51d666bea2a'

def require(condition, message):
    if not condition:
        raise ValueError(message)

def pinned(path):
    with path.open('rb') as source:
        require(hashlib.file_digest(source, 'sha256').hexdigest() == BASE_SHA256, 'Official APK hash mismatch')

def members(archive):
    require(len(archive.namelist()) == len(set(archive.namelist())), 'Duplicate APK entries')
    return {n for n in archive.namelist() if not n.endswith('/') and n.startswith(('assets/', 'lib/'))
            and not n.startswith('assets/dexopt/')}

def stage(base, root):
    pinned(base)
    with zipfile.ZipFile(base) as archive:
        for name in sorted(members(archive)):
            path = PurePosixPath(name)
            require('..' not in path.parts and not path.is_absolute(), 'Unsafe archive path')
            if name.startswith('assets/'):
                relative = path.relative_to('assets')
                source = root / 'android-launcher/app/src/main/assets' / relative
                if source.is_file():
                    require(source.read_bytes() == archive.read(name), 'Source asset differs: '+name)
                    continue
                dest = root / 'out/android-release/assets' / relative
            else:
                require(path.parts[1] == 'arm64-v8a', 'Unexpected native ABI')
                existing = root / 'tools/android/bridges' / path.relative_to('lib')
                if existing.is_file():
                    require(existing.read_bytes() == archive.read(name), 'Source JNI differs: '+name)
                    continue
                dest = root / 'out/bionic/apk-jni' / path.relative_to('lib')
            dest.parent.mkdir(parents=True, exist_ok=True)
            dest.write_bytes(archive.read(name))
    print('Staged exact official native runtime; no Thor GPU or prewarm patch')

def verify(base, apk):
    pinned(base)
    with zipfile.ZipFile(base) as original, zipfile.ZipFile(apk) as candidate:
        require(candidate.testzip() is None, 'APK CRC error')
        require(members(original) == members(candidate), 'Runtime/static membership changed')
        for name in members(original):
            require(original.read(name) == candidate.read(name), 'Native/static bytes changed: '+name)
        for prefix in ('runtime', 'runtime.mali'):
            payload = candidate.read('assets/'+prefix+'.payload')
            expected = candidate.read('assets/'+prefix+'.sha256').decode().strip()
            require(hashlib.sha256(payload).hexdigest() == expected, 'Runtime checksum mismatch')
        require(candidate.read('classes.dex') != original.read('classes.dex'), 'Launcher unchanged')
    print('PASS: byte-identical runtime, JNI, drivers, scripts, notices and static assets')

if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('mode', choices=['stage','verify'])
    parser.add_argument('base', type=Path)
    parser.add_argument('target', type=Path)
    args = parser.parse_args()
    (stage if args.mode == 'stage' else verify)(args.base,args.target)
