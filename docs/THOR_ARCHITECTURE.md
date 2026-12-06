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

### Partidas frente a guardado de estado completo

`src/runtime_savedata.c` conecta las solicitudes del juego a directorios de savedata;
no crea un checkpoint por orden del launcher. `SaveArchive.pack` conserva los archivos
existentes, no el instante actual del juego. `GameActivity.openDrawer` redirige controles
y muestra el menú; no detiene todos los hilos ni las escrituras del runtime.

Un guardado de estado completo exige un contrato nativo adicional: detener y drenar
coherentemente CPU/hilos/GPU, serializar memoria y sincronización, reconstruir recursos
Vulkan/archivos/audio al cargar y validar compatibilidad de motor, juego y formato.
Los binarios oficiales fijados por hash no exponen ese contrato al launcher. El trabajo
debe ir aislado y demostrar restauración tras terminar el proceso, rechazo de estados
incompatibles y conservación de las partidas antes de habilitar una opción al usuario.
Una copia del último checkpoint es otra función y debe identificarse como tal; su
consistencia requiere un guardado completado y ausencia garantizada de escritores,
no solo abrir el menú, esperar un intervalo o detectar la creación de un icono.

### Registro del arranque

Arm64Preparation registra instalación, acceso al eboot, proceso, stderr, código
real, validación y duración en files/thor-diagnostics, fuera del árbol que el
instalador reemplaza. Solo autoriza jugar tras salida 0 y marcador de validación.
Command Center combina logs originales, CSV derivados y JSON de configuración,
dispositivo, versión y commit. No identifica usuarios ni recopila partidas.
Los datos derivados de intervalos se etiquetan como tales; no se inventan percentiles.

El analizador tools/analysis/thor_diagnostics.py clasifica el error de asignación
solo con evidencia explícita más la parada GPU, no a partir de salida 23 por sí sola.
Reinicia métricas por sesión, ignora salidas históricas con otro ID y solo lee entradas
conocidas del ZIP, con límite de tamaño. Exporta agregados sin rutas ni texto libre.
El presupuesto Vulkan y tamaño de la reserva fallida permanecen no disponibles si
el runtime no los registra; la RAM libre Android nunca sustituye esas métricas.

## Runtime y construcción

stage_independent.py fija SHA-256 de APK oficial y exige igualdad byte a byte de
assets/JNI. validate_apk conserva comprobaciones de CPU, drivers, contenido sin
juego, hashes y ABI ARM64, y valida la identidad de Thor de forma explícita.
Cada APK lleva commit en BuildConfig y reporte externo de firma/SHA/identidad.
La firma 0.4 pertenece al nuevo paquete; no actualiza ni sustituye Daedalus.

El layout del host-check se decide por el SHA-256 del payload, no por el nombre
del paquete ni por ausencia de archivos. Los payloads oficiales 3.0.0 Snapdragon
e03923f38334319aae0d2e85cc8bf0113d471103d0d2098098e48d30e95985e3 y Mali
57e7a9ea11d38fead3bf686d956ef2804bb2ea02cca7d1621abe9d37ddac2b87 usan
`gow3-probe --aot-host-check`; RuntimeInstaller fija los hashes de probe/runner
de cada uno. Los demás payloads AOT requieren `gow3-aot-host-check` ejecutable.
Esta distinción corrige alpha01 sin alterar los binarios ni saltarse el control CPU.
CI prueba la clase instaladora real sobre ambos tar oficiales, además de comprobar
la APK final. Las pruebas del host no sustituyen la ejecución ARM64 en Android.

## Idiomas y UI

App: español por defecto; inglés, portugués y sistema configurables. Game language
es una preferencia independiente (predeterminado inglés para reproducir baseline).
IDs de consola contrastados en la documentación del proyecto shadPS4:
https://github.com/shadps4-emu/shadPS4/wiki/PS4-Modules/4ebfb4407a5707a475210672de9d665a840396c9
ES=3, ES-LA=20, EN=1, PT=7, PT-BR=17. Disponibilidad depende de archivos del juego.
Navegación lateral desde 700 dp; navegación horizontal compacta en teléfonos.
Controles Material con foco; validación D-pad física pendiente.
