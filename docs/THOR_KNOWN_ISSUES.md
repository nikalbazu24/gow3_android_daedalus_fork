# Problemas conocidos

- **Pruebas de Android:** la base 7ac33491 reproducía los ocho fallos de los
  checks 47609629039 y 47609629084. Se actualizaron los contratos de drivers,
  FEX/x86, cámara GSR2, controles, idioma, carga de trabajo y versión. Resultado
  local: 180 aprobadas con Unicorn ARM64 disponible. La biblioteca nueva
  pasó la verificación ABI. Sigue pendiente la validación en el Odin.

- **Copias de comandos:** alpha03 pasó el ABI para la primera arena de bloques.
  Ahora también se reutilizan los huecos y se liberan bloques no utilizados
  por el lote actual cuando la reserva está llena. Las dos regresiones se
  reproducen en el host sobre la versión anterior y pasan con la corrección.
  El candidato ARM64 pasó sus pruebas de compatibilidad y su arena pasó bajo
  QEMU. Pendiente comprobar en el Odin el cierre observado en Poseidón.
- **Guardado rápido parcialmente preparado:** catálogo y almacenamiento en código,
  sin captura/restauración nativa. Botones deshabilitados; no hay estados del juego.
  Falta vista previa, control de savedata y validar en Android la sincronización
  de los directorios ante pérdida eléctrica. Los tests sintéticos solo validan
  la capa de archivos.

- **THOR-QS-01 — URGENTE, guardado rápido pendiente:** prioridad explícita del usuario,
  con interfaz y metadatos propios especificados en THOR_ARCHITECTURE.md. Todavía
  no implementado ni disponible en alpha02. El runtime actual no ofrece captura/restauración
  completa conectable al launcher. El usuario necesita evitar repetir el recorrido
  del minotauro. El usuario y ZIP 005402 confirman carga de una partida manual;
  no es prueba de carga del AUTOSAVE ni de restauración de un estado completo.
  Exportar un respaldo no guarda el instante actual; no presentar ambas funciones
  como equivalentes ni copiar archivos durante escrituras activas.

- **P0 vigente: cierre Vulkan al minotauro.** Alpha02 arranca y juega 556,591 s,
  luego falla una asignación de búfer con ErrorOutOfDeviceMemory y salida 23.
  Controlador de esa prueba: TurnipZ v0.5.0. La instrumentación preparada
  registra solicitud, tipo de búfer y estadísticas por heap en caso de fallo.
  La causa de la asignación fallida sigue abierta. El contraste con automático
  también termina en un cierre, pero por una comprobación distinta del motor.
- **P0 vigente: capacidad de copia DCB al combatir con Poseidón.** ZIP 005402,
  controlador automático/adreno7xx, 591,182 s: CopyCmdBuffers rechaza una copia
  que excede la capacidad reservada. La fuente reserva 2 MiB por vector DCB/CCB;
  no hay contadores de capacidad/desplazamiento/solicitud en el log del dispositivo.
  No equivale a falta de memoria Vulkan ni autoriza eliminar la comprobación.
- **Glitches:** usuario los observa al usar magia y cerca del minotauro; aún falta
  clasificar el defecto visual. Con el controlador incluido informa más glitches. No hay
  evidencia suficiente para cambiar los valores por defecto. Los interruptores
  de compatibilidad permiten comprobar cada ajuste por separado.

- **P0: alpha01 no instala el runtime.** Confirmado en el ZIP de las 22:59:
  exige un host-check separado que la APK oficial integra en gow3-probe.
  Corregido en el código de alpha02 mediante contratos y hashes específicos;
  reproducido antes y superado después en pruebas con ambos payloads reales.
  Arranque del juego confirmado con alpha02 el 6 de diciembre; este bloqueo está cerrado.

- **Histórico: ARM64 0.3 falla en Odin.** Causa de esa versión sin confirmar: falta
  log de esa prueba. Alpha02 ya arranca en hardware con runtime original; no inferir
  retrospectivamente que el problema de 0.3 era el mismo del instalador alpha01.
- **P0: coexistencia 0.3 imposible:** comparte applicationId con Daedalus y tiene
  otra firma. 0.4 introduce com.thor.gow3.android; requiere instalación separada.
- **No migración automática:** seleccionar de nuevo carpetas/permisos/controlador.
  Importar partidas mediante ZIP explícito; jamás leer el sandbox de Daedalus.
- **Localización:** recursos XML y diccionario Java cubiertos; revisar errores
  dinámicos y herramientas avanzadas. Los logs nativos permanecen originales
  para preservar análisis automatizado; las licencias no se traducen.
- **Métricas:** FPS por intervalo, peor frame y carga/frecuencia GPU solo si el
  runtime los registra. Hay p99 de presentación por ventana en logs nativos;
  no hay frametimes individuales, p99 global ni 1% lows fiables.
  Temperatura de batería no es temperatura de SoC; corriente es del dispositivo.
  No se infieren CPU por núcleo, VRAM ni consumo exclusivo del juego.
- **Firma experimental nueva:** 0.4 tiene su propia clave de prueba (no comercial).
  Huella de la primera firma fijada en Git. Si se pierde la caché de clave,
  CI debe detenerse; no cambiar certificado silenciosamente.
- **Validación física parcial:** arranque, microSD, juego y carga manual confirmados;
  faltan revisión completa de controles/accesibilidad/orientación y regresiones de
  actualización conservando datos. Ninguna sesión demuestra estabilidad prolongada.
