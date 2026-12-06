# Protocolo de prueba Thor

## Recuperación 0.4 (antes de medir FPS)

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

## Rendimiento (solo tras aceptar recuperación)

Comparar Daedalus, referencia Thor y un único experimento por APK. Mantener escena,
resolución 720p, driver, ajustes, estado de caché, modo de energía, ventilación,
temperatura inicial, duración y método de medición. Registrar calentamiento
separado del segmento medido. Tres repeticiones por variante; después evaluar 1080p.
Separar FPS reales, fotogramas generados, resolución y fidelidad. No llamar
percentil de frametime a un percentil de promedios de FPS. No afirmar mejoras sin datos.
