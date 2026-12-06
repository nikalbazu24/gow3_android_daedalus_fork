"""Run the real Java translator on a host JVM; UI and game preferences are independent."""
import shutil
import subprocess
import tempfile
import unittest
from pathlib import Path

ROOT=Path(__file__).resolve().parents[1]

class GameLanguageTests(unittest.TestCase):
    def test_spanish_default_and_independent_game_language(self):
        java=shutil.which('java')
        self.assertIsNotNone(java, 'A JDK is required for this regression test')
        sources={
            'com/gow3/android/BuildConfig.java': 'package com.gow3.android; public class BuildConfig { public static final boolean THOR_INDEPENDENT=true; }',
            'android/content/res/Resources.java': '''package android.content.res;
public class Resources {
 public static Resources getSystem(){return new Resources();}
 public Configuration getConfiguration(){return new Configuration();}
 public static class Configuration {public Locales getLocales(){return new Locales();}}
 public static class Locales {public java.util.Locale get(int i){return java.util.Locale.getDefault();}}
}''',
            'android/content/Context.java': '''package android.content;
public class Context {
 public static final int MODE_PRIVATE=0; final String language,game;
 public Context(String language,String game){this.language=language;this.game=game;}
 public SharedPreferences getSharedPreferences(String name,int mode){return new SharedPreferences(language,game);}
}''',
            'android/content/SharedPreferences.java': '''package android.content;
public class SharedPreferences {
 private final String language,game;
 public SharedPreferences(String language,String game){this.language=language;this.game=game;}
 public String getString(String key,String fallback){String value="game_language".equals(key)?game:language;return value==null?fallback:value;}
}''',
            'ro/cobrabm/fexdroid/LanguageTest.java': '''package ro.cobrabm.fexdroid;
import android.content.Context;
public class LanguageTest {
 public static void main(String[] args){
  java.util.Locale.setDefault(java.util.Locale.JAPANESE);
  Context es=new Context(null,null), en=new Context("en","20"), pt=new Context("pt","1");
  assert UiText.locale(es).getLanguage().equals("es");
  assert UiText.get(es,"Graphics settings").equals("Configuración gráfica");
  assert UiText.get(es,"GRAPHICS").equals("GRÁFICOS");
  assert UiText.get(es,"On · Left / Top").equals("Activado · Izquierda / Arriba");
  assert UiText.get(es,"Sharpness: 50%").equals("Nitidez: 50%");
  assert UiText.get(es,"720p").equals("720p");
  assert UiText.gameLanguage(es).equals("1");
  assert UiText.get(en,"Graphics settings").equals("Graphics settings");
  assert UiText.gameLanguage(en).equals("20");
  assert UiText.get(pt,"Graphics settings").equals("Configurações gráficas");
  assert UiText.gameLanguage(pt).equals("1");
  for(String code:new String[]{"1","3","7","17","20"}) assert UiText.gameLanguage(new Context("es",code)).equals(code);
  assert UiText.gameLanguage(new Context("es","999")).equals("1");
  assert UiText.get(new Context("system",null),"Classic").equals("Classic");
  java.util.Locale.setDefault(new java.util.Locale("es","CL"));
  assert UiText.get(new Context("system",null),"Classic").equals("Clásico");
  assert UiText.gameLanguage(new Context("system",null)).equals("1");
 }
}'''}
        sources['ro/cobrabm/fexdroid/UiText.java']=(ROOT/'android-launcher/app/src/main/java/ro/cobrabm/fexdroid/UiText.java').read_text()
        with tempfile.TemporaryDirectory() as td:
            root=Path(td)
            for name,content in sources.items():
                path=root/name;path.parent.mkdir(parents=True,exist_ok=True);path.write_text(content)
            result=subprocess.run([java,'-m','jdk.compiler/com.sun.tools.javac.Main','-encoding','UTF-8','-d',str(root/'classes'),*[str(root/n) for n in sources]],capture_output=True,text=True)
            self.assertEqual(result.returncode,0,result.stderr)
            result=subprocess.run([java,'-ea','-cp',str(root/'classes'),'ro.cobrabm/fexdroid/LanguageTest'.replace('/','.')],capture_output=True,text=True)
            self.assertEqual(result.returncode,0,result.stdout+result.stderr)
