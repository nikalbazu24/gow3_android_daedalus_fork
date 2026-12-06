#!/usr/bin/env python3
"""Stage one pinned GPU experiment; preserve every other official runtime byte.

The original stage_independent validator remains strict and unchanged. This
separate contract permits exactly the Snapdragon GPU and its payload checksum.
"""
import argparse
import copy
import gzip
import hashlib
import io
import json
from pathlib import Path, PurePosixPath
import tarfile
import zipfile

from stage_independent import members, pinned, require, stage as stage_original

GPU = 'gow3port/arm64/lib/libgow3gpu.so'
PAYLOAD = 'assets/runtime.payload'
CHECKSUM = 'assets/runtime.sha256'
RECEIPT = Path(__file__).with_name('stability-runtime.json')


def sha(data):
    return hashlib.sha256(data).hexdigest()


def entries(archive):
    result = {}
    for member in archive.getmembers():
        path = PurePosixPath(member.name)
        require(not path.is_absolute() and '..' not in path.parts and
                (member.isfile() or member.isdir()), 'Unsafe runtime member')
        require(member.name not in result, 'Duplicate runtime member')
        result[member.name] = member
    return result


def metadata(member, gpu=False):
    fields = ('name', 'type', 'mode', 'uid', 'gid', 'uname', 'gname', 'mtime',
              'linkname', 'devmajor', 'devminor')
    return tuple(getattr(member, field) for field in fields) + (
        None if gpu else member.size, member.pax_headers)


def verify_payload(original, modified, gpu_digest):
    with tarfile.open(fileobj=io.BytesIO(original), mode='r:gz') as before, \
         tarfile.open(fileobj=io.BytesIO(modified), mode='r:gz') as after:
        old, new = entries(before), entries(after)
        require(old.keys() == new.keys(), 'Runtime membership changed')
        require(GPU in old and old[GPU].isfile(), 'Missing GPU library')
        for name, item in old.items():
            require(metadata(item, name == GPU) == metadata(new[name], name == GPU),
                    'Runtime metadata changed: '+name)
            if not item.isfile():
                continue
            data = after.extractfile(new[name]).read()
            if name == GPU:
                require(sha(data) == gpu_digest, 'GPU digest mismatch')
                require(data.startswith(b'\x7fELF') and b'THOR_COMMAND_COPY mode=' in data,
                        'Missing native command-copy marker')
            else:
                require(before.extractfile(item).read() == data,
                        'Unapproved runtime change: '+name)


def replace_gpu(payload, gpu):
    """Reproducible archive for a fixed Python/zlib toolchain; hash pinned below."""
    output = io.BytesIO()
    with tarfile.open(fileobj=io.BytesIO(payload), mode='r:gz') as source, \
         gzip.GzipFile(filename='', mode='wb', fileobj=output, mtime=0, compresslevel=9) as gz, \
         tarfile.open(fileobj=gz, mode='w', format=tarfile.PAX_FORMAT) as target:
        for name, member in entries(source).items():
            item = copy.copy(member)
            if name == GPU:
                item.size = len(gpu)
                target.addfile(item, io.BytesIO(gpu))
            else:
                target.addfile(item, source.extractfile(member) if member.isfile() else None)
    return output.getvalue()


def read_candidate(path, receipt):
    require(sha(path.read_bytes()) == receipt['artifact_sha256'], 'Native artifact hash mismatch')
    with zipfile.ZipFile(path) as artifact:
        require(len(artifact.namelist()) == len(set(artifact.namelist())), 'Duplicate native artifact entry')
        require(artifact.testzip() is None, 'Native artifact CRC error')
        require(artifact.read('commit.txt').decode().strip() == receipt['native_commit'],
                'Native source commit mismatch')
        require(artifact.read('upstream-source.txt').decode().strip() == receipt['upstream_source'],
                'Native upstream source mismatch')
        gpu = artifact.read('libgow3gpu.so')
    require(sha(gpu) == receipt['gpu_sha256'], 'GPU digest mismatch')
    return gpu


def stage(base, artifact, root, receipt):
    pinned(base)
    gpu = read_candidate(artifact, receipt)
    with zipfile.ZipFile(base) as apk:
        original = apk.read(PAYLOAD)
    payload = replace_gpu(original, gpu)
    verify_payload(original, payload, receipt['gpu_sha256'])
    require(sha(payload) == receipt['payload_sha256'],
            'Pinned payload hash mismatch: '+sha(payload))
    stage_original(base, root)
    output = root/'out/android-release/assets'
    (output/'runtime.payload').write_bytes(payload)
    (output/'runtime.sha256').write_text(receipt['payload_sha256']+'\n')
    print('PASS: pinned GPU candidate staged; all other native payload files retained')


def verify(base, apk, receipt):
    pinned(base)
    with zipfile.ZipFile(base) as original, zipfile.ZipFile(apk) as candidate:
        require(candidate.testzip() is None, 'APK CRC error')
        require(members(original) == members(candidate), 'Runtime/static membership changed')
        for name in members(original) - {PAYLOAD, CHECKSUM}:
            require(original.read(name) == candidate.read(name), 'Native/static bytes changed: '+name)
        payload = candidate.read(PAYLOAD)
        require(sha(payload) == receipt['payload_sha256'], 'Pinned payload hash mismatch')
        require(candidate.read(CHECKSUM).decode().strip() == receipt['payload_sha256'],
                'Runtime checksum mismatch')
        verify_payload(original.read(PAYLOAD), payload, receipt['gpu_sha256'])
        require(candidate.read('classes.dex') != original.read('classes.dex'), 'Launcher unchanged')
    print('PASS: sole native delta is the exact pinned Snapdragon GPU; CPU/AOT, Mali, JNI, drivers, scripts and notices unchanged')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('mode', choices=['stage', 'verify'])
    parser.add_argument('base', type=Path)
    parser.add_argument('target', type=Path, help='repository root for stage; APK for verify')
    parser.add_argument('--artifact', type=Path)
    args = parser.parse_args()
    receipt = json.loads(RECEIPT.read_text())
    require(receipt['schema'] == 1, 'Unknown stability receipt schema')
    if args.mode == 'stage':
        require(args.artifact is not None, 'Native artifact required')
        stage(args.base, args.artifact, args.target, receipt)
    else:
        verify(args.base, args.target, receipt)
