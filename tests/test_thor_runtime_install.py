"""Exercise the production Java installer with both exact official APK payloads.

Requires THOR_BASE_APK, verified against the pinned official APK hash. Android API
stubs provide assets/driver selection/logging; only /system/bin/tar is mapped to
host tar. Native ARM64 code is not executed on the host.
"""
import hashlib
import json
import os
import shutil
import subprocess
import tempfile
import unittest
import zipfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
APK_SHA256 = '69d5bbcbdc41663a98ecfb5cc0dc081742f1a26263fad6692ce0a51d666bea2a'

SOURCES = {
    'android/content/res/AssetManager.java': '''package android.content.res;
import java.io.*;
public class AssetManager {
 private final File root;
 public AssetManager(File root) { this.root=root; }
 public InputStream open(String name) throws IOException { return new FileInputStream(new File(root,name)); }
}''',
    'android/content/Context.java': '''package android.content;
import android.content.res.AssetManager;
public class Context {
 private final AssetManager assets;
 public Context(AssetManager assets) { this.assets=assets; }
 public AssetManager getAssets() { return assets; }
}''',
    'android/util/Log.java': '''package android.util;
public class Log { public static int i(String tag,String message) { return 0; } }''',
    'ro/cobrabm/fexdroid/GpuDriverManager.java': '''package ro.cobrabm.fexdroid;
public class GpuDriverManager {
 public static boolean mali;
 public static boolean useMaliRuntime(android.content.Context context) { return mali; }
}''',
    'TestOfficialInstall.java': '''import java.io.*;
import java.nio.file.*;
import java.lang.reflect.*;
import android.content.Context;
import android.content.res.AssetManager;
import ro.cobrabm.fexdroid.RuntimeInstaller;
import ro.cobrabm.fexdroid.GpuDriverManager;
public class TestOfficialInstall {
 private static void rejected(Method validate,File files,boolean mali,String digest,String reason) throws Exception {
  try { validate.invoke(null,files,mali,digest); throw new AssertionError("Accepted invalid runtime: "+reason); }
  catch (InvocationTargetException error) {
   assert error.getCause() instanceof IllegalStateException : error.getCause();
  }
 }
 public static void main(String[] args) throws Exception {
  File files=new File(args[0]); files.mkdirs();
  File assets=new File(args[1]); Context context=new Context(new AssetManager(assets));
  boolean mali=GpuDriverManager.mali=Boolean.parseBoolean(args[2]);
  String asset=mali ? "runtime.mali" : "runtime";
  String digest=Files.readString(new File(assets,asset+".sha256").toPath()).trim();
  Path ini=files.toPath().resolve("gow3port/gow3.ini");
  Path save=files.toPath().resolve("gow3port/user/savedata/fixture/save.bin");
  Files.createDirectories(save.getParent());
  Files.writeString(ini,"engine_fps=60\\ncustom_setting=keep\\n");
  Files.writeString(save,"keep-save-byte-for-byte");
  if (args.length>3) {
   Context original=new Context(new AssetManager(new File(args[3])));
   assert RuntimeInstaller.ensure(original,files,s -> {});
   assert Files.readString(save).equals("keep-save-byte-for-byte");
  }
  // This reproduces alpha01's exact failure before any game path is consulted.
  assert RuntimeInstaller.ensure(context,files,s -> System.out.println(s));
  assert Files.readString(save).equals("keep-save-byte-for-byte");
  assert Files.readString(ini).contains("custom_setting=keep");
  assert Files.readString(ini).contains("render_resolution=720p");
  Path probe=files.toPath().resolve("gow3port/arm64/bin/gow3-probe");
  Path runner=files.toPath().resolve("gow3port/run-bionic.sh");
  assert probe.toFile().canExecute();
  assert !files.toPath().resolve("gow3port/arm64/bin/gow3-aot-host-check").toFile().exists();
  assert Files.readString(runner).contains("\\\"$probe\\\" --aot-host-check");
  assert !RuntimeInstaller.ensure(context,files,s -> {});
  Method validate=RuntimeInstaller.class.getDeclaredMethod("validateRuntime",File.class,boolean.class,String.class);
  validate.setAccessible(true);
  // Unknown contracts must still require the standalone helper, not silently fall back.
  rejected(validate,files,mali,"0".repeat(64),"unknown payload");
  rejected(validate,files,!mali,digest,"wrong GPU identity");
  assert probe.toFile().setExecutable(false,false);
  rejected(validate,files,mali,digest,"non-executable probe");
  assert probe.toFile().setExecutable(true,false);
  // A matching marker cannot hide a modified host-check provider or its runner.
  Path[] protectedFiles=args.length>3 ? new Path[]{runner,probe,
    files.toPath().resolve("gow3port/arm64/lib/libgow3gpu.so")} : new Path[]{runner,probe};
  for (Path changed:protectedFiles) {
   Files.write(changed,new byte[]{1},StandardOpenOption.APPEND);
   rejected(validate,files,mali,digest,"modified "+changed.getFileName());
   assert RuntimeInstaller.ensure(context,files,s -> {});
   assert Files.readString(save).equals("keep-save-byte-for-byte");
   assert Files.readString(ini).contains("custom_setting=keep");
  }
  Path cpu=files.toPath().resolve("gow3port/arm64/lib/libbbcpu.so");
  Files.delete(cpu);
  rejected(validate,files,mali,digest,"missing AOT CPU library");
  assert RuntimeInstaller.ensure(context,files,s -> {});
  // A broken replacement asset must not replace the current runtime or save.
  Files.delete(files.toPath().resolve(".runtime.sha256"));
  Files.write(new File(assets,asset+".payload").toPath(),new byte[]{1},StandardOpenOption.APPEND);
  boolean checksumRejected=false;
  try { RuntimeInstaller.ensure(context,files,s -> {}); }
  catch (IllegalStateException error) { checksumRejected=error.getMessage().contains("checksum mismatch"); }
  assert checksumRejected;
  assert probe.toFile().canExecute();
  assert Files.readString(save).equals("keep-save-byte-for-byte");
  assert Files.readString(ini).contains("custom_setting=keep");
  assert !files.toPath().resolve(".runtime-staging-"+digest).toFile().exists();
  System.out.println("PASS: official "+asset+" first install, repeat, strict host-check contract, repair and save preservation");
 }
}''',
}


class OfficialRuntimeInstallTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.java = shutil.which('java')
        cls.tar = shutil.which('tar')
        if not cls.java or not cls.tar:
            raise RuntimeError('A host JDK and tar are required')
        cls.apk = Path(os.environ['THOR_BASE_APK'])
        with cls.apk.open('rb') as source:
            if hashlib.file_digest(source, 'sha256').hexdigest() != APK_SHA256:
                raise RuntimeError('Official APK hash mismatch')

    def exercise(self, mali, candidate=None):
        with tempfile.TemporaryDirectory() as directory:
            work = Path(directory)
            assets = work / 'assets'
            assets.mkdir()
            asset = 'runtime.mali' if mali else 'runtime'
            with zipfile.ZipFile(self.apk) as apk:
                for suffix in ('.sha256', '.payload'):
                    with apk.open('assets/'+asset+suffix) as source, (assets/(asset+suffix)).open('wb') as target:
                        shutil.copyfileobj(source, target)
            upgrade_args = []
            if candidate is not None:
                receipt = json.loads((ROOT/'tools/thor/stability-runtime.json').read_text())
                data = candidate.read_bytes()
                self.assertEqual(hashlib.sha256(data).hexdigest(), receipt['payload_sha256'])
                original_assets = work/'original-assets'
                shutil.copytree(assets, original_assets)
                (assets/'runtime.payload').write_bytes(data)
                (assets/'runtime.sha256').write_text(receipt['payload_sha256']+'\n')
                upgrade_args = [str(original_assets)]
            sources = dict(SOURCES)
            installer = ROOT / 'android-launcher/app/src/main/java/ro/cobrabm/fexdroid/RuntimeInstaller.java'
            sources['ro/cobrabm/fexdroid/RuntimeInstaller.java'] = installer.read_text().replace(
                '"/system/bin/tar"', json.dumps(self.tar))
            for name, content in sources.items():
                path = work / name
                path.parent.mkdir(parents=True, exist_ok=True)
                path.write_text(content)
            classes = work / 'classes'
            compile_result = subprocess.run([self.java, '-m', 'jdk.compiler/com.sun.tools.javac.Main',
                '-encoding', 'UTF-8', '-d', str(classes), *[str(work/n) for n in sources]],
                capture_output=True, text=True, timeout=60)
            self.assertEqual(compile_result.returncode, 0, compile_result.stderr)
            result = subprocess.run([self.java, '-ea', '-cp', str(classes), 'TestOfficialInstall',
                str(work/'files'), str(assets), str(mali).lower(), *upgrade_args], capture_output=True, text=True, timeout=180)
            self.assertEqual(result.returncode, 0, result.stdout+result.stderr)
            print(result.stdout.strip())

    def test_official_snapdragon_installs_and_repairs_safely(self):
        self.exercise(False)

    def test_official_mali_installs_and_repairs_safely(self):
        self.exercise(True)

    @unittest.skipUnless(os.environ.get('THOR_STABILITY_PAYLOAD'), 'candidate payload only in stability packaging job')
    def test_pinned_candidate_updates_original_and_preserves_saves(self):
        self.exercise(False, Path(os.environ['THOR_STABILITY_PAYLOAD']))


if __name__ == '__main__':
    unittest.main()
