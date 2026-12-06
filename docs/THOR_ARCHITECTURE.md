# Arquitectura Thor 0.4

## Implementación experimental separada

`thor/stability-quicksave` contiene `Thor::CommandArena`: bloques independientes
que conservan las direcciones de los spans anteriores. Un productor bajo m_submit_lock;
los consumidores pueden leer bytes ya copiados mientras se añaden bloques. SubmitDone
reinicia solo metadatos, sin liberar ni escribir payloads. El siguiente productor
debe pasar WaitGpuIdle antes de reutilizar memoria, como exige el contrato GNM previo.
Presupuesto 32 MiB por arena DCB/CCB, almacenamiento retenido acotado para reutilización;
no se declara óptimo ni validado en hardware. Las dos arenas viven al final de
Liverpool; GpuQueue y los offsets anteriores quedan intactos. La alternativa legacy
se conserva; la preferencia privada thor_legacy_command_copy solo se pasa al
proceso Snapdragon en una compilación THOR_NATIVE_STABILITY. El log nativo
confirma el modo efectivo; el diagnóstico distingue esa señal de la preferencia
actual al exportar (que puede haber cambiado después de jugar).
El workflow recompila primero a87b1894 sin cambios y aplica solo liverpool.cpp/.h y
thor_command_arena.h; compara ambos binarios con el oficial mediante el validador
ABI inalterado de 4cb1c157, hashes de origen y firma. No empaqueta automáticamente
este candidato en la APK de referencia. El empaquetador independiente de alpha03
compara todas las entradas y metadatos del tar: solo puede variar libgow3gpu.so
de Snapdragon y la suma del payload que lo contiene. Se fijan artefacto, origen,
commit, hash GPU y hash del payload; se mantienen el ABI y el validador original
de APK. No se admite un proveedor AOT por ausencia del helper: el instalador
reconoce solo el nuevo digest exacto, con runner/probe originales y GPU fijado.
La APK se construye en un PR en borrador hacia thor/independent-edition para
restaurar su firma existente; no se fusiona ni modifica android. Si no está la
clave o difiere el certificado, se detiene la entrega sin generar otra identidad.

`ThorQuickStateStore` implementa un formato preliminar manifest.properties con
identidades SHA-256 de juego/runtime/AOT/driver, ABI de estado y hash/tamaño del payload.
Publica una generación UUID mediante movimiento atómico en el mismo filesystem tras
sincronizar los archivos; conserva generaciones anteriores. No garantiza todavía
durabilidad frente a pérdida eléctrica del directorio: requisito pendiente para
integración real. El catálogo solo lee metadatos y tamaños; antes de restaurar se
relee metadata y verifica el hash completo. Ningún archivo es un estado real generado
por el motor actual. Falta contrato nativo, coherencia con savedata, vistas previas,
gestión explícita del historial y restauración; no habilitar botones hasta resolverlo.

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
La auditoría adicional confirma que libgow3cpu.so oficial exporta guest_cpu_fiber_save
y operaciones de fibra, pero no un contrato de estado completo. Guardar contexto de
una fibra no serializa GPU, hilos, memoria, archivos ni audio. El árbol cpu/ de esta
rama contiene el backend FEX; el AOT usado por la APK se incorpora como binario
fijado mediante stage_ub2_aot.py. Para QS-1 se debe recuperar/verificar la fuente
correspondiente del backend AOT y ampliar un protocolo cooperativo, sin sustituirlo
por FEX ni asumir que guest_cpu_signal_regs permite reanudar una sesión nueva.

Una copia del último checkpoint es otra función y debe identificarse como tal; su
consistencia requiere un guardado completado y ausencia garantizada de escritores,
no solo abrir el menú, esperar un intervalo o detectar la creación de un icono.

### THOR-QS-01: interfaz y datos del guardado rápido (diseño, no implementado)

Acceso desde el menú dentro del juego y desde Partidas guardadas → Estados rápidos.
Diseño Thor negro/grafito y ámbar, en español: panel amplio en horizontal, tarjetas
adaptables a teléfono, foco visible y navegación D-pad/botones. Acciones principales
«Guardar estado» y «Cargar estado»; una ranura rápida y tres manuales como alcance
inicial. La carga de una tarjeta requiere selección explícita y aviso de pérdida del
progreso actual no guardado. Atajo de mando configurable, desactivado inicialmente
para no capturar combinaciones usadas por el juego; muestra siempre ranura y resultado.

Cada tarjeta muestra vista previa cuando esté disponible, nombre editable, fecha/hora,
tamaño, tiempo de sesión y compatibilidad. La ubicación narrativa solo se muestra si
la proporciona el juego de forma verificable o como etiqueta escrita por el usuario;
no deducir «minotauro» de una imagen. Detalles técnicos en un panel avanzado.

Estados de interfaz: vacío, comprobando compatibilidad, preparando, guardando,
guardado verificado, cargando, incompatible y error. «Guardado verificado» solo tras
publicación íntegra y confirmación del runtime; no equivale a restauración física
validada. Sin capacidad nativa, mostrar «No disponible con este motor» y deshabilitar
acciones, sin indicar que un estado se creó. Mensajes claros para espacio insuficiente,
interrupción, archivo incompleto e incompatibilidad. Duración y tamaño no se prometen.

Almacenamiento propuesto: `files/thor-states/<title>/<slot>/<generation>/`, separado
de savedata, shaders y AOT. Cada acción crea una generación nueva; publicar mediante
rename atómico solo tras escribir, sincronizar y verificar. Mantener la generación
anterior; sin borrado ni sustitución de partidas del usuario. Gestión de espacio
con tamaño real y eliminación explícita desde la interfaz, nunca limpieza automática.
Los estados pueden ocupar mucho espacio: comprobar el presupuesto antes de empezar
y evitar duplicar toda la memoria residente durante la captura, especialmente ante
el fallo de asignación actual. Medir este coste en el prototipo.

| Datos del manifiesto propuesto | Uso |
|---|---|
| schema_version, state_id, slot_id, generation, created_at_utc, label | Identidad, historial y fecha presentada en hora local |
| title_id, game_version, game_build_fingerprint | Compatibilidad de región, actualización y ejecutable; no incluir rutas privadas |
| thor_version, commit, runtime_sha256, aot_build_id, state_abi | Rechazar motores/formatos incompatibles antes de modificar el proceso |
| renderer_mode, driver_fingerprint, relevant_settings | Reproducibilidad y restricciones de restauración; no asumir portabilidad entre drivers |
| session_elapsed_ms, payload_bytes, preview | Datos visibles; vista previa opcional almacenada localmente |
| components: name, bytes, sha256; savedata_consistency | Integridad de cada componente y relación con partidas existentes |

El contrato nativo debe detener productores, alcanzar un punto coherente y capturar
CPU/hilos, memoria, sincronización, GPU y servicios. La restauración reconstruye los
recursos externos y valida todo antes de permitir ejecución. Inventariar qué recursos
del runtime oficial no pueden reconstruirse; no fijar offsets ni fingir que un volcado
de RAM es suficiente. Primera compatibilidad: mismo juego, motor y driver exactos;
ampliarla solo con evidencia. Si savedata cambió desde la captura, bloquear la carga
hasta resolver el conflicto mediante un flujo explícito con respaldo, sin sobrescribirlo.

Command Center registra operación, duración, bytes, resultado, formato y motivo de
rechazo. No adjuntar automáticamente memoria, capturas ni partidas al ZIP de diagnóstico;
los archivos de estado se mantienen privados y no se incorporan al repositorio.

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

El segundo fallo se clasifica como gpu_command_copy_capacity_exceeded solo ante
el mensaje explícito DCB/CCB y la parada GPU; mantiene separado el error de reserva
Vulkan. Si coexisten ambos mensajes, reporta múltiples firmas sin escoger una causa.
Driver efectivo y resultados de carga se extraen del log de la sesión actual;
la preferencia al exportar no prueba qué driver se ejecutó. No exportar nombres de
ranuras ni rutas privadas. Solicitudes de autoguardado no equivalen a éxito.

### Cierre DCB: objetivo de investigación nativa

En a87b1894, Liverpool reserva 2 MiB por vector y acumula copias hasta SubmitDone.
CopyCmdBuffers devuelve spans a esos vectores que ProcessGraphics/ProcessCeUpdate
pueden seguir leyendo. Un simple reserve/resize con realocación puede invalidarlos;
eliminar la comprobación o desactivar GOW3_COPY_GPU_BUFFERS no es una corrección.
Antes de integrar: registrar capacidad, desplazamiento, solicitud, contador de lote
y envíos pendientes; reproducir copia individual grande y varias copias acumuladas.
Evaluar almacenamiento con direcciones estables y vida ligada al consumidor, con
liberación al retiro seguro y límite de memoria explícito. Probar contenido de copias
anteriores después de crecer, envíos suspendidos y límites de lote con sanitizadores.
Recompilar la fuente UB2 trazada y pasar ABI/importaciones/hash/firma antes de probar
en hardware. Esta descripción es un plan; no hay un parche nativo integrado todavía.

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
