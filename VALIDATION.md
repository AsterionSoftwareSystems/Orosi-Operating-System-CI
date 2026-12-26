# Estado de validación

Candidato independiente para pruebas. Sin incorporación a 1062.20. Sin despliegue en Orosi.

## Referencia observada directamente

Windows 11, compilación 26100. Lenovo 21CCS4FT00. Microsoft.Windows.Photos 2608.1401.21.0. JPEG local de 3840 × 2400. Archivo C:\Windows\Web\Wallpaper\ThemeA\img20.jpg.

| Fotos de Microsoft | Criterio aplicado en Orosi |
|---|---|
| Explorer abrió una ventana oscura. Captura aproximada de 948 × 539. | Ventanas independientes, redimensionables y compatibles con Explorer. |
| Nombre centrado, acciones arriba. Zoom y navegación abajo. | Separar comandos, imagen y navegación. |
| Ajuste inicial del 29 %. Panel lateral redujo al 23 %. | Recalcular ajuste conservando proporciones. |
| El panel mostró nombre, fecha, dimensiones y tamaño. | Inspección lateral sin modificar originales. |
| Menú contextual y desbordamiento. Ctrl+C, Ctrl+Mayús+C, F y F5. | Atajos compartidos y acciones accesibles. |
| F mostró una única miniatura al abrir desde Explorer. | Orosi enumera la carpeta independientemente. |

La referencia tuvo procesos reutilizados. No se extrajeron recursos propietarios. Sin uso de ReactOS.

Estudio de referencia todavía parcial. Quedan gestos, panorámica, multimonitor, escalado real, tema claro, pantalla completa, errores, múltiples documentos y colecciones masivas.

## Comprobaciones Windows

- Interacción real con Orosi x64. Ventana vacía, selector y cancelación. Apertura mediante argumento, dos ventanas, cambio de foto, panel, rotación, 100 %, pantalla completa, presentación, salida y temas. Verificación visual del modo software.
- CTest genera imágenes sintéticas. Comprueba ICO, BMP, PNG, JPEG, GIF y TIFF. Incluye alfa, truncamiento, EXIF, ICC, cambio de página y temporización GIF. JPEG grande de 9000 × 4000.
- Pruebas nativas con ventana oculta. Verifican cambios rápidos, miniaturas, zoom, desplazamiento, selección de página, recuperación y renderizado software. Diseño simulado entre 96–192 DPI. Renombrado aislado con protección de rutas y colisiones.
- Integración probada en clave temporal. Acceso directo en carpeta temporal. Sin cambios de aplicación predeterminada.
- En la sesión x64 se abrió una copia sintética desde el selector. Renombrado verificado con espacios y acentos. Ctrl+L abrió la carpeta correcta. Abrir con mostró el selector del sistema. No quedó acreditada la transferencia final a otra aplicación.
- Se pegó la ruta copiada para comprobarla. El portapapeles CF_DIBV5 coincidió con los 64 × 96 píxeles decodificados. Zoom manual al 1800 %. La rueda lo elevó al 2160 %.
- Arrastre OLE real en arnés local. El origen utilizó SHDoDragDrop con IDataObject de Shell. El lienzo del visor abrió el BMP. Resultado 0x00040100 y efecto COPY. No se arrastró desde Explorer.
- Supr y Entrar cancelaron inicialmente. Tras confirmar, la copia sintética apareció en Papelera. El visor pasó al siguiente archivo. Recuperación mediante Shell a la carpeta original. SHA-256 idéntico antes, dentro y después de Papelera, `93B8980B3D13A3B72A5EF239EE09324EA53BAAA4EE21C5DE9D3DF756D6EEEEA5`.
- Prueba de edición x64 con JPEG de 3840 × 2400. El recorte manual generó PNG de 2421 × 1709. SHA-256 original sin cambios. Se verificaron Ctrl+Z, Ctrl+Y y Ctrl+S. Sobre la copia se aplicaron giro, saturación y proporción 4:5. Entrar canceló la sobrescritura. Confirmar produjo 1709 × 2136.
- Las pruebas nativas cubren orden de píxeles, ambos volteos, ángulo fino, contraste, brillo, saturación, alfa y relaciones de aspecto. Verifican exportación y reemplazo de PNG/JPEG. Rechazan colisión, archivo modificado y recorte inválido.
- Pendientes de validación real, instalación, desinstalación, lector de pantalla, alto contraste, múltiples monitores, entrada táctil, GPS y metadatos adicionales.

## Aislamiento del consumo de CPU

Prueba A/B/A en Windows 11 26100. Mismo proceso x64 instrumentado, PID 22560. Misma ventana vacía y visible. Se midieron tiempos de proceso mediante GetProcessTimes. Se contaron mensajes por segundo en la ventana, lienzo y botones. Instrumentación exclusiva del diagnóstico local. Sin telemetría en los ejecutables distribuidos.

| Intervalo de 13 segundos | CPU del proceso | WM_GETOBJECT | WM_PAINT | WM_DRAWITEM |
|---|---:|---:|---:|---:|
| Computer Use activo | 2843 ms | 6573 | 0 | 0 |
| Sesión de inspección cerrada | 0 ms medidos | 0 | 0 | 0 |
| Inspección reactivada | 3313 ms | 10499 | 0 | 0 |

El pico se reprodujo al inspeccionar accesibilidad. Desapareció al cerrar esa sesión. El coste se contabiliza dentro del visor al responder consultas externas. No hubo repintados en esos intervalos. La medición no caracteriza navegación, edición ni GIF. No se desactivó accesibilidad para reducir consumo.

Contraprueba en versión 0.2.0 x64. Mismo proceso, PID 24648, sin instrumentación. PNG estático de 1709 × 2136. Con inspección, 1,984 s de CPU durante 8,251 s. Sin Computer Use, 0,016 s durante 8,020 s. Equivale aproximadamente al 24,0 % y 0,2 % de un núcleo. Se midieron tiempos del proceso, no porcentajes totales del equipo.

## Códecs opcionales

Windows 11 IoT Enterprise LTSC 26100.10251. Perfil sin paquetes WebP, HEIF, AV1, HEVC ni Raw Image Extension. WIC enumeró WebP, HEIF y RAW. La activación explícita de esas tres clases devolvió REGDB_E_CLASSNOTREG (0x80040154). Media Foundation enumeró un candidato H.264 y ninguno para HEVC o AV1. La enumeración no demuestra capacidad de decodificación.

Pillow y pillow-heif verificaron dimensiones y color. LibRaw mediante rawpy verificó el mismo mosaico de 128 × 96 en ambos DNG. tifffile confirmó la vista RGB adicional. Se compararon archivo, flujo, activación COM explícita y ruta del visor. Resultados idénticos en ambas arquitecturas.

| Muestra | WIC automático y visor x64 y x86 |
|---|---|
| PNG y JPEG | 128 × 96, píxel central coincidente |
| WebP | 0x88982F8B, COMPONENTINITIALIZEFAILURE |
| HEIC | 0x88982F8B, COMPONENTINITIALIZEFAILURE |
| AVIF | 0x88982F8B, COMPONENTINITIALIZEFAILURE |
| DNG sin vista | 0x88982F50, COMPONENTNOTFOUND |
| DNG con vista | ADNG 96 × 72, píxel central FF2070CC |

El fallo de WebP y HEIF aparece al activar los códecs opcionales. HEIC y AVIF fallan antes de evaluar la carga HEVC o AV1. El ADNG explícito rechaza el DNG sin vista durante Initialize (0x88982F61, BADHEADER). El mismo decodificador acepta la variante con vista. El visor marca esa vista como solo lectura. Miniaturas correctas de 64 × 48 para los tres controles positivos. La ventana de prueba verificó los mensajes, la etiqueta DNG, el bloqueo de edición y la recuperación posterior con PNG y JPEG.

Prueba interactiva en Windows. x86 con --software mostró el error de inicialización WebP. x64 abrió la vista DNG con edición desactivada. La tecla I mostró detalles. Flecha derecha pasó al DNG sin vista y mostró la explicación correspondiente. Se eliminó una línea redundante de dimensiones detectada durante esta prueba.

Las cuatro muestras fallidas reproducen el error sin el visor. No se instalaron extensiones. Queda pendiente repetir con ellas. Los resultados no cubren otras cámaras. codec_probe devolvió 1 en este perfil. Reproducción en README.md.

Referencias de Microsoft sobre [componentes WIC](https://learn.microsoft.com/en-us/windows/win32/wic/native-wic-codecs), [contenedor HEIF](https://learn.microsoft.com/en-us/windows/win32/wic/heif-codec) y [vista incrustada DNG](https://learn.microsoft.com/en-us/windows/win32/wic/dng-format-overview).

## Mediciones exploratorias

Misma imagen y sesión Windows. Valores en bytes por proceso. Contadores de Get-Process. Ventanas con dimensiones distintas. Muestreo simultáneo durante cinco segundos. Compilación x64 de desarrollo previa al último ajuste de menú y registro.

| Proceso | Privados | Conjunto de trabajo | CPU acumulada en 5 s |
|---|---:|---:|---:|
| Orosi Photos | 201 658 368 | 231 485 440 | 0,00 s |
| Photos, proceso principal observado | 253 206 528 | 193 155 072 | 0,14 s |
| Photos, segundo proceso | 112 771 072 | 154 329 088 | 0,00 s |

No sumar memoria compartida indiscriminadamente. Un fotograma PBGRA ocupa 36 864 000 bytes. También cuentan precarga, dispositivo, códecs y superficies.

- Orosi sin imagen, menú cerrado. Privados 3 657 728 bytes. Conjunto de trabajo 22 061 056. CPU 1,47 s durante cinco segundos con inspección activa. Causa investigada mediante comparación A/B/A. En segundo plano hubo intervalos sin consumo medible.
- Orosi con --software e imagen. Privados 126 201 856 bytes. Conjunto de trabajo 153 808 896. CPU 0,00 s durante cinco segundos en segundo plano.
- Hasta WaitForInputIdle, muestras independientes de 381 y 496 ms. Muestra software de 1931 ms. Esto mide disponibilidad del bucle de mensajes. No mide primer fotograma. Fotos reutilizó otro proceso. Se descarta su medida transitoria. Objetivo de arranque frío sin acreditar.
- Cinco decodificaciones WIC con metadatos. 169, 132, 273, 193 y 146 ms. Mediana de 169 ms. Caché del sistema sin purgar.
- Treinta envíos Direct2D software x64. 89,432 ms con PNG sintético de 80 × 40 y ventana oculta. No representa FPS de pantalla. Comparativa gráfica equivalente todavía pendiente.

Repetir bajo carga controlada. Usar idéntico tamaño, DPI y archivo. Separar caché fría y caliente. Medir primer fotograma, CPU, privados, conjunto de trabajo y latencias de presentación. Repetir sin observadores de accesibilidad. No atribuir diferencias sin controles.

## Validación física pendiente del propietario

| Equipo | Pruebas pendientes |
|---|---|
| ThinkPad Yoga 370 | Intel, táctil, navegación y DPI |
| HP dx2400 Core 2 Quad | --software, CPU, memoria e imágenes grandes |
| Surface Pro 7 disponible | Alta densidad, rotación y gestos |

Completar primero validación Windows. Después comparar el mismo binario. Comprobar arquitectura y SHA-256. Repetir con imágenes idénticas. Registrar versión, dispositivo, controlador y DPI. Adjuntar pasos, resultado esperado, resultado observado, HRESULT y capturas. Aislar subsistema antes de corregir. Sin divergencias verificadas hasta ejecutar Orosi.

## Artefactos locales verificados 0.2.0

Revisión de códecs. La sobrescritura JPEG falló intermitentemente con ERROR_UNABLE_TO_REMOVE_REPLACED (1175). Se añadieron hasta tres reintentos con espera acumulada de 140 ms y nueva comprobación de tamaño, fecha y atributos. Se verificó rechazo de un archivo bloqueado sin alterar sus píxeles. Pasaron veinte repeticiones consecutivas de edición por arquitectura.

Seis pruebas aprobadas por arquitectura. Ambos ejecutables iniciaron en 26100. x86 abrió el editor mediante --software. Se comprobó volteo y deshacer. En x64 se verificaron nombres accesibles, enderezado, brillo, contraste y descarte. Solo DLL del sistema según dumpbin.

| Arquitectura | Bytes | SHA-256 local |
|---|---:|---|
| x64 | 615936 | 5A8A0B302DD5D9C8BA90F95236135C9253581A9D369B85B384E466F77DCAFD3A |
| x86 | 561664 | 10B6BE24BDA321FF42155BDE8475D1FAE23825D5407E82ABF42A9B9BDACE7634 |
