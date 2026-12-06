# Thor — estado verificable

## Recuperación 0.4 (5 de diciembre de 2026, Chile)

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

Automatización `Continuidad Thor` (6b149b67419c8191b75d4b424ae19e31) pausada
mientras esta sesión modifica la rama. No ejecutar builds idénticos en paralelo.
Actualizar el objetivo antes de reactivarla. El éxito de CI no equivale a
funcionamiento en Odin 2 Portal ni demuestra mejoras de FPS.

## Pendiente de validación

Compilación de la nueva APK y pruebas JVM, inspección del artefacto firmado,
coexistencia física, arranque CUSA01623/microSD y revisión visual/control físico.
No se ha probado en hardware. No se ha medido rendimiento nuevo.
