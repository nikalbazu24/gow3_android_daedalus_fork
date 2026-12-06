# Arquitectura Thor 0.4

## Separación de identidades

- APK/sandbox: `com.thor.gow3.android`.
- Namespace Kotlin/R/BuildConfig: `com.gow3.android` se conserva para compatibilidad.
- Java/JNI: `ro.cobrabm.fexdroid` se conserva; las bibliotecas originales exportan
  referencias a esas clases. Renombrarlas sin recompilar JNI rompería el runtime.
- Capacidades: RuntimeVariant lee BuildConfig.BIONIC_RUNTIME/NATIVE_AOT.
  Ninguna selección AOT/driver depende del nombre del sandbox.
- Manifest de runtime: su application_id histórico es procedencia del componente,
  no la identidad de la instalación. Se conservan sus validaciones e integridad.
- Rutas: Context.filesDir; preferencias gow3 son privadas al applicationId.
  Caché AOT: files/gow3-aot. Runtime/shaders: files/gow3port y files/home.
  Partidas: files/gow3port/user/savedata. Sin sharedUserId ni proveedor compartido.
  Permisos y URI de configuración se solicitan usando context.packageName.
- RuntimeInstaller preserva gow3port/user/configuración; no copiar datos de la
  otra app. Las importaciones explícitas necesitan respaldo completado.

## Preparación y diagnóstico

Arm64Preparation registra instalación, acceso al eboot, proceso, stderr, código
real, validación y duración en files/thor-diagnostics, fuera del árbol que el
instalador reemplaza. Solo autoriza jugar tras salida 0 y marcador de validación.
Command Center combina logs originales, CSV derivados y JSON de configuración,
dispositivo, versión y commit. No identifica usuarios ni recopila partidas.
Los datos derivados de intervalos se etiquetan como tales; no se inventan percentiles.

## Runtime y construcción

stage_independent.py fija SHA-256 de APK oficial y exige igualdad byte a byte de
assets/JNI. validate_apk conserva comprobaciones de CPU, drivers, contenido sin
juego, hashes y ABI ARM64, y valida la identidad de Thor de forma explícita.
Cada APK lleva commit en BuildConfig y reporte externo de firma/SHA/identidad.
La firma 0.4 pertenece al nuevo paquete; no actualiza ni sustituye Daedalus.

## Idiomas y UI

App: español por defecto; inglés, portugués y sistema configurables. Game language
es una preferencia independiente (predeterminado inglés para reproducir baseline).
IDs de consola contrastados en la documentación del proyecto shadPS4:
https://github.com/shadps4-emu/shadPS4/wiki/PS4-Modules/4ebfb4407a5707a475210672de9d665a840396c9
ES=3, ES-LA=20, EN=1, PT=7, PT-BR=17. Disponibilidad depende de archivos del juego.
Navegación lateral desde 700 dp; navegación horizontal compacta en teléfonos.
Controles Material con foco; validación D-pad física pendiente.
