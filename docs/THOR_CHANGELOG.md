# Cambios de Thor

## 0.4.0-alpha01 — recuperación experimental, pendiente de hardware

- Paquete independiente com.thor.gow3.android; capacidades Bionic/AOT explícitas.
- Runtime/JNI/driver original 3.0.0 conservado byte a byte para aislar regresiones.
- Diagnóstico AOT desde la instalación; errores y salida real sobreviven al reemplazo.
- Respaldo de partidas obligatorio antes de reemplazar; confirmación explícita e
  inspección de rutas también en la segunda lectura del ZIP.
- Español predeterminado, recursos completos y diccionario Java; idioma del juego
  independiente. Identidad Thor grafito/ámbar, diez secciones y modo sencillo.
- Exportación con JSON de dispositivo/configuración, versión, commit y logs tempranos.
- Pruebas de integridad, aislamiento, traducción, exportación temprana y partidas.
- APK compilada y firmada; 16 pruebas del host y 28 JVM correctas. Certificado independiente
  fijado para impedir una rotación silenciosa en futuras actualizaciones.
- Entrega experimental: commit 32c80eec4dd228339ed700579d8712d886c968fb,
  Actions 47594794477, artefacto 15963559067; trazabilidad completa en el estado.
- Sin resultados de hardware ni mejoras de rendimiento declaradas.

## Historial conservado

0.1: shader prewarm. 0.2: Command Center. 0.3: fullscreen clear experimental,
recuperación de fuente UB2 y controles ABI. Consultar las notas previas por etapa;
no reescribir la historia como si esos controles probaran funcionamiento en hardware.
