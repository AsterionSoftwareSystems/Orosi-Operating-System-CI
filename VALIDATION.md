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
- WebP de prueba sin decodificación. HEIF, AVIF y RAW pendientes.
- Pendientes funcionales en sesión interactiva aislada. Confirmar apertura desde diálogo, arrastre, portapapeles, Abrir con, ubicación, Papelera y recuperación. Validar instalación y retirada reales. Revisar lector de pantalla, contraste alto, gestos, GPS y metadatos adicionales.

## Mediciones exploratorias

Misma imagen y sesión Windows. Valores en bytes por proceso. Contadores de Get-Process. Ventanas con dimensiones distintas. Muestreo simultáneo durante cinco segundos. Compilación x64 de desarrollo previa al último ajuste de menú y registro.

| Proceso | Privados | Conjunto de trabajo | CPU acumulada en 5 s |
|---|---:|---:|---:|
| Orosi Photos | 201 658 368 | 231 485 440 | 0,00 s |
| Photos, proceso principal observado | 253 206 528 | 193 155 072 | 0,14 s |
| Photos, segundo proceso | 112 771 072 | 154 329 088 | 0,00 s |

No sumar memoria compartida indiscriminadamente. Un fotograma PBGRA ocupa 36 864 000 bytes. También cuentan precarga, dispositivo, códecs y superficies.

- Orosi sin imagen, menú cerrado. Privados 3 657 728 bytes. Conjunto de trabajo 22 061 056. CPU 1,47 s durante cinco segundos con inspección activa. Consumo elevado pendiente de aislar. En segundo plano hubo intervalos sin consumo medible.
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

## Artefactos locales verificados

Cinco pruebas aprobadas por arquitectura. Ambos ejecutables iniciaron en 26100. x86 mostró orientación, fabricante e ICC mediante --software. x64 mostró img20.jpg con miniaturas. Solo DLL del sistema según dumpbin.

| Arquitectura | Bytes | SHA-256 local |
|---|---:|---|
| x64 | 561664 | 0B0F2D121143C925E88356A11699C84EECAA6F1017E43DCD53D6EBD2BD86ACE0 |
| x86 | 513536 | 32C8D3F2D62F2CA2E0A82B1D6A3F677ABBD20E1D292D9226952748E5EBAF5B5A |
