# Thor — estado verificable

## Guardado rápido nativo en desarrollo

- El runtime experimental escribe la CPU, RAM, hilos, archivos abiertos y audio
  PCM de la sesión de prueba en un único `state.bin`. La prueba AOT en Android
  ARM64 recupera ese archivo en otro proceso y rechaza estados truncados,
  incompatibles y con un registro de CPU corrupto antes de reanudar al
  invitado. El ejecutable nativo de Android enlaza ambas operaciones.
- El runtime experimental guarda los recursos de solo lectura que permanecen
  abiertos y recupera sus descriptores y posiciones en un proceso nuevo.
  La prueba AOT en Android ARM64 continúa leyendo un recurso al restaurar los
  hilos, la RAM y el audio. Si ese recurso cambia o el estado queda incompleto,
  el runtime descarta la restauración de archivos y el diagnóstico mantiene
  detenidos al invitado y al audio.
- El arranque nativo experimental registra la pila del hilo principal. La
  prueba AOT en Android ARM64 emulado guarda ese hilo y un secundario y los
  restaura juntos con RAM, TLS y audio pendiente. También comprueba el rechazo
  de una identificación incorrecta del hilo principal y la cancelación si
  falla la vinculación de un hilo o el inicio de audio. La prueba de una
  sesión real en el Odin sigue pendiente.
- La ruta de captura del renderer puede leer búferes Vulkan pendientes de
  escritura bajo la pausa de VideoOut. La captura de RAM incorpora esos
  datos al archivo y conserva los valores de la sesión activa. Las pruebas
  de memoria en escritorio y ARM64 emulado verifican la carga en otro
  proceso, los rangos partidos y el rechazo de direcciones superpuestas.
- El renderer tiene un punto de captura que coordina el procesador de comandos,
  el vblank y la presentación antes de leer la memoria del juego. Las pruebas
  de escritorio y ARM64 emulado comprueban que una solicitud vencida se
  descarta y que la presentación se reanuda tras un fallo de captura. Aún
  falta conectar la captura y restauración al ciclo de una partida real y
  probar los cierres, la imagen y la carga en el Odin antes de empaquetar.
- Se conserva el diagnóstico de captura de imágenes RGBA8 y escrituras Vulkan
  en RAM, y la reanudación de audio PCM, MP3 y ATRAC9. Las pruebas usan
  procesos y datos sintéticos.
- Dos hilos creados por el gestor real de Android recuperaron sus pilas de
  invitado, TLS y handles junto con las regiones de RAM administradas. En el
  proceso nuevo pudieron consultar su handle y terminar a través de las
  rutinas de hilos del runtime. Se verificó la reversión ante colisiones y
  datos truncados. Esta prueba usa una función de reanudación sintética.
- Dos hilos AOT de prueba se detuvieron juntos y otro proceso reanudó ambos
  desde sus puntos guardados en Android ARM64 bajo QEMU. Una captura sin todos
  los hilos, con exceso de espera o con un fallo de escritura se cancela. Si
  el segundo registro es incompatible o falla la creación del segundo hilo,
  la carga no inicia el primero.
- Un programa de prueba en Android ARM64 bajo QEMU guardó sus registros, pila,
  TLS y memoria en el motor AOT candidato. Otro proceso continuó en la
  instrucción prevista después de la llamada al runtime y obtuvo el resultado
  esperado. Se rechazaron una llamada anidada, un fallo al escribir memoria y
  archivos truncados o incompatibles. El prototipo admite una sola invocación
  raíz en un punto de reanudación designado.
- El prototipo captura la memoria de datos gestionada por el runtime y la
  restaura en otro proceso, usando el asignador real con datos de prueba.
- La captura espera a dos hilos cooperativos, se cancela si uno tarda demasiado
  y los reanuda también cuando falla la escritura. La restauración conserva
  las vistas compartidas y los permisos, y rechaza colisiones sin tocar la
  memoria preexistente. Pruebas superadas en escritorio y Android ARM64 en QEMU.
- Se corrigió el desplazamiento de respaldo al dividir una región flexible.
  Ello permite restaurar los datos y las protecciones de sus páginas correctas.
- Falta integrar la captura y reanudación del juego completo, incluidos sus
  hilos, memoria auxiliar, Vulkan, archivos y audio. El guardado rápido
  permanece deshabilitado y no se generó una APK.

## Correcciones antes de volver a empaquetar

- Se sincronizó la publicación de envíos gráficos y de cómputo con su contador.
  El consumidor puede acceder a una tarea después de que se registró como
  pendiente. El aviso de GPU inactiva revalida el estado antes de desbloquear
  el siguiente lote. Un nuevo aviso de fin de envío llega a la siguiente vuelta
  si se generó mientras la anterior terminaba. La prueba de productor y
  consumidor pasó en escritorio y en ARM64 bajo QEMU.
- Una reserva nueva de staging en Android puede reintentar una vez si Vulkan
  devuelve falta de memoria de dispositivo. Primero se liberan solo búferes de
  cuadros previos cuyo trabajo terminó. Los diferidos retenidos y los usados en
  el cuadro actual quedan intactos. Un fallo tras el reintento mantiene el
  diagnóstico de solicitud y heap. El analizador distingue los intentos de
  liberar memoria de las reservas que terminan en cierre.
- Android conserva la protección de escritura de las copias pendientes hasta
  retirarlas. Antes se liberaba prematuramente para escrituras vecinas a copias
  pequeñas, aunque el rango exacto de una instrucción no se pueda deducir de
  la dirección de fallo. Las lecturas explícitas de imagen esperan incluso a
  copias que ya perdieron su protección en el modo de escritorio. El ajuste del
  usuario para leer datos del fotograma anterior se conserva.
- El almacén de estados sincroniza los directorios antes y después de publicar
  una generación. Las inyecciones de error comprueban que se conserva la
  generación anterior. Si falla la sincronización tras el movimiento, el
  resultado puede estar visible pero no se devuelve éxito. El motor oficial
  sigue sin una API de captura y restauración de sesión.
  La restauración conserva el descriptor utilizado para calcular el hash
  hasta que el motor termina de leerlo. Pasaron las pruebas con reemplazo de
  la ruta y con corrupción del archivo antes de llamar al motor.

Compilación local de la biblioteca ARM64 correcta, con las 8.684 exportaciones
de referencia conservadas y sin nuevas importaciones fuertes. Las pruebas de
recuperación de memoria y lectura diferida pasaron en escritorio y ARM64 bajo
QEMU. Aún se necesita el Odin para reproducir los dos cierres, comprobar los
efectos de magia y medir su coste con la partida de referencia. No se ha
empaquetado una APK.

## Revisión previa a otra APK

El usuario confirma que una partida manual cargada en el minotauro inicia bien y
que esa pelea ronda los 60 FPS. Es una referencia de esa escena según el usuario.
La versión y el driver de esa observación no quedaron identificados en un ZIP nuevo.
No se inició otra compilación de APK ni se cambió su versión o configuración por defecto.

- La suite de Android corrige ocho fallos de pruebas reproducidos en la base.
  Con Unicorn ARM64 disponible, las 180 pruebas pasan.
- Dos casos sintéticos reproducen un agotamiento de la arena de comandos aunque
  haya espacio reutilizable: huecos tras un envío grande y bloques retenidos de
  lotes anteriores. La arena ahora reutiliza los huecos o libera solo bloques
  que el lote actual todavía no usa. Conserva direcciones de copias activas,
  comprobaciones de capacidad y presupuesto. Pruebas del host con ASan/UBSan
  correctas. El mismo ejecutable de prueba compilado para Android ARM64 pasa
  bajo QEMU.
- La reserva Vulkan fallida registra tamaño solicitado, tipo de búfer, tamaño
  de cada heap, estimaciones de VMA, bytes en bloques y número de asignaciones.
  El analizador conserva esos datos por sesión. Los ZIP anteriores carecen de
  esos campos y no permiten identificar la reserva fallida ni su causa.
- Configuración de Thor incorpora interruptores en español para comprobar por
  separado la lectura de datos del frame previo y la compilación asincrónica de
  shaders. Se aplican al siguiente arranque. Se respetan ajustes guardados y no
  se cambia la resolución, el límite de FPS ni el controlador.
- El guardado rápido sigue sin captura y restauración del proceso AOT, buffers,
  recursos Vulkan y audio. La carga manual funcional permite retomar la escena
  para pruebas. Los estados rápidos siguen deshabilitados.

Se compiló localmente la biblioteca nueva de la revisión 58467d62 sobre UB2
a87b1894, con NDK 29.0.14206865 y robin-map 91362aa. Una versión anterior de
robin-map omitía 13 exportaciones de plantillas en el primer intento. Con la
revisión fijada, el binario nuevo conserva las 8.684 exportaciones originales,
las dependencias dinámicas y el SONAME, sin nuevas importaciones fuertes.
El binario contiene los marcadores de copias de comandos y reserva Vulkan.

La prueba de sustitución confirma que el único cambio del payload Snapdragon
es libgow3gpu.so. Pasaron las tres pruebas del instalador sobre JVM, incluida
la actualización desde el runtime original conservando partida y configuración.
La prueba usó las dos huellas nuevas en una copia temporal del instalador.
Se mantienen las huellas y la firma de la APK alpha03 anterior.

| Resultado local | SHA-256 |
|---|---|
| Biblioteca Snapdragon ARM64 | `63e22c0f9f5b7d9c32357da82090801630b1c44c983e6f4388560a187d908f58` |
| Payload Snapdragon con esa biblioteca | `b2593ea05e61452f529b5f8973da0f6c0a1aa208c250f0a37c7f643299e67dea` |

El workflow de revisión compila la biblioteca y la interfaz sin empaquetar una APK.
La compilación local de la interfaz y las 57 pruebas JVM pasaron. Se corrigió
una prueba antigua de gow3.ini para comprobar el comportamiento vigente de FPS
y se verificó que desactivar la lectura de datos del fotograma anterior conserva
el límite de 60 FPS. Las pruebas de estados rápidos verifican su almacenamiento.
Una próxima APK requiere fijar esas huellas, comprobar actualización y firma del
paquete completo y validar en el Odin. Los cierres de Poseidón y Vulkan, los fallos
visuales y el guardado rápido conservan sus criterios de aceptación independientes.

## Implementación aislada: thor/stability-quicksave

Continuación autorizada el 6 de diciembre. Rama nueva desde 7ac33491; android y
thor/independent-edition conservan sus referencias. Candidato nativo 0b9cad04:
copias DCB/CCB en bloques de dirección estable, 2 MiB por bloque y presupuesto de
32 MiB por arena; reutilización entre lotes bajo el contrato GNM existente. Mantiene
comprobaciones duras y reversión GOW3_THOR_LEGACY_COMMAND_COPY=1. Incluye registros
THOR_COMMAND_COPY para capacidad, solicitud y envíos pendientes. No modifica calidad,
shaders, readback, FPS ni sincronización. Coste de memoria/tiempo por medir en hardware.
Pruebas con AddressSanitizer/UBSan/LeakSanitizer correctas en host de GitHub. En este
workspace LeakSanitizer no funciona bajo ptrace: se deshabilitó solo esa parte para
la ejecución local, conservando ASan/UBSan; CI mantiene las tres comprobaciones.
Primer ARM64 47606714662: Clang rechazó el constructor por defecto explícito;
corregido en 25944a3e. Segundo 47607781434: compila, pero la puerta ABI detecta
un destructor de std::array<GpuQueue,57> ausente; no se suprime la comprobación.
d9fe0475 mantiene GpuQueue y todos los offsets previos de Liverpool, añade las
arenas solo al final de Liverpool. Actions 47608709666 correcto: baseline y
candidato conservan los 8.684 símbolos sin nuevas importaciones fuertes. Artefacto
15970568279 verificado por SHA-256/CRC y sus sumas internas; procedencia y hashes
GPU/payload fijados en tools/thor/stability-runtime.json. Aún no validado en hardware.

Base de estados rápidos 4c9a12f7: catálogo Compose en Partidas, cuatro ranuras,
datos de fecha/tamaño/versión/commit/formato/hash; almacenamiento privado independiente
de savedata, generaciones nuevas, presupuesto de bytes, SHA-256 y publicación atómica.
Backend nativo declarado no disponible; guardar/cargar deshabilitados. Pruebas de
almacenamiento usan bytes sintéticos, no prueban la captura/restauración del juego.
Primer intento de UI 47607206402 falló resolviendo foojay-resolver-convention 1.0.0
antes de compilar. 47607477609 / 5be48919 supera compilación Compose, 27 tests JVM
(8 de estados, 14 de partidas y 5 de recuperación), 6 contratos Python y verificación
byte a byte del runtime original. Artefacto 15969559840 contiene solo resultados.
No hay APK nueva distribuida. Empaquetado alpha03 en preparación con cambios
nativos limitados al GPU Snapdragon, firma existente y reversión desde Configuración.

## Prueba con Automático: carga correcta y cierre en Poseidón

6 de diciembre, ZIP Thor-Diagnostics-20261206-005402.zip, SHA-256
6bc6fee1d06781214fa5432a410d39839b15c2edb40a1c79097887ba62ab35a6.
Alpha02 f61ce103, misma región/versión CUSA01623 01.00, 720p y límite efectivo 60.
El runtime confirma selección `adreno7xx` (preferencia `auto`). El usuario confirma
que cargó correctamente una partida desde el minotauro, observó menor media de FPS y más glitches,
ventilador casi al 90 %, y se congeló a mitad de la batalla con Poseidón.
El log registra dos entradas en el diálogo de carga y carga de una partida manual
con `load job result : 0x0`; esto no verifica la carga de AUTOSAVE ni un savestate.

Sesión 591,182 s (9 min 51,2 s), salida 23 por **otro fallo inmediato**:
`liverpool.cpp:1836 CopyCmdBuffers`, `dcb copy buffer out of reserved space`,
`STOP: GPU library assertion failed`. No aparece ErrorOutOfDeviceMemory en esta
sesión. El fallo previo con TurnipZ fue una reserva Vulkan; ambos siguen abiertos.
No atribuir ambos a una sola causa ni afirmar que el cambio de driver los resuelve.

En fuente candidata UB2 a87b1894 y rama actual, ReserveCopyBufferSpace reserva
2 MiB por vector DCB/CCB; CopyCmdBuffers comprueba capacidad frente a desplazamiento
acumulado más solicitud. SubmitDone reinicia los desplazamientos. El runner oficial
activa GOW3_COPY_GPU_BUFFERS=1. Falta medir capacidad real, solicitud, desplazamiento
y envíos pendientes para determinar por qué se alcanza el límite. El tamaño de
reserva del código no se introduce como una medición real en el informe del ZIP.

117 intervalos: media 47,422 FPS, mínimo 32,6, máximo 60,2, peor frame 168,5 ms.
116 muestras GPU: media 92,919 %, pico 99,3 %. Frente al ZIP anterior (50,887 FPS,
85,445 % GPU), las escenas, carga de partida, duración, temperatura y ventilación
no están controladas: no calcular una pérdida porcentual atribuible al driver.
RAM disponible mínima 3.751 MB decimales, batería 32–35 °C, estado térmico Android 0;
estos datos y el ventilador no identifican la temperatura del SoC ni prueban la causa.

Se amplía el analizador con clasificación DCB/CCB, driver efectivo, resultados de
carga y solicitudes de autoguardado por sesión. Siete pruebas locales correctas;
las dos nuevas fallaron antes del cambio. Reanalizados ambos ZIP: conserva la
clasificación del primero y distingue el segundo. No hay modificación de APK/motor
ni corrección del cierre todavía. No solicitar otra repetición larga sin un cambio
diagnóstico concreto. Guardado rápido THOR-QS-01 conserva su prioridad urgente.

La aclaración del usuario confirma que retomó desde el minotauro y avanzó hasta
mitad de Poseidón: se puede recuperar ese progreso con la partida manual existente.
No es el mismo recorrido del primer ZIP y no demuestra que se haya corregido el
fallo anterior. El guardado rápido sigue siendo una función distinta y urgente.

Analizador actualizado en 62cb4839e8a5f231aea79986ffe5169316d60b89;
[Actions 47605984141](https://github.com/nikalbazu24/gow3_android_daedalus_fork/actions/runs/47605984141)
correcto, siete pruebas verificadas en los logs del job. No recompila una APK idéntica.

## THOR-QS-01 declarado urgente por el usuario

6 de diciembre: el usuario confirma que probará «Continuar» mientras se incorpora
guardado rápido como trabajo urgente, con interfaz y datos propios. Prioridad de 0.4
junto a estabilidad y antes de optimizaciones nuevas. La solicitud se mantiene aunque
funcione el autoguardado. Especificados panel propio, ranura rápida/manuales, metadatos,
integridad, compatibilidad, historial y protocolo de restauración en los documentos
de arquitectura, hoja de ruta y pruebas. Solo diseño/planificación en este cambio;
la captura/restauración nativa sigue pendiente y no existe una nueva APK funcional
con guardado rápido. Siguiente paso técnico: QS-1, prototipo del contrato nativo.

## Prioridad del usuario: retomar cerca del fallo sin repetir el recorrido

6 de diciembre: el usuario solicita guardado rápido antes de continuar el contraste
de controladores. Auditoría sobre d59a03ce: no se encontró una interfaz de captura
y restauración del estado completo en el runtime ni en el launcher. `runtime_savedata.c`
implementa archivos de partidas solicitados por el juego; `SaveManager`/`SaveArchive`
exportan e importan esos archivos, sin guardar CPU, RAM ni recursos Vulkan.

En el ZIP 001515 hay 11 llamadas `Start_AutoSaveHDD`, montajes de AUTOSAVE y escritura
del icono, la última antes del cierre. No hay confirmación del contenido completo
ni prueba de carga: estos mensajes no permiten anunciar «partida guardada».
Primero comprobar si «Continuar»/«Cargar partida» recupera un punto cercano;
pregunta enviada al usuario. Si vuelve al inicio o falla, inspeccionar un respaldo
exportado por el usuario y el log de carga antes de repetir nueve minutos de juego.

Guardado instantáneo pendiente de implementación; no se añadió un botón que solo
copie archivos con ese nombre. El menú lateral no pausa los hilos del motor, así
que tampoco autoriza una copia consistente mientras el juego escribe. Esta auditoría
solo actualiza documentación; alpha02 conserva su APK, motor y partidas.

## Arranque confirmado; cierre Vulkan en minotauro (6 de diciembre de 2026, Chile)

Alpha02 **instala, compila ARM64 y ejecuta el juego en hardware**. ZIP
Thor-Diagnostics-20261206-001515.zip, SHA-256
82a0c60438ff1fe25dbf0fde3df104c9ffcb999b05b48281de461f504cbcb624.
Commit de APK f61ce103, CUSA01623 01.00 desde microSD, Adreno 740, Android SDK 33.
AOT validado en 48.484 ms; sesión de juego 556,591 s. El usuario confirma arranque,
FPS superiores pero inestables, uso de GPU aproximadamente un 2 % menor y glitches
al usar magia y cerca del minotauro. Son observaciones, no una comparación controlada.

**Fallo inmediato confirmado:** `buffer.cpp:152 Create`, `ErrorOutOfDeviceMemory`
al reservar un búfer, seguido de `STOP: GPU library assertion failed` y salida 23.
No es un nuevo fallo de compilación AOT. No hay evidencia suficiente de fuga,
presupuesto Vulkan agotado, fragmentación, tamaño excesivo ni culpabilidad del driver.
La RAM disponible mínima del sistema es 4.192 MB decimales; no mide el presupuesto
de asignación Vulkan. Temperatura de batería 29–32 °C, estado térmico Android 0:
no son temperatura del SoC ni prueba de ausencia de limitaciones térmicas internas.

110 intervalos de FPS: media no ponderada 50,887, mínimo de intervalo 35,2,
máximo 60,2; peor frame reportado 200 ms. 110 muestras GPU: media 85,445 % y
pico 99,6 %, incluyendo menús. El runtime sí aporta p99 de presentación por ventana
(última 50,01 ms), pero no existe un p99 global calculable con estos resúmenes.
720p interno/salida 1280×720; límite/engine/vblank efectivos 60 según runner.
El snapshot inicial tenía engine_fps=120; el runner normalizó a 60, por lo que
el registro efectivo prevalece sobre esa preferencia capturada antes del lanzamiento.

Controlador confirmado por captura y log: **TurnipZ v0.5.0**, ZIP ID
fc60f2012aae6dfafcb6f122641f86e24224d347b37ec00962b81729a8cbeed7.
Siguiente prueba: misma alpha02, mismos ajustes y escena, cambiar solamente a
**Automático** (Turnip v27 R2 incluido para Adreno 740). No borrar cachés/partidas,
no cambiar simultáneamente shaders, resolución ni sincronización. Si parte desde
un checkpoint distinto, registrar la diferencia y no tratarla como comparación idéntica.

Se añade tools/analysis/thor_diagnostics.py: análisis reproducible, solo lectura,
sin extraer ZIP y sin copiar rutas privadas al informe. Pruebas de clasificación,
separación de sesiones y métricas ausentes/per-window en workflow propio; no recompila
una APK idéntica. Alpha02 queda como referencia hasta obtener el contraste físico.
Analizador y documentación: commit 6d46b6671d3b381aaac0ab5f9f5d04e26cd2346e;
[Actions 47603011936](https://github.com/nikalbazu24/gow3_android_daedalus_fork/actions/runs/47603011936)
correcto, 4 pruebas de regresión verificadas en los logs del job. La APK de la prueba
física sigue siendo f61ce103; no se ha producido otra versión del motor.

Referencias técnicas:
- https://docs.vulkan.org/refpages/latest/refpages/source/vkAllocateMemory.html
- https://docs.vulkan.org/refpages/latest/refpages/source/VK_EXT_memory_budget.html
- https://github.com/AlexSanz0902/turnip-sd865-z/releases/tag/v0.5.0
  El autor declara validación oficial de TurnipZ 0.5.0 en Eden y trabajo limitado
  sobre glitches; eso justifica el contraste, no demuestra que cause este fallo.

## Corrección alpha02 (5 de diciembre de 2026, Chile)

**Fallo alpha01 confirmado en hardware:** el ZIP Thor-Diagnostics-20261205-225935.zip
de la APK 32c80eec registra `THOR_AOT_EXCEPTION stage=runtime-install` a los 856 ms:
`Runtime archive is incomplete: executable gow3port/arm64/bin/gow3-aot-host-check`.
SHA-256 del ZIP: 81850bf6329b710403f7959c31b07a6a59e40368813c9c0d0552202cdff206dd.
El sistema reporta fabricante AYN, modelo AYN Thor, SDK 33; conservar estos datos
observados sin inferir de ellos el modelo comercial ni cambiar el objetivo del proyecto.
La instalación falla antes de consultar eboot.bin, iniciar el runner o compilar AOT.
Este ZIP no permite atribuir el fallo a microSD, driver, región o renderer.

El launcher moderno exige un helper separado; los dos payloads oficiales 3.0.0
ejecutan el mismo control mediante `gow3-probe --aot-host-check`. Alpha02 selecciona
ese contrato únicamente para los SHA-256 oficiales conocidos, verifica además
los hashes del runner y probe instalados, y conserva la exigencia del helper
separado para cualquier otro payload. Ningún control CPU, ABI, firma o hash se omite.
Todos los bytes nativos y scripts de la APK siguen siendo los originales.

La prueba nueva ejecuta RuntimeInstaller con los payloads reales de la APK oficial
(tar del host y stubs mínimos de Android). **Antes de la corrección: 2/2 fallan con
la misma excepción del dispositivo. Después: 2/2 correctas**, incluyendo instalación,
repetición, reparación de runner/probe, rechazo de contratos desconocidos, permisos,
bibliotecas ausentes y checksum corrupto, preservando partidas/configuración sintéticas.
También pasan las dos pruebas existentes de instalación Bionic/Linux.
La suite anterior no ejecutaba el instalador contra esos payloads; ese vacío queda
cubierto en CI. No se ejecuta código ARM64 ni el juego en el host.

VersionCode 40002, versión 0.4.0-alpha02, mismo applicationId y certificado que
alpha01: instalar como actualización sin desinstalar ni borrar datos.

**APK compilada y verificada:** commit f61ce103351a412330378dd4f081e52a1ae260b6,
[Actions 47596444487, intento 2](https://github.com/nikalbazu24/gow3_android_daedalus_fork/actions/runs/47596444487).
El intento 1 pasó las 20 pruebas del host y falló resolviendo el complemento
foojay-resolver-convention 1.0.0 de Gradle. El reintento del mismo commit terminó
correctamente, sin modificar dependencias ni omitir controles.

- **48 pruebas correctas:** 18 del host + 2 con payloads oficiales + 28 JVM.
  Los XML JVM contienen 0 fallos, 0 errores y 0 omitidas.
- APK Thor-0.4.0-alpha02-Independent.apk, 190.426.536 bytes;
  SHA-256 **7dc06cc8ee346fc3f865e7e4598fc1192ef90c7fe4a11377061f5796261d6e89**.
- Certificado conservado:
  6e8871a4311d5c35d2dd04fdc7059c444359d618f053de4724f6f341b0179279.
- Artefacto APK **15964769654**, ZIP SHA-256
  097786b0698c8d8d30eb10d255b4fad1fcae292889c8c62c9b2531bd4c73952c.
  Resultados JVM **15965371269**, ZIP SHA-256
  2e45430536a62c68bab068035dc77a3a3c6aff61decac45ae5969f0cb88047d9.
- Artefactos descargados: hashes, identidad, versión, firma fijada e igualdad de
  bytes nativos verificados. Las pruebas de instalación se incluyen junto a la APK.

La prueba del 6 de diciembre confirma instalación, AOT e imagen; el cierre Vulkan
queda documentado en la sección vigente. El fallo histórico de 0.3 sigue sin confirmarse con un ZIP de
aquella versión; la corrección actual se fundamenta en evidencia de alpha01.

## Historial de recuperación 0.4 alpha01 (5 de diciembre de 2026, Chile)

Alpha01 queda sustituida para pruebas de arranque: la validación automatizada de
esa entrega fue insuficiente para detectar la incompatibilidad documentada arriba.
Los identificadores y resultados siguientes se conservan como trazabilidad histórica.

Rama de trabajo: `thor/independent-edition`, basada en `thor/command-center`
`9b1aebed267a76918d3352aec2d52cb9435a7212`. La rama `android` no se modifica.
El empaquetador de 0.3 parte de otra historia mucho más antigua; no se debe
fusionar ciegamente con el launcher moderno ni reconstruir su motor como UB2.

| Rama auditada | HEAD |
|---|---|
| thor/development | baa1809ee20aa6dd815eb11766a5cfdc843aec77 |
| thor/experiment-01 | e287183e823d28d74035b36953a4bd05b4c157af |
| thor/command-center | 9b1aebed267a76918d3352aec2d52cb9435a7212 |
| thor/render-optimization | 70a3eb6e7c8597aa68516bdfbb9f076a2a703611 |

Se verificaron metadatos, jobs, logs y artefactos de Actions:
- UB2 recovery: run 47586782971, artifact 15960399384. Fuente candidata
  a87b1894d4ddb8c424aa160bc679dd196f6313ea; 8.684 exportaciones preservadas.
- APK 0.3: run 47590800041, artifact 15962114434. SHA-256 del ZIP:
  caae664526a7880e67eeecf17c14ed49c3f33c0d7691a1795e8f86496fe902e2.
- APK inspeccionada: paquete com.gow3.android.bionic.ub2, versión 3.0.0 - Bionic,
  versionCode 2010843. Certificado Thor: 2c49aa1faf0cd680312152b0d7eca661f18e6b81f8552a11cbaa7a8584610168.
- Comparación binaria con APK oficial: solo cambian libgow3gpu.so y
  run-bionic.sh del payload Snapdragon. Payload Mali sin cambios.

## ARM64: diagnóstico abierto

El usuario informa que 0.3 falla antes del juego. El ZIP de dispositivo anterior
(14:32 del 5 de diciembre) sí contiene `UB2_AOT_EXIT code=0 validated=true`
para CUSA01623 01.00 y ejecución del juego. **No corresponde al fallo nuevo**.
Falta el ZIP exportado inmediatamente después del fallo de 0.3.

El host-check ejecutado por el runner original usa gow3-probe, que carga
bibliotecas nativas: un fallo previo al juego no excluye al renderer, pero los
controles de símbolos tampoco prueban que el renderer sea culpable. No atribuir
la causa sin stderr/código real. Revisar instalación, acceso microSD, linker,
preparación de imagen, parches regionales, compilador y validación de caché.

0.4 usa una referencia limpia: todos los assets/JNI/runtimes oficiales de 3.0.0
son idénticos byte a byte, sin prewarm ni render experimental. La comprobación
completa de bytes es más fuerte que comparar solo símbolos de estos binarios.
Los cambios de launcher y las pruebas quedan separados en commits.

## Coordinación

Automatización `Continuidad Thor` (6b149b67419c8191b75d4b424ae19e31) actualizada
al objetivo 0.4 y pausada mientras se aísla el cierre de alpha02 en hardware.
Antes de reactivarla, comprobar que ninguna sesión está editando la rama.
No ejecutar builds idénticos en paralelo. El éxito de CI no equivale a
funcionamiento en Odin 2 Portal ni demuestra mejoras de FPS.

## Validación de recuperación

- Run 47593833490: falló al empaquetar JNI duplicado. El staging ahora verifica
  los bridges presentes en el repositorio contra el original y evita duplicarlos.
- Run 47594172545, commit 160e57843b749027583d1992f989060125b12800:
  compilación y 28 pruebas JVM correctas (0 fallos, 0 omitidas). Artefacto APK
  15963977264; resultados de pruebas 15964057057.
- APK inicial firmada: applicationId com.thor.gow3.android, código 40001,
  versión 0.4.0-alpha01; SHA-256
  9232b1e3f2ad0a66f248a8230b2fe729b52afe99edffb24f83f300829f382e36.
- Verificados firma, alineación de 16 KB, identidad, hashes, ausencia de archivos
  de juego e igualdad byte a byte de todos los componentes nativos con el original.
- Certificado independiente fijado en tools/thor/independent-certificate.sha256:
  6e8871a4311d5c35d2dd04fdc7059c444359d618f053de4724f6f341b0179279.
- Compilación final **correcta**: [run 47594794477](https://github.com/nikalbazu24/gow3_android_daedalus_fork/actions/runs/47594794477),
  commit **32c80eec4dd228339ed700579d8712d886c968fb**. Incluye los últimos
  diálogos en español y el certificado fijado. Este es el commit dentro de la APK;
  posteriores cambios solo de documentación no alteran el binario entregado.
- **44 pruebas correctas:** 16 del host (traducción, selección de runtime,
  integridad y AOT con fixtures sintéticos) + 28 JVM (logs, partidas y diagnóstico).
  Resultados XML inspeccionados: 0 fallos, 0 errores y 0 omitidas.
- APK final: Thor-0.4.0-alpha01-Independent.apk, 190.426.536 bytes.
  SHA-256 **e64199eb4635b6a2b75d61cc0900551759c15a9285ece2a5b26577b518903b47**.
  Certificado idéntico al fijado. applicationId, etiqueta y actividad lanzadora
  comprobados dentro del artefacto; motor/JNI/drivers/scripts originales intactos.
- Artefacto final APK **15963559067**, ZIP SHA-256
  c81fc1d2ee57579ce342a0a299db09de8bfff87b77a23f0d3282cf3c032da6ec;
  disponible en Actions hasta 5 de enero de 2027. Resultados **15964790359**,
  ZIP SHA-256 10c068bd73ab856116bcc189a1f3900a0d4484f75c8bd69dc418503ba47a156b.
  Ambos ZIP descargados y sus hashes comprobados; APK final preparada para entrega.
- Rama principal android verificada sin cambios:
  c09b82fbea4415490b7f19c5053cf7f84d1f9e2f.

Pendientes: coexistencia física, arranque CUSA01623/microSD y revisión visual/control
físico. No se ha probado en hardware. No se ha medido rendimiento nuevo.
