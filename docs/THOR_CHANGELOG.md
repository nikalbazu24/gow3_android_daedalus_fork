# Cambios de Thor

## 6 de diciembre — candidato de estabilidad y base de estados rápidos

- Rama thor/stability-quicksave: arenas DCB/CCB acotadas de dirección estable con
  diagnósticos y reversión legacy, probadas con sanitizadores del host.
- Baseline ARM64 reconstruido conserva los 8.684 símbolos. Candidato inicial
  bloqueado por Clang y luego por un destructor exportado ausente; corregido el
  constructor y conservado el layout original de GpuQueue. d9fe0475 supera
  ARM64 y los 8.684 símbolos en 47608709666; artefacto 15970568279 fijado por hash.
- UI compilada; 27 pruebas JVM correctas. No equivalen a guardar/restaurar el juego.
- Catálogo de cuatro ranuras y metadatos, publicación atómica por generaciones,
  validación de integridad/compatibilidad y rechazo de enlaces simbólicos.
- Backend de estados completos aún ausente; no se habilita guardar/cargar ni se
  declara un aumento de FPS o una solución de los glitches. Sin APK entregada todavía.

## 6 de diciembre — carga validada y fallo DCB en Poseidón

- Usuario y ZIP 005402 confirman carga manual; controlador efectivo adreno7xx/auto.
- Cierre a los 591,182 s por capacidad de copia DCB, diferente del fallo de reserva
  Vulkan previo. Menor FPS y más glitches comunicados; escenas no comparables.
- Analizador distingue ambos fallos y registra driver/carga/autoguardado por sesión.
  Siete pruebas locales correctas y reanálisis de ambos ZIP; no modifica el motor/APK.
- Documentado límite de reserva y riesgo de invalidar spans al ampliar vectores;
  queda pendiente instrumentación y corrección nativa con controles ABI completos.

## 6 de diciembre — guardado rápido elevado a urgente (especificación)

- THOR-QS-01 incorporado a 0.4 por solicitud explícita, junto a estabilidad y antes
  de nuevas optimizaciones. No depende de que funcione o no «Continuar».
- Definidos interfaz Thor propia, ranura rápida y manuales, vista previa, fecha,
  tamaño, historial, compatibilidad, formato de metadatos y protección de partidas.
- Trabajo dividido en contrato nativo, almacenamiento, UI e integración; criterios
  de prueba incluyen restaurar tras cerrar el proceso y sobrevivir a escrituras fallidas.
- Sin implementación del guardado completo ni nueva APK en este cambio documental.

## 6 de diciembre — auditoría de guardado rápido (sin nueva APK)

- Solicitud prioritaria del usuario: retomar cerca del minotauro tras un cierre.
- Identificadas 11 solicitudes de autoguardado; carga y progreso aún sin confirmar.
- Documentada la ausencia de un contrato de estado completo y el hecho de que
  abrir el menú no detiene las escrituras del motor. Guardado rápido no implementado.
- Protocolo actualizado para comprobar «Continuar» antes de repetir el recorrido;
  motor, aplicación y partidas sin cambios en esta auditoría.

## 6 de diciembre — validación física de alpha02 y diagnóstico

- Arranque, acceso microSD CUSA01623 y compilación ARM64 confirmados.
- Registrado cierre tras 9 min 16,6 s por fallo de asignación de búfer Vulkan;
  glitches con magia/minotauro y controlador TurnipZ v0.5.0 identificados.
- Analizador de ZIP reproducible y pruebas separadas de la compilación APK.
- Alpha02 conserva su APK/commit y firma. No se declara una mejora comparativa
  de rendimiento ni una solución del cierre antes del contraste físico.

## 0.4.0-alpha02 — corrección compilada; nueva prueba física pendiente

- Corrige la incompatibilidad comprobada entre RuntimeInstaller y el host-check
  integrado en los payloads oficiales Snapdragon/Mali; conserva el helper separado
  para otros contratos y verifica hashes de probe y runner para la referencia oficial.
- Dos pruebas con payloads reales reproducen el fallo de alpha01 y verifican la
  corrección, reparación y conservación de datos. Recuperadas además las pruebas
  existentes de instalación Bionic/Linux, agregadas a CI.
- Código de versión 40002 para actualizar alpha01 con la misma firma y datos.
- Sin cambios nativos, gráficos, de permisos o de rutas del juego.
- Compilación firmada del commit f61ce103; Actions 47596444487 intento 2,
  artefacto 15964769654. 48 pruebas correctas, firma e integridad verificadas.

## 0.4.0-alpha01 — fallo de instalación confirmado; sustituida por alpha02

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
