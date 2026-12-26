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

### Edición integrada e impresión

El editor ahora sustituye el lienzo dentro de la ventana principal. Las observaciones anteriores sobre el diálogo independiente corresponden a la revisión anterior. En Windows 11 se abrió Editar desde la barra. Se giró un JPEG sintético de 64 × 96. Ctrl+Z y Ctrl+Y cambiaron el historial. Ctrl+S guardó una copia PNG de 96 × 64. El visor volvió a mostrarla en la misma ventana. Se comprobó también el acceso a renombrar y la confirmación antes de descartar.

viewer_test comprueba el parentesco de ventanas, ajuste al redimensionar, ocultación de comandos externos, bloqueo de navegación, cancelación y continuidad de la imagen original. Las pruebas comprueban también que un error de decodificación deshabilita edición e impresión y conserva renombrar.

Ctrl+P abrió el selector de impresora. Durante las pruebas iniciales la ventana permaneció deshabilitada tras intentar cancelar. El selector nativo con título de archivo permitió cancelar y continuar editando. No se envió ningún trabajo a impresoras físicas.

La prueba opcional usa exclusivamente Microsoft Print to PDF. Requiere el controlador instalado. Ejecutar después de CTest. El PDF queda en la carpeta de muestras con un nombre asociado al proceso.

```powershell
.\build\narr64\Release\viewer_test.exe build/narr64/fixtures --pdf
.\build\narr32\Release\viewer_test.exe build/narr32/fixtures --pdf
```

Se rasterizaron los PDF locales con PyMuPDF. En ambas arquitecturas apareció una página de 612 × 792 puntos. La fotografía de 96 × 64 girada 90° ocupó 528 × 792 puntos, con márgenes laterales de 42 puntos y centro RGB (28, 104, 202).

### Pruebas generales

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
- Registro real x64 por usuario. Se comprobó ausencia de entradas anteriores. Dos registros y una retirada devolvieron cero. Se verificaron 16 entradas, incluido Inicio. Se conservaron nueve elecciones UserChoice con sus hashes. No quedaron entradas propias de las comprobadas.
- JPEG sintético con GPS. El panel accesible mostró coordenadas, referencias S/W, altitud, fabricante, modelo, objetivo, ISO 400, f/2.8, 1/250 s y 50 mm. SHA-256 idéntico antes y después. Las etiquetas LatitudeRef y LongitudeRef aparecieron sin traducir.
- Otras variantes de metadatos quedan pendientes. Las pruebas de accesibilidad y dispositivos se detallan a continuación.

## Accesibilidad, monitores y entrada táctil

Windows 11 26100.10251. Un monitor activo, panel interno 1920 × 1200, 144 DPI (150 %). Windows informó SM_DIGITIZER 0xC1 y SM_MAXIMUMTOUCHES 10 en x64 y x86. La pantalla táctil HID figura activa. Computer Use no ofrece contactos multitáctiles físicos.

| Prueba | Evidencia y resultado |
|---|---|
| Teclado x64 | Tab y Mayús+Tab recorrieron controles en ambos sentidos. I enfocó los detalles. Esc volvió a Información. Espacio reabrió el panel. F11 ocultó la barra y Esc restauró la ventana. |
| Árbol accesible x64 | El lienzo mostró ordinary.bmp y 96 × 64. El botón indicó zoom personalizado y 100 %. Ctrl+E mostró el editor, la proporción, cuatro controles deslizantes con nombre y estados deshabilitados. Tab mostró foco en Voltear H. Esc cerró el editor. |
| Error y recuperación x86 software | Con broken.png el árbol expuso el error. Tab omitió Editar deshabilitado. Entrar sobre Anterior abrió alpha.png, con descripción 80 × 40 y edición habilitada. |
| Contraste simulado | Se ejercitó la rama de alto contraste del visor con los colores del sistema. Se solicitó restauración mediante WM_SYSCOLORCHANGE. El editor actualiza sus colores ante cambios del sistema. El escritorio conservó el tema original. |
| Monitor activo | Se compararon los límites de pantalla completa y la posición restaurada con las medidas Win32. Ambas coincidieron. |
| Cambio de pantalla simulado | La ventana de prueba procesó WM_DPICHANGED a 96, 144, 192 y 120 DPI con posiciones negativas. Se comprobó el rectángulo sugerido. WM_DISPLAYCHANGE reajustó la pantalla completa al monitor activo. |
| Entrada táctil simulada | GetGestureConfig confirmó zoom y desplazamiento con un dedo en ambos ejes. El controlador recibió estructuras GESTUREINFO sintéticas. Zoom de 16× a 24× y regreso, liberación, desplazamiento de (+30, −20) y límites correctos. No se inyectó entrada al escritorio. |

Repetición automatizada mediante viewer_test con las imágenes de CTest. Ejecutar desde la raíz después de generar las muestras.

```powershell
ctest --test-dir build -C Release -R viewer -V
ctest --test-dir build/win32codecs -C Release -R viewer -V
```

Ambas arquitecturas aprobaron seis pruebas principales y viewer_test con muestras opcionales. HEVC queda opcional. El diagnóstico estricto codec_probe conserva salida 1 para identificar HEIC sin decodificador.

### Alto contraste real y Narrador en Windows 11

Se activaron dos temas desde Configuración en Windows 11 26100.10251. Ambos mostraron Flags 127. Se comprobó el visor x64 con una imagen JPEG sintética y el editor abierto durante el cambio de tema.

| Tema | Fondo, texto y selección RGB | Observación |
|---|---|---|
| Desierto | FFFAEF, 3D3D3D, 903909 | Panel de detalles, miniatura seleccionada, foco de Saturación, controles deshabilitados y Guardar copia distinguibles. |
| Cielo nocturno | 000000, FFFFFF, D6B4FD | El editor aplicó la nueva paleta sin reiniciarse. La barra, la selección y el lienzo del visor usaron el tema oscuro de contraste. |

Se volvió a Ninguno y Flags 126. Windows había sustituido dos colores de selección. Se restauraron Hilight y MenuHilight a RGB 0, 120, 212.

Se escuchó Narrador en español mediante audio del sistema. Anunció Información como botón, identificó el diálogo del editor y leyó Girar 90°. El control nativo anunció 50 % al enfocar Saturación en cero. Ese porcentaje expresa la posición relativa. El editor ahora incluye el ajuste visual en el nombre accesible y distingue la posición del deslizador.

En la repetición con el ejecutable x64 corregido se escuchó «Saturación cero» y después «Posición del deslizador». La flecha derecha actualizó el nombre accesible a 1. Ctrl+Z lo devolvió a 0. La posición nativa permanece en la escala de 0 a 100. Con el PNG truncado, I y las flechas permitieron escuchar el mensaje de error. Narrador anunció el diálogo de Papelera con No seleccionado. Se pulsó No. Los dos archivos sintéticos conservaron sus huellas SHA-256.

Narrador terminó desactivado. Se compararon las preferencias de Narrador, contraste, colores, personalización, DWM, ruta y SHA-256 del tema con el estado inicial. Coincidencia completa en los valores medidos. Sin cambios de volumen. Las pruebas de voz y temas reales se hicieron en x64. Ambas compilaciones finales pasaron CTest (6/6 cada una) y viewer_test con muestras opcionales en build/narr64 y build/narr32.

### Validación física pendiente del propietario en Windows 11

| Recurso | Procedimiento y criterio de aceptación |
|---|---|
| Segundo monitor real | Extender escritorio. Colocar el secundario a la izquierda y después encima. Usar 100 % y 150–200 %. Arrastrar visor y editor entre pantallas. Comprobar foco, iconos, texto, menús y escala 1:1. F11 debe ocupar solo el monitor elegido. Esc debe restaurar la ventana. Desconectar el secundario y verificar acceso a todos los controles. |
| Contacto físico | En pantalla táctil, abrir una imagen grande. Pellizcar alrededor de un detalle y desplazar con un dedo. Levantar y volver a apoyar los dedos. Verificar que no haya saltos, gestos residuales ni activaciones accidentales. Tocar miniaturas, desplazar detalles, mover recorte y ajustar controles. |
| Equipo convertible | Girar con visor y editor abiertos. Repetir en pantalla completa. Comprobar redistribución, posición del recorte y respuesta táctil después de girar. |

Las simulaciones no acreditan interacción física ni cambio de monitor real. No se ejecutaron pruebas en Orosi.

## Aislamiento del consumo de CPU

Prueba A/B/A en Windows 11 26100. Mismo proceso x64 instrumentado, PID 22560. Misma ventana vacía y visible. Se midieron tiempos de proceso mediante GetProcessTimes. Se contaron mensajes por segundo en la ventana, lienzo y botones. Instrumentación exclusiva del diagnóstico local. Sin telemetría en los ejecutables distribuidos.

| Intervalo de 13 segundos | CPU del proceso | WM_GETOBJECT | WM_PAINT | WM_DRAWITEM |
|---|---:|---:|---:|---:|
| Computer Use activo | 2843 ms | 6573 | 0 | 0 |
| Sesión de inspección cerrada | 0 ms medidos | 0 | 0 | 0 |
| Inspección reactivada | 3313 ms | 10499 | 0 | 0 |

El pico se reprodujo al inspeccionar accesibilidad. Desapareció al cerrar esa sesión. El coste se contabiliza dentro del visor al responder consultas externas. No hubo repintados en esos intervalos. La medición no caracteriza navegación, edición ni GIF. No se desactivó accesibilidad para reducir consumo.

Contraprueba en versión 0.2.0 x64. Mismo proceso, PID 24648, sin instrumentación. PNG estático de 1709 × 2136. Con inspección, 1,984 s de CPU durante 8,251 s. Sin Computer Use, 0,016 s durante 8,020 s. Equivale aproximadamente al 24,0 % y 0,2 % de un núcleo. Se midieron tiempos del proceso, no porcentajes totales del equipo.

## Códecs opcionales antes de instalar extensiones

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

Las cuatro muestras fallidas reproducen el error sin el visor. Los resultados no cubren otras cámaras. codec_probe devolvió 1 en este perfil. Reproducción en README.md.

## Repetición con extensiones gratuitas

Microsoft Store instaló cuatro paquetes oficiales. Get-AppxPackage confirmó estado Ok. Sin compras ni cambios en las asociaciones predeterminadas por el visor.

| Paquete Microsoft | Versión | ID de Store |
|---|---|---|
| WebpImageExtension | 1.2.55.0 | 9PG2DK419DRG |
| HEIFImageExtension | 1.2.70.0 | 9PMMSR1CGPWG |
| AV1VideoExtension | 2.0.35.0 | 9MVZQVXJBQ9V |
| RawImageExtension | 2.5.54.0 | 9NCTDW2W1BH8 |

Tras instalar HEIF, WIC pudo abrir los contenedores AVIF y HEIC. Ambos fallaron al solicitar píxeles. Tras instalar AV1, Media Foundation enumeró un decodificador AV1. AVIF pasó a funcionar. HEVC siguió con cero candidatos. La variante para fabricantes 9N4WGH0Z6VHQ no apareció disponible. Store no identificó 9NMZLZ57R3T7 como gratuita. No se instaló HEVC. [Requisitos de Microsoft](https://support.microsoft.com/en-us/windows/apps/photos/photos-app-video-editor-error-can-t-view-this-file-type).

| Muestra | Resultado tras instalación |
|---|---|
| WebP | 128 × 96, sRGB FF1F71CC |
| AVIF | 128 × 96, sRGB FF156DCF |
| HEIC | CopyPixels devuelve 0xC00D5212, MF_E_TOPO_CODEC_NOT_FOUND |
| DNG sin vista | RAW 128 × 96 |
| DNG con vista | WIC selecciona ADNG 96 × 72. RAW explícito entrega 128 × 96 |

Los píxeles centrales WebP y AVIF inicialmente diferían en una unidad del canal rojo. El visor aplicaba gestión de color. La prueba ahora calcula una referencia sRGB independiente con WIC. Ambos resultados coinciden exactamente tras conversión. Se conserva la comprobación del color previo. Esto verifica equivalencia con WIC, sin certificar fidelidad absoluta.

El RAW uniforme produjo blanco. Una segunda muestra con gradación de sensor produjo FF827D7D en el centro. En x64 se comprobó visualmente la gradación, la miniatura y la navegación AVIF → HEIC → WebP. El fallo HEIC muestra una indicación sobre HEVC. La navegación continúa sin reiniciar.

En x86 se verificó AVIF con --software. MSBuild encontró bloqueos de archivos en build32. Se compiló en build/win32codecs desde cero. Sustituir build32 por ese directorio para repetir localmente. Ambas arquitecturas aprobaron seis pruebas CTest y viewer_test con muestras opcionales. Los informes de codec_probe coincidieron byte por byte entre arquitecturas para cada conjunto. Seis muestras coinciden por conjunto, incluida la vista ADNG. HEIC mantiene la salida 1 del diagnóstico. No se acreditó decodificación de HEIC.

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

## Comparación interactiva con Fotos

Windows 11 26100, Fotos 2608.1401.21.0. Ambos abrieron el mismo img20.jpg. Imagen de 3840 × 2400. Fotos prioriza imagen y zoom inferior. Su editor separa Recortar y Mejorar. Guardar despliega opciones arriba.

Orosi conserva cabecera nativa y acento azul. Las miniaturas empiezan ocultas. Desde 900 píxeles lógicos, el zoom inferior incluye deslizador. Recortar separa geometría de ajustes tonales. Ajustar previsualiza el área seleccionada. Guardar agrupa copia y sobrescritura confirmada.

Comprobación manual x64 con img20.jpg. Zoom de 35 % a 71 %. Recorte 1:1 de 2400 × 2400. Brillo +10 y deshacer. Menú Guardar con ambas opciones. Tras girar y restablecer, el foco vuelve a Recortar. Esc devuelve al visor. SHA-256 de la foto intacto.

Pruebas automatizadas x64 y x86. Se verificaron sincronización del zoom, alternancia de herramientas y píxeles del recorte. Sin despliegue en Orosi.

## Cabecera integrada

Windows 11 26100, escala 150 %. Ventana de 1028 × 704 unidades lógicas con img20.jpg. El inicio del lienzo pasó de 84 a 54. Zoom ajustado del 35 % al 37 %. Nombre único en visor y editor. Se comprobaron ambos temas, maximización, restauración, cierre desde edición y retorno desde F11.

Con la ventana maximizada, DwmDefWindowProc dejó sin identificar los tres botones. El visor centra los botones Win32 en la barra de 54 unidades. Calcula su tamaño con los límites de DWM. Si faltan medidas válidas, usa 46 × 30 unidades lógicas. Los iconos usan 10 unidades lógicas, independientes de las 17 del resto de herramientas. Cada botón comparte geometría con su área de clic. Para repetir la comprobación interactiva, definir OROSI_TEST_CAPTION=1 antes de ejecutar viewer_test con sus fixtures. Pasaron nueve comprobaciones por arquitectura en ventana normal, maximizada y restaurada. La alternativa sin extensión DWM queda sin validar.

## Renombrado en la barra

Prueba manual x64 con una copia de img21.jpg. El clic seleccionó img21 sin la extensión. Escape canceló la edición. Enter confirmó r.jpg y F2 permitió recuperar img21.jpg. SHA-256 idéntico al original. La prueba viewer usa una copia BMP independiente. Comprueba selección, cancelación, rechazo de destinos existentes, corrección del nombre y recarga.

## Artefactos locales verificados 0.2.0

Revisión de códecs. La sobrescritura JPEG falló intermitentemente con ERROR_UNABLE_TO_REMOVE_REPLACED (1175). Se añadieron hasta tres reintentos con espera acumulada de 140 ms y nueva comprobación de tamaño, fecha y atributos. Se verificó rechazo de un archivo bloqueado sin alterar sus píxeles. Pasaron veinte repeticiones consecutivas de edición por arquitectura.

Seis pruebas aprobadas por arquitectura. Ambos ejecutables iniciaron en 26100. x86 abrió el editor mediante --software. Se comprobó volteo y deshacer. En x64 se verificaron nombres accesibles, enderezado, brillo, contraste y descarte. Solo DLL del sistema según dumpbin.

| Arquitectura | Bytes | SHA-256 local |
|---|---:|---|
| x64 | 650752 | 3B9DDC0E91319ABCDD9451BD9ECF2B7710C3E68D0BE0612C51948B13DD4F9BFA |
| x86 | 590336 | 88A5BFFA155172125DAC5F6BCF97AF8732394AFEBB02B79A588DDE6B626340C2 |
