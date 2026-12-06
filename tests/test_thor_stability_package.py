"""Only the pinned GPU may differ; fixture bytes are synthetic, not game data."""
import hashlib
import importlib.util
import io
from pathlib import Path
import sys
import tarfile
import tempfile
import unittest
from unittest.mock import patch
import zipfile

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT/'tools/thor'))
import stage_independent as BASE
import stage_stability as STAGE


def payload(files):
    output = io.BytesIO()
    with tarfile.open(fileobj=output, mode='w:gz') as target:
        for name, data in files.items():
            item = tarfile.TarInfo(name)
            item.mode = 0o755
            item.size = len(data)
            target.addfile(item, io.BytesIO(data))
    return output.getvalue()


class StabilityPackageTest(unittest.TestCase):
    def setUp(self):
        self.gpu = b'\x7fELFTHOR_COMMAND_COPY mode=synthetic'
        self.files = {STAGE.GPU: b'original GPU', 'gow3port/run-bionic.sh': b'original runner',
                      'gow3port/arm64/lib/libgow3cpu.so': b'original AOT CPU'}
        self.original = payload(self.files)
        self.modified = STAGE.replace_gpu(self.original, self.gpu)
        self.receipt = {'gpu_sha256': STAGE.sha(self.gpu), 'payload_sha256': STAGE.sha(self.modified)}

    def test_only_pinned_gpu_changes_with_metadata_preserved(self):
        STAGE.verify_payload(self.original, self.modified, self.receipt['gpu_sha256'])
        self.assertEqual(self.modified, STAGE.replace_gpu(self.original, self.gpu))
        with self.assertRaisesRegex(ValueError, 'GPU digest mismatch'):
            STAGE.verify_payload(self.original, self.modified, '0'*64)

    def test_runner_and_aot_cpu_mutations_rejected(self):
        for name in self.files.keys() - {STAGE.GPU}:
            changed = dict(self.files, **{STAGE.GPU: self.gpu, name: b'changed'})
            with self.assertRaisesRegex(ValueError, 'Runtime metadata changed|Unapproved runtime change'):
                STAGE.verify_payload(self.original, payload(changed), self.receipt['gpu_sha256'])

    def test_unsafe_and_duplicate_tar_entries_rejected(self):
        for kind in ('duplicate', 'traversal', 'symlink'):
            output = io.BytesIO()
            with tarfile.open(fileobj=output, mode='w:gz') as target:
                item = tarfile.TarInfo('../outside' if kind == 'traversal' else 'file')
                if kind == 'symlink':
                    item.type, item.linkname = tarfile.SYMTYPE, 'outside'
                target.addfile(item)
                if kind == 'duplicate':
                    target.addfile(item)
            with self.assertRaisesRegex(ValueError, 'Unsafe runtime member|Duplicate runtime member'):
                STAGE.replace_gpu(output.getvalue(), self.gpu)

    def test_apk_contract_rejects_unrelated_jni_change_and_bad_checksum(self):
        def write(path, runtime, dex, lib=b'fixed JNI', checksum=None):
            with zipfile.ZipFile(path, 'w') as apk:
                apk.writestr(STAGE.PAYLOAD, runtime)
                apk.writestr(STAGE.CHECKSUM, checksum or STAGE.sha(runtime))
                apk.writestr('lib/arm64-v8a/libfxio.so', lib)
                apk.writestr('assets/runtime.mali.payload', b'fixed Mali')
                apk.writestr('classes.dex', dex)
        with tempfile.TemporaryDirectory() as directory:
            base, candidate = Path(directory)/'original.apk', Path(directory)/'candidate.apk'
            write(base, self.original, b'old launcher')
            with patch.object(BASE, 'BASE_SHA256', STAGE.sha(base.read_bytes())):
                write(candidate, self.modified, b'Thor launcher')
                STAGE.verify(base, candidate, self.receipt)
                write(candidate, self.modified, b'Thor launcher', lib=b'modified JNI')
                with self.assertRaisesRegex(ValueError, 'Native/static bytes changed'):
                    STAGE.verify(base, candidate, self.receipt)
                write(candidate, self.modified, b'Thor launcher', checksum='0'*64)
                with self.assertRaisesRegex(ValueError, 'Runtime checksum mismatch'):
                    STAGE.verify(base, candidate, self.receipt)


if __name__ == '__main__':
    unittest.main()
