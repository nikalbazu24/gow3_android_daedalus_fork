# Hoja de ruta Thor

Consultar THOR_PROJECT_STATUS.md antes de continuar. Conservar docs/THOR_PERFORMANCE.md,
THOR_EXPERIMENT_01.md, THOR_COMMAND_CENTER.md y las notas históricas de integración.

Actualización física 6 de diciembre: carga manual confirmada y contraste de driver
realizado. Automático muestra más glitches según el usuario y termina en Poseidón
por límite de copias DCB, distinto de la reserva Vulkan fallida con TurnipZ. Próximo
trabajo de estabilidad: validar el candidato de bloques estables y sus contadores
en ARM64/ABI y después hardware, conservando los controles. No repetir pruebas largas idénticas ni promover Automático
como solución. THOR-QS-01 sigue urgente e independiente de esta carga manual correcta.

## THOR-QS-01 — URGENTE: guardado rápido con interfaz y datos propios

Prioridad explícita del usuario, confirmada el 6 de diciembre de 2026. Pertenece a
0.4 y se atiende junto al cierre Vulkan, antes de nuevas optimizaciones de rendimiento.
Objetivo: guardar un instante de juego y restaurarlo tras cerrar/reabrir el proceso,
para retomar cerca de un fallo sin repetir el recorrido. El resultado de «Continuar»
no elimina esta solicitud. No hay fecha ni versión de entrega garantizada todavía.

| Trabajo | Estado | Criterio de aceptación |
|---|---|---|
| QS-0 Auditoría de capacidades | Completado | Runtime actual sin API de estado completo; límites documentados |
| QS-1 Contrato nativo y prototipo | Pendiente; siguiente desarrollo | Captura coherente y restauración en proceso nuevo; identificar recursos no serializables y bloqueos |
| QS-2 Formato y almacenamiento | Base implementada; 8 pruebas JVM correctas | Metadatos, integridad, publicación atómica, recuperación de escritura interrumpida y generaciones previas conservadas |
| QS-3 Interfaz propia | Catálogo implementado; acciones deshabilitadas | Guardar/cargar, ranuras, vista previa, fecha, tamaño, compatibilidad y manejo con mando |
| QS-4 Integración y validación | Pendiente | Guardar antes de magia/minotauro, terminar el proceso y recuperar imagen, controles, audio y progreso sin dañar partidas |

QS-2 y QS-3 pueden prepararse mientras se investiga QS-1. La capacidad nativa es
obligatoria para habilitar guardar/cargar; una maqueta o una copia de AUTOSAVE no
cierra el trabajo. Diseño y campos: THOR_ARCHITECTURE.md; pruebas: THOR_TEST_PROTOCOL.md.
Mantener commits y experimento separados de gráficos, conservando alpha02 de referencia.

| Etapa | Entrega | Condición de avance |
|---|---|---|
| 0.4 Independent Edition | ARM64 recuperado, coexistencia, español, UI, diagnóstico y guardado rápido urgente en investigación | APK íntegra y prueba real Odin; guardado completo solo declarado tras restauración validada |
| 0.5 Adreno Optimization | Experimentos Adreno 740, revisar GSR2 ya existente | Baseline 720p reproducible, una variable por prueba |
| 0.6 Memory Engine | Búferes, texturas y transferencias | Sin corrupción ni regresión de memoria |
| 0.7 Vulkan Optimization | Render y sincronización | Restaurar 0.3 solo como experimento aislado |
| 0.8 Thermal & Power | Estabilidad sostenida | Sensores disponibles y protecciones intactas |
| 0.9 Shader Cache & Full HD | Cachés y pruebas 1080p | Comparar misma calidad y distinguir escalado |
| 1.0 Stable Edition | Consolidación | Hardware, continuidad de firma, respaldo y regresiones |

0.4: no continuar con optimizaciones del motor hasta recuperar el arranque.
Se permite avanzar en traducción, pruebas, accesibilidad y documentación.

6 de diciembre: arranque recuperado con alpha02. La prioridad de 0.4 pasa a
estabilidad: cierre de asignación Vulkan en la escena del minotauro y glitches
con magia. Se adelanta el diagnóstico de memoria por tratarse de un bloqueo real,
sin declarar implementada la etapa 0.6. Antes de modificar el motor se compara
TurnipZ 0.5.0 con el controlador incluido, conservando binarios y ajustes de alpha02.

Prioridad posterior del usuario: facilitar la reanudación antes de repetir la prueba.
Comprobar primero el autoguardado existente mediante «Continuar». Investigar la carga
si obliga a volver al inicio. Guardado completo en cualquier instante: pendiente,
requiere soporte nativo y validación de restauración; no se considera implementado
mediante exportación/importación de archivos. Mantener esta investigación aislada
de cambios de gráficos y no exigir otro recorrido largo antes de comprobar la carga.
