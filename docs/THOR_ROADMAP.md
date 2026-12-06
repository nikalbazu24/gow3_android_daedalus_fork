# Hoja de ruta Thor

Consultar THOR_PROJECT_STATUS.md antes de continuar. Conservar docs/THOR_PERFORMANCE.md,
THOR_EXPERIMENT_01.md, THOR_COMMAND_CENTER.md y las notas históricas de integración.

| Etapa | Entrega | Condición de avance |
|---|---|---|
| 0.4 Independent Edition | ARM64 recuperado, coexistencia, español, UI y diagnóstico | APK íntegra y prueba real Odin |
| 0.5 Adreno Optimization | Experimentos Adreno 740, revisar GSR2 ya existente | Baseline 720p reproducible, una variable por prueba |
| 0.6 Memory Engine | Búferes, texturas y transferencias | Sin corrupción ni regresión de memoria |
| 0.7 Vulkan Optimization | Render y sincronización | Restaurar 0.3 solo como experimento aislado |
| 0.8 Thermal & Power | Estabilidad sostenida | Sensores disponibles y protecciones intactas |
| 0.9 Shader Cache & Full HD | Cachés y pruebas 1080p | Comparar misma calidad y distinguir escalado |
| 1.0 Stable Edition | Consolidación | Hardware, continuidad de firma, respaldo y regresiones |

0.4: no continuar con optimizaciones del motor hasta recuperar el arranque.
Se permite avanzar en traducción, pruebas, accesibilidad y documentación.
