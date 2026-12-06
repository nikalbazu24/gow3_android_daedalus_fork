import importlib.util
import re
import tempfile
import unittest
import xml.etree.ElementTree as ET
import zipfile
from pathlib import Path
from unittest.mock import patch

ROOT=Path(__file__).resolve().parents[1]
SPEC=importlib.util.spec_from_file_location('stage_independent',ROOT/'tools/thor/stage_independent.py')
STAGE=importlib.util.module_from_spec(SPEC);SPEC.loader.exec_module(STAGE)

class ThorIndependentTest(unittest.TestCase):
    def test_all_spanish_resources_and_format_arguments(self):
        res=ROOT/'android-launcher/app/src/main/res'
        for filename in ('strings.xml','thor_strings.xml','thor_states.xml','thor_stability.xml'):
            a={x.get('name'):''.join(x.itertext()) for x in ET.parse(res/'values'/filename).getroot()
               if x.get('translatable') != 'false'}
            b={x.get('name'):''.join(x.itertext()) for x in ET.parse(res/'values-es'/filename).getroot()}
            self.assertEqual(a.keys(),b.keys())
            for key,value in a.items():
                self.assertEqual(sorted(re.findall(r'%\d+\$[sdf]',value)),sorted(re.findall(r'%\d+\$[sdf]',b[key])),key)
    def test_java_spanish_covers_existing_dictionary(self):
        source=(ROOT/'android-launcher/app/src/main/java/ro/cobrabm/fexdroid/UiText.java').read_text()
        keys=lambda prefix:set(re.findall(prefix+r'.put\("((?:[^"\\]|\\.)*)"',source))
        self.assertFalse(keys('PT')-keys('ES'))
    def test_package_name_does_not_control_capabilities(self):
        for source in (ROOT/'android-launcher/app/src/main/java').rglob('*'):
            if source.suffix in ('.java','.kt') and source.name!='RuntimeInstaller.java':
                self.assertNotIn('com.gow3.android.bionic.ub2',source.read_text(),str(source))
    def test_native_drift_is_rejected(self):
        import hashlib
        with tempfile.TemporaryDirectory() as td:
            base=Path(td)/'base.apk';candidate=Path(td)/'test.apk'
            def write(path,lib,dex):
                with zipfile.ZipFile(path,'w') as z:
                    z.writestr('lib/arm64-v8a/libgow3gpu.so',lib)
                    z.writestr('classes.dex',dex)
                    for prefix in ('runtime','runtime.mali'):
                        z.writestr('assets/'+prefix+'.payload',b'fixed-runtime')
                        z.writestr('assets/'+prefix+'.sha256',hashlib.sha256(b'fixed-runtime').hexdigest())
            write(base,b'original',b'old-launcher');write(candidate,b'original',b'thor')
            with patch.object(STAGE,'BASE_SHA256',hashlib.sha256(base.read_bytes()).hexdigest()):
                STAGE.verify(base,candidate)
                write(candidate,b'changed',b'thor')
                with self.assertRaisesRegex(ValueError,'Native/static bytes changed'): STAGE.verify(base,candidate)
    def test_wrong_official_apk_rejected(self):
        with tempfile.TemporaryDirectory() as td:
            path=Path(td)/'wrong.apk';path.write_bytes(b'invalid')
            with self.assertRaisesRegex(ValueError,'hash mismatch'): STAGE.pinned(path)
    def test_existing_jni_is_verified_and_not_duplicated(self):
        import hashlib
        with tempfile.TemporaryDirectory() as td:
            root=Path(td);base=root/'base.apk'
            name='lib/arm64-v8a/libfxio.so'
            with zipfile.ZipFile(base,'w') as z: z.writestr(name,b'verified bridge')
            existing=root/'tools/android/bridges/arm64-v8a/libfxio.so'
            existing.parent.mkdir(parents=True);existing.write_bytes(b'verified bridge')
            with patch.object(STAGE,'BASE_SHA256',hashlib.sha256(base.read_bytes()).hexdigest()):
                STAGE.stage(base,root)
                self.assertFalse((root/'out/bionic/apk-jni/arm64-v8a/libfxio.so').exists())
                existing.write_bytes(b'wrong bridge')
                with self.assertRaisesRegex(ValueError,'Source JNI differs'): STAGE.stage(base,root)

if __name__=='__main__': unittest.main()
