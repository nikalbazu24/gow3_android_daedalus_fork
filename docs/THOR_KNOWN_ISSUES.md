# Problemas conocidos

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
  runtime los registra. No hay frametimes individuales ni 1% lows fiables.
  Temperatura de batería no es temperatura de SoC; corriente es del dispositivo.
  No se infieren CPU por núcleo, VRAM ni consumo exclusivo del juego.
- **Firma experimental nueva:** 0.4 tiene su propia clave de prueba (no comercial).
  Huella de la primera firma fijada en Git. Si se pierde la caché de clave,
  CI debe detenerse; no cambiar certificado silenciosamente.
- **Sin validación física todavía:** microSD, permisos, controles, accesibilidad,
  orientación y actualización conservando datos requieren Odin.
