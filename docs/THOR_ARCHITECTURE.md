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
durabilidad en un dispositivo sin validar su sistema de archivos. Sincroniza
la jerarquía, el directorio temporal y el directorio de destino. Si falla la
sincronización posterior al renombrado, la publicación queda sin confirmar.
El catálogo solo lee metadatos y tamaños. Al restaurar se releen los metadatos
y se verifica el hash completo desde el descriptor que recibe el backend.
Ningún archivo es un estado real generado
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
fijado mediante stage_ub2_aot.py. Para QS-1 hay una fuente candidata reproducida:
`android/aot/port_runtime.py` del donante en `08db850861406548e519539fb37f3a112b141de2`
adapta el CPU de ducvd89/Bloodborne-Android en `b6d4cfb6972c84d4029f54765406ec143df3c30e`.
La compilación con NDK r29 conserva las 47 exportaciones de la biblioteca fijada
y sus dependencias dinámicas. El código de máquina difiere, así que no sustituir
el CPU instalado sin comprobar la variante exacta y su comportamiento en el Odin.
Falta el protocolo cooperativo completo. guest_cpu_signal_regs no basta para
reanudar una sesión nueva.

### Prototipo nativo de memoria y pausa cooperativa

La prueba `test_thor_memory_checkpoint` usa el administrador de memoria real.
Una barrera detiene a los participantes en puntos cooperativos y cancela la
captura si alguno sigue activo al vencer el plazo. Se reanudan los participantes
tras cualquier resultado de escritura. El segundo proceso restaura las
asignaciones directas y flexibles, las reservas y sus permisos en las mismas
direcciones. Dos vistas directas que compartían respaldo siguen compartiéndolo.
Se rechazan archivos truncados, presupuestos insuficientes y vistas que
colisionan con el proceso receptor.

El formato experimental THORMEM1 se limita a la memoria de datos administrada
por `runtime_memory.c`. El guardado la lee desde su respaldo y la restauración
prepara un respaldo nuevo, publica la tabla al final y deshace sus propios
mapeos si encuentra una colisión. El prototipo queda fuera de la APK. El runtime
del juego aún debe estacionar sus propios hilos y drenar Vulkan antes de
capturar, reconstruir las asignaciones auxiliares de `runtime_low_map` y
recrear las continuaciones de CPU, objetos de sincronización, GPU, archivos y
audio antes de reanudar. El catálogo conserva `ThorUnavailableStateBackend`.

### Reanudación AOT experimental

`stage_thor_aot_checkpoint.py` valida las huellas de la fuente AOT candidata
generada por el donante anterior y prepara una copia de laboratorio. La captura
se hace después de retornar de un import designado y exige un punto de entrada
de unidad limpio, una invocación raíz y la misma distribución de imagen, pila,
TLS y stubs. La pila puede conservar marcos de llamadas invitadas debajo de
la ranura de retorno raíz, y el cargador experimental guarda los argumentos
de arranque del hilo principal en esa misma pila. `THORCPU1` conserva
registros x86, SIMD, x87 y segmentación. En el nuevo
proceso se reconstruyen los punteros internos a la GDT y se restablece el
redondeo de la CPU durante la reanudación. El llamador provee las asignaciones
en las mismas direcciones y publica los flujos de CPU y RAM juntos.

`test_thor_aot_checkpoint` compila el motor candidato, el trampolín ARM64 y
el gestor de memoria real con NDK r29. El cargador recibe una tabla de unidades
sintéticas y un segundo proceso continúa sin ejecutar de nuevo el import. Para
ejecutarla, definir `THOR_AOT_CHECKPOINT_SOURCE` con el árbol generado,
`THOR_AOT_CHECKPOINT_NDK` con la ruta del NDK, y `THOR_AOT_CHECKPOINT_RUNNER`
con QEMU si el host no es ARM64. Ejecutar
`PYTHONPATH=tests python -m unittest test_thor_aot_checkpoint -v`.

La variante `THORCPUG` agrupa las continuaciones de una cohorte fija de
invocaciones raíz. El coordinador escribe los registros en el orden de sus
pilas declaradas y guarda la RAM mientras cada hilo sigue aparcado. Si falta
uno, se retira o vence la espera, la captura cancela la escritura. Durante la
carga se validan todos los registros y se crean los hilos detrás de una
barrera antes de permitir que alguno ejecute. El llamador puede dejar que
cada hilo seleccione su dirección al volver del import designado. La carga
comprueba que la dirección guardada coincida con el registro de instrucción
y con el inicio de una unidad AOT válida. Las pruebas de Android ARM64
cubren dos hilos en procesos separados, un fallo de escritura con reintento,
un segundo registro corrupto y un fallo al crear el segundo hilo. La barrera
se compila desde `thor_checkpoint_barrier.c` del árbol preparado.

### Memoria y handles de hilos del runtime

`THORTHR1` restaura en sus direcciones originales las pilas de invitado,
los bloques TCB/TLS y los handles que entrega `runtime_low_map`. El registro
persiste las propiedades lógicas del hilo. El proceso nuevo crea su propio
`pthread_t`, pila nativa y destino de `pthread_exit`, y reconstruye el puntero
del TCB a la tabla estática de TLS del proceso. Si una dirección está ocupada o
falla la lectura, se deshacen los mapeos de ese conjunto.

`test_thor_thread_checkpoint` usa los objetos reales de `runtime_thread.c`
en Android ARM64. Tras reiniciar, dos hilos recuperan referencias desde el
TLS hacia la RAM administrada, consultan su handle y devuelven su resultado
por `pthread_join`. Uno termina por `pthread_exit`. La prueba configura el
NDK y el ejecutor igual que la prueba AOT y usa una continuación sintética.

`THORTHR2` incluye al hilo principal en esa cohorte y conserva su handle y
propiedad del host al restaurar. El cargador Android registra su pila real
antes de entrar al invitado cuando el compilador nativo usa
`GOW3_THOR_CHECKPOINTS=1`. La prueba de integración AOT arranca una sesión
sintética con el hilo principal y un secundario. En un proceso nuevo recupera
sus registros, pilas, TLS, RAM y el audio en cola. El hilo principal puede
esperar al secundario con `pthread_join` y el runtime sigue rechazando un
intento de `join` sobre el principal. Los estados de solo hilos secundarios
siguen usando `THORTHR1`.

Quedan pendientes las fibras, TLS dinámico, esperas del runtime, recursos
gráficos con estado propio y el enlace con los controles de la partida. El
APK conserva su CPU fijado y el guardado rápido desactivado.

### Archivos abiertos del juego

`THORFIL1` guarda los descriptores de recursos de solo lectura, su posición
de lectura y los listados de directorio que ya vio el invitado. El runtime
resuelve rutas del juego contra los montajes del proceso nuevo y comprueba
la identidad y los metadatos de los recursos antes de registrar los
descriptores. Una sustitución de archivo o un estado truncado cancela el
conjunto y cierra los descriptores provisionales. Se excluyen los montajes
de guardados y temporales, y se cancela una captura si alguno sigue abierto.

La prueba ARM64 restaura los archivos antes de reanudar los hilos y el audio.
La CPU invitada conserva un descriptor en RAM y continúa leyendo el recurso
desde el punto guardado. Si cambia el archivo, la prueba confirma que no se
inician la CPU ni el audio.

### Archivo de sesión nativa

`THORSTA1` reúne los flujos nativos en `state.bin`. La cabecera contiene
una identidad de 32 bytes que aporta el proceso llamador y la longitud de
cada sección. La captura escribe en un descriptor privado mientras los
hilos están detenidos y completa la cabecera cuando terminan todas las
secciones requeridas. El llamador confirma y publica la generación, con
el límite y SHA-256 que aplica el almacén de estados rápidos.

La carga valida la identidad y los límites de todo el archivo antes de
reabrir recursos. Cada lector recibe solo los bytes de su sección. Un
proceso nuevo prepara los archivos, RAM, hilos y audio antes de que AOT
valide sus continuaciones y active la sesión. Ante un fallo, el llamador
descarta el proceso provisional.

La prueba ARM64 recorre ambas operaciones con un archivo que contiene
registros AOT, RAM, el hilo principal, un secundario, archivos y audio PCM.
Quedan pendientes la integración del menú, las secciones gráficas y el
recorrido del Minotauro en el dispositivo.

### Punto de captura del renderer

`gow3gpu_capture_at_checkpoint` admite una operación en el procesador de
comandos cuando sus envíos ya se retiraron. El controlador de sesión debe
detener previamente los hilos de invitado y otros productores externos, y
mantener el renderer vivo hasta que la llamada termine. La solicitud espera
que VideoOut termine los cuadros ya en cola y detenga los eventos de vblank
al llegar al límite de un cuadro. Luego espera que la cola de presentación
quede vacía. Los schedulers de dibujo, flip y presentación retiran su trabajo
programado y las tareas de CPU que publican resultados en la memoria del
juego. Las lecturas de texturas ya grabadas deben terminar antes de la captura.

El plazo limita la admisión. Una solicitud pendiente que vence devuelve el
control sin usar el contexto de captura. Si el renderer admite la captura,
conserva la pausa hasta que la operación devuelve su resultado. La prueba de
escritorio y ARM64 verifica el orden de la pausa, la reanudación tras un
fallo y el rechazo de solicitudes vencidas. La reconstrucción completa de
recursos y el vínculo con la sesión Android siguen pendientes.

El diagnóstico Vulkan guarda imágenes RGBA8 de prueba y recupera en un
proceso nuevo las escrituras de la GPU en RAM administrada. Se conservan
los rangos superpuestos y las vistas del mismo respaldo físico. Los
decodificadores AJM de prueba reconstruyen MP3 y ATRAC9 y comparan las
muestras restauradas con una ejecución continua en ARM64 emulado.

`gow3gpu_capture_checkpoint_buffers` usa la misma pausa para leer intervalos
pendientes de los búferes Vulkan de la partida. Comprueba el seguimiento de
páginas y la residencia de cada intervalo. Le entrega al controlador un
solo lote de bytes, sin cambiar las protecciones ni descargar los datos a la
RAM activa. `thor_memory_checkpoint_write_with_overlay` usa los bytes al
escribir `THORMEM1`. Rechaza huecos y superposiciones en el respaldo físico
antes de escribir el índice. El proceso de carga sigue leyendo el mismo
formato. Esta ruta cubre RAM administrada y búferes del caché. Aún quedan
recursos gráficos con estado propio, como imágenes de profundidad, y la
integración del guardado y la carga desde el juego.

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
