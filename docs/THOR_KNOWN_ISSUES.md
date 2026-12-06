# Problemas conocidos

- **THOR-QS-01 — URGENTE, guardado rápido pendiente:** prioridad explícita del usuario,
  con interfaz y metadatos propios especificados en THOR_ARCHITECTURE.md. Todavía
  no implementado ni disponible en alpha02. El runtime actual no ofrece captura/restauración
  completa conectable al launcher. El usuario necesita evitar repetir el recorrido
  del minotauro. Hay 11 solicitudes de autoguardado en el log, pero falta probar
  «Continuar» y verificar el contenido de la partida si esa carga no recupera progreso.
  Exportar un respaldo no guarda el instante actual; no presentar ambas funciones
  como equivalentes ni copiar archivos durante escrituras activas.

- **P0 vigente: cierre Vulkan al minotauro.** Alpha02 arranca y juega 556,591 s,
  luego falla una asignación de búfer con ErrorOutOfDeviceMemory y salida 23.
  Causa de la asignación fallida todavía abierta; no confundir con falta de RAM
  total. Controlador de esa prueba: TurnipZ v0.5.0. Contraste con automático pendiente.
- **Glitches:** usuario los observa al usar magia y cerca del minotauro; aún falta
  clasificar el defecto visual y reproducirlo con el controlador incluido. No hay
  evidencia suficiente para desactivar shaders asíncronos o readback por defecto.

- **P0: alpha01 no instala el runtime.** Confirmado en el ZIP de las 22:59:
  exige un host-check separado que la APK oficial integra en gow3-probe.
  Corregido en el código de alpha02 mediante contratos y hashes específicos;
  reproducido antes y superado después en pruebas con ambos payloads reales.
  Arranque del juego confirmado con alpha02 el 6 de diciembre; este bloqueo está cerrado.

- **P0: ARM64 0.3 falla en Odin.** Causa sin confirmar: falta log de esa prueba.
  Referencia 0.4 compilada con runtime original y registros tempranos persistentes;
  todavía no hay resultado de arranque en el dispositivo.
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
- **Sin validación física todavía:** microSD, permisos, controles, accesibilidad,
  orientación y actualización conservando datos requieren Odin.
