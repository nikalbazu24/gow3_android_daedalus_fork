# Protocolo de prueba Thor

## Verificación del candidato de copias de comandos

Host: copiar más de 2 MiB por lote y en un envío, conservar datos/direcciones de
envíos anteriores al crecer, mutar la fuente sin alterar copias, reutilizar entre
lotes, reutilizar huecos y bloques sin copias activas cuando se agota la reserva,
rechazar presupuesto excedido sin invalidar datos y leer desde otro hilo.
Ejecutar con ASan/UBSan/LeakSanitizer en GitHub. Exigir ABI tanto del baseline
reconstruido como del candidato; todavía no es una prueba de GPU ARM64 real.

La candidata alpha03 deberá conservar runner/probe/AOT, drivers, firma
y controles de integridad. La actualización se prueba desde los assets exactos
de alpha02 usando el instalador Java real: conserva partidas/configuración y
rechaza GPU, probe, runner o checksum modificados. El empaquetador rechaza
cambios adicionales en CPU, JNI, scripts, Mali, miembros o metadatos del archivo. Primero reproducir la carga minotauro → Poseidón con
la misma configuración y registrar THOR_COMMAND_COPY; no probar varias optimizaciones
a la vez ni atribuir FPS a los tests del host. Guardado rápido requiere su backend
y las pruebas de restauración separadas descritas abajo.

Prueba física cuando la APK supere estas puertas: actualizar sobre alpha02 sin
desinstalar, sin borrar cachés ni datos. Cargar la misma partida del minotauro,
720p/límite 60 y Automático como en ZIP 005402; mantener energía y ventilación
y registrar condiciones térmicas iniciales. En Configuración, dejar desactivado
«Volver a las copias de comandos originales». Avanzar por la misma batalla hasta
pasar el cierre o registrar el nuevo fallo; exportar Command Center inmediatamente.
El interruptor activado vuelve al manejo anterior al reiniciar el juego, no al
binario oficial completo. No atribuir un cambio de FPS al candidato con escenas
o condiciones distintas. No repetir la variante legacy si el fallo ya es evidente.
Evaluar glitches/memoria Vulkan de TurnipZ en una prueba posterior separada.

Con el candidato que incluya la revisión previa a otra APK, cargar desde el
minotauro con los ajustes de referencia. Para evaluar los glitches de magia,
repetir el mismo efecto tras cambiar solo un interruptor de Compatibilidad gráfica
y reiniciar el juego. Restaurar el ajuste anterior antes de probar el segundo.
Registrar si reaparece el efecto, los FPS y los tiempos de fotograma de la misma
escena. Si hay un cierre de memoria, conservar las líneas THOR_VULKAN_BUFFER_OOM
y THOR_VULKAN_HEAP junto al resto del ZIP. Los tamaños de heaps y las estimaciones
de VMA no equivalen a RAM disponible ni identifican qué heap rechazó la solicitud.
Si aparece THOR_VULKAN_STAGING_RECLAIM, el runtime liberó búferes temporales e
intentó de nuevo la reserva una vez. Contrastar con el resultado de la sesión
antes de atribuirle la recuperación. Los tests de escritorio y QEMU inyectan
el fallo y comprueban las condiciones de reintento y de protección. Los efectos
de magia y la estabilidad sostenida aún se deben probar en el Odin.

## Estado tras el ZIP 005402

Carga manual desde el minotauro confirmada por usuario y `load job result : 0x0`.
Contraste Automático ya realizado: cierre a mitad de Poseidón por capacidad DCB,
no por el ErrorOutOfDeviceMemory anterior. No pedir otra pasada igual mientras no
haya una corrección o instrumentación concreta. Conservar ambos ZIP y partidas.
Los procedimientos anteriores quedan como referencia, no como prueba pendiente.
Cuando exista un candidato nativo, probar primero estabilidad con la misma partida,
driver, ajustes y recorrido del caso que se intenta corregir. El guardado rápido
sigue pendiente de sus propias pruebas de captura/restauración.

## THOR-QS-01: aceptación futura del guardado rápido

Estas pruebas son requisitos; todavía no se han ejecutado ni superado.

1. Contrato: capturar un estado coherente, terminar el proceso del juego, iniciar
   otro y restaurar posición/progreso, imagen, audio, controles y sincronización.
   Repetir en dos instantes distintos; una carga del AUTOSAVE no sustituye esta prueba.
2. Archivos: simular falta de espacio, escritura corta, error de sincronización y
   cierre durante captura/publicación. La generación anterior conserva sus hashes
   y puede cargarse; los datos incompletos nunca se muestran como estado válido.
3. Compatibilidad: rechazar formato, runtime, AOT, juego/región/actualización, driver
   o componentes corruptos incompatibles antes de alterar la sesión. Error legible
   y conservando partidas; no cambiar de controlador automáticamente para cargar.
4. Partidas: comprobar hashes antes/después de guardar y de rechazos; un conflicto
   entre savedata actual y el estado requiere flujo explícito con respaldo. Ninguna
   prueba automática toca partidas reales; usar fixtures sintéticas en el host.
5. UI: tarjeta correcta por ranura, fecha/tamaño reales, estados de progreso/error,
   foco con mando, adaptación horizontal/vertical y español. No confirmar guardado
   por un temporizador ni habilitar acciones con un motor que no ofrezca la capacidad.
6. Hardware: crear estado antes de usar magia y cerca del minotauro; restaurar tras
   cierre normal y tras el cierre problemático, repetir y exportar diagnósticos.
   Registrar coste de guardado/carga, tamaño, pico de memoria y pausas. El host no
   certifica la restauración ARM64/Vulkan. Empezar con el mismo motor/juego/driver.
7. Diagnóstico: exportar solo metadatos operativos; verificar que el ZIP no contenga
   RAM, vistas previas, estados o partidas. Guardar/cargar no modifica políticas GPU.

## Antes de repetir el recorrido: comprobar la reanudación

En alpha02, con los mismos ajustes y driver, elegir «Continuar» o «Cargar partida»
en el menú del juego. Registrar si existe AUTOSAVE, dónde reaparece el personaje y
si el punto está cerca del minotauro. Esta comprobación de carga no requiere repetir
el recorrido. Evitar «Nueva partida» y conservar las partidas existentes.

Si la carga vuelve al inicio o falla, volver al launcher y exportar las partidas
desde Configuración → Partidas y registros y un nuevo ZIP de diagnóstico. La copia
de partidas es un archivo privado que solo se solicita si es necesario investigar
la carga; no incorporarlo al repositorio ni incluirlo automáticamente en diagnósticos.
Los mensajes Start_AutoSaveHDD/montaje/icono prueban actividad, no que un checkpoint
completo sea recuperable. No cambiar el driver hasta cerrar esta comprobación.

## Contraste del cierre del minotauro — alpha02

1. Conservar alpha02 y exportación existente. En Configuración → Controlador Vulkan,
   tocar el nombre **TurnipZ v0.5.0**: es un desplegable. Seleccionar **Automático**.
   Para esta Adreno 740 usa el Turnip v27 R2 incluido; no instalar otro ZIP.
2. Iniciar de nuevo el juego. Mantener 720p, límite de 60, ventilación, modo de energía,
   idioma, shaders/readback y demás opciones. No borrar cachés, datos o partidas.
3. Repetir el uso de magia y el recorrido hacia el minotauro. Registrar si viene de
   un checkpoint distinto y cuánto tiempo lleva jugando: pasar desde un punto cercano
   no descarta un problema de acumulación durante una sesión larga.
4. Exportar ZIP tanto si pasa como si se cierra. Confirmar en android-game.log
   controlador efectivo, resultado y causa. No comparar FPS de distintas escenas.
5. Si falla también con automático, conservar la evidencia y preparar instrumentación
   de tamaño/tipo de asignación, heapBudget/heapUsage y número de asignaciones, antes
   de modificar políticas de memoria. Nunca quitar WITHIN_BUDGET para ocultar el error.

Analizar sin modificar el ZIP:
`python tools/analysis/thor_diagnostics.py /ruta/al/diagnostico.zip`

## Recuperación 0.4 (antes de medir FPS)

Para alpha02 ya teniendo alpha01: instalar encima como actualización, sin desinstalar,
borrar datos ni limpiar cachés. Conservar carpeta/driver/idioma seleccionados para
cambiar una sola variable. Intentar iniciar y exportar un nuevo ZIP inmediatamente.
Verificar que device.json diga 0.4.0-alpha02/40002 y que el registro supere la etapa
runtime-install. No asumir que superar esta etapa garantiza AOT o imagen del juego.

1. Exportar respaldo de partidas desde la app que actualmente las contiene.
   No desinstalar ni borrar datos/cachés. Conservar también el ZIP del fallo 0.3.
2. Instalar Thor 0.4 y confirmar icono/nombre propios y coexistencia con Daedalus.
3. Conceder sus permisos y seleccionar CUSA01623 en microSD. No importar partidas
   todavía: primero comprobar el arranque y los menús con datos privados vacíos.
4. Usar mismo controlador y configuración conocida. Compilar ARM64. Registrar
   duración y resultado. Ante fallo, Command Center → Exportar diagnóstico ZIP.
5. Iniciar juego, cargar una escena, cerrar normalmente y exportar otro ZIP.
6. Importar una copia del respaldo solo después del arranque: confirmar aviso,
   respaldo previo y continuidad de la partida. Verificar Daedalus sin cambios.
7. Revisar español, idioma del juego independiente, navegación táctil y D-pad,
   modo sencillo/avanzado, orientación y segunda apertura.

## Evidencia mínima para cerrar el fallo ARM64

Enviar el ZIP de Command Center inmediatamente después del intento, sin borrar
cachés ni reiniciar la app antes de exportar. Indicar si Thor y Daedalus aparecen
como aplicaciones separadas, si la compilación llegó a un porcentaje y si el
juego mostró imagen. Si todavía existe 0.3, conservar también su ZIP del fallo;
el archivo de las 14:32 ya revisado corresponde a una ejecución anterior correcta.

| Evidencia de 0.4 | Qué permite distinguir |
|---|---|
| THOR_INSTALL / stage=runtime-install | Error de instalación/extracción frente a error del compilador |
| THOR_AOT_INPUT / stage=game-access | Existencia y apertura real de eboot.bin en la microSD |
| stage=process-start | Imposibilidad de iniciar shell/runner o localizar el runtime |
| Salida de gow3-probe y host-check | Error de linker/CPU/capacidades antes de compilar |
| UB2_AOT_EXIT, código y validated | Terminación real frente a caché ARM64 validada |
| JSON de sesión + CSV/logs | Configuración, driver, versión y contexto de la prueba |

No atribuir un código genérico al renderer sin esa evidencia. La referencia 0.4
no reutiliza la caché de 0.3/Daedalus; la primera preparación puede tardar más.
Los tests AOT del host usan imágenes sintéticas y procesos simulados: verifican
selección regional, invalidación y puertas de lanzamiento, no ejecutan el juego.

## Rendimiento (solo tras aceptar recuperación)

Comparar Daedalus, referencia Thor y un único experimento por APK. Mantener escena,
resolución 720p, driver, ajustes, estado de caché, modo de energía, ventilación,
temperatura inicial, duración y método de medición. Registrar calentamiento
separado del segmento medido. Tres repeticiones por variante; después evaluar 1080p.
Separar FPS reales, fotogramas generados, resolución y fidelidad. No llamar
percentil de frametime a un percentil de promedios de FPS. No afirmar mejoras sin datos.
