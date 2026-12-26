# Orosi Photos

Visor Win32 independiente en C++23. Proyecto aislado de RC8/RC9. Validación de plataforma pendiente.

## Compilación y pruebas

Usar Visual Studio 2022, v143. Instalar Windows SDK 10.0.26100.0. Usar CMake 3.22 o superior. Python con Pillow amplía pruebas. El ejecutable utiliza CRT estático.

```powershell
cmake -S . -B build -G "Visual Studio 17 2022" -A x64
cmake --build build --config Release --parallel 3
ctest --test-dir build -C Release --output-on-failure
cmake --install build --config Release --prefix release/x64
.\release\x64\OrosiPhotos.exe "C:\Windows\Web\Wallpaper\ThemeA\img20.jpg"
.\release\x64\OrosiPhotos.exe --software "C:\Windows\Web\Wallpaper\ThemeA\img20.jpg"
```

Para x86, sustituir tres valores. Usar Win32, build32 y release/x86. Sin Pillow, verificar pruebas omitidas. La suite completa contiene seis.

## Distribución e integración

Distribuir únicamente el ejecutable correspondiente. El icono original viene integrado. Recursos españoles e ingleses integrados. Cada ventana usa proceso independiente. Sin servicios ni telemetría propios.

Elegir una ubicación estable. Registrar solamente una arquitectura. Registro voluntario por usuario. Ejecutar desde la carpeta instalada.

```powershell
$p = Start-Process .\OrosiPhotos.exe -ArgumentList '--register' -Wait -PassThru
$p.ExitCode
```

Cero indica operación satisfactoria. Cinco indica error de registro. Comprobar permisos y registros previos. Las operaciones pueden quedar parciales.

El registro publica Orosi Photos. Incluye Inicio, menú contextual, Abrir con y aplicaciones predeterminadas. Utiliza HKCU y Orosi.Photos.Image. Conserva UserChoice y asociaciones anteriores. Elegir predeterminados desde Configuración.

Actualizar sustituyendo el ejecutable cerrado. Conservar ruta y nombre. Repetir registro tras actualizar. Para trasladar o retirar, desregistrar primero. Cambiar previamente cualquier predeterminado dependiente.

```powershell
$p = Start-Process .\OrosiPhotos.exe -ArgumentList '--unregister' -Wait -PassThru
$p.ExitCode
```

## Uso y atajos

| Acción | Acceso |
|---|---|
| Abrir archivo | Ctrl+O, Explorer, arrastrar |
| Nueva ventana | Ctrl+N |
| Navegar carpeta | ←, →, Inicio, Fin |
| Mostrar miniaturas | F o T |
| Información | I enfoca los detalles. Esc devuelve el foco al botón. |
| Ajustar / tamaño real | 0 / 1, doble clic |
| Zoom | Rueda, +, −, porcentaje |
| Desplazar | Arrastrar, Ctrl+flechas |
| Girar vista | R |
| Editar imagen | E o Ctrl+E |
| Imprimir imagen | Ctrl+P o icono de impresora |
| Páginas TIFF | RePág / AvPág |
| Pantalla completa | F11, Esc para salir |
| Presentación cada cuatro segundos | F5 |
| Copiar fotograma / ruta | Ctrl+C / Ctrl+Mayús+C |
| Abrir ubicación | Ctrl+L |
| Renombrar / papelera | F2 / Supr |
| Volver a cargar | Ctrl+R |
| Tema, aplicación externa, píxeles nítidos | Más, clic derecho |
| Recorrer controles | Tab y Mayús+Tab. Entrar o Espacio activan botones. |

R gira únicamente la vista. Copiar incluye la rotación visible. Papelera limitada a discos fijos. Renombrar evita sobrescribir archivos existentes.

Título y herramientas comparten fila. Clic en el nombre o F2 permite editarlo en la barra. La extensión queda fuera de la selección inicial. Enter confirma. Escape o perder el foco cancela. Si el destino existe, el campo permanece abierto. Arrastrar el nombre mueve la ventana. Doble clic en espacio libre maximiza o restaura. Opciones agrupa tema, miniaturas, muestreo y zoom. También aparece en Más. Si DWM rechaza la extensión, Windows conserva la barra estándar.

Las miniaturas empiezan ocultas. F o T las alternan. Arriba están Editar, Girar, Eliminar, Imprimir, Renombrar y Copiar. Abajo quedan navegación y zoom. Ventanas amplias añaden zoom deslizante. Presentación, Información y Pantalla completa también bajan. En ventanas estrechas, Más conserva los comandos ocultos.

Imprimir abre el selector de impresora de Windows. Imprime una página con el fotograma completo, centrado y ajustado al área imprimible. Respeta el giro y conserva las proporciones. La transparencia se compone sobre blanco. La ampliación de pantalla no recorta la impresión. Para imágenes reducidas por los límites del visor se imprime la resolución disponible.

## Edición nativa

Abrir **Editar** con Ctrl+E. El editor ocupa la misma ventana. Si falta espacio se maximiza temporalmente. Cancelar o Esc devuelve al visor y pide confirmación si hay cambios. Requiere imagen estática a resolución completa. Excluye animaciones, TIFF multipágina y previsualizaciones reducidas.

1. En **Recortar**, elegir proporción libre, original o predefinida. Arrastrar para marcar el recorte. Ajustar las esquinas o moverlo. «Sin recorte» recupera el encuadre.
2. Girar por pasos de 90°. Voltear horizontal o verticalmente. Enderezar hasta ±45°. Se amplía para evitar esquinas vacías.
3. **Ajustar** muestra el recorte aplicado. Modificar brillo, contraste y saturación. Ctrl+Z deshace, Ctrl+Y rehace. Historial máximo de 80 estados. Restablecer recupera la vista inicial.
4. **Guardar → Guardar copia** utiliza Ctrl+S. Elegir PNG o JPEG. Requiere nombre nuevo. PNG conserva transparencia. JPEG aplica fondo blanco y calidad 95 %.
5. **Guardar → Sobrescribir** admite PNG y JPEG compatibles. Requiere confirmación con «No» predeterminado. Comprueba tamaño y fecha originales. Codifica primero un archivo temporal. Después solicita reemplazo mediante ReplaceFileW.

Las exportaciones omiten metadatos originales. Usan píxeles normalizados de ocho bits. JPEG implica recompresión con pérdidas. Conservar copias para archivo fotográfico.

## Formatos y límites

- WIC comprobado con JPEG, PNG, BMP, GIF animado, TIFF multipágina e ICO.
- WebP, HEIF/HEIC, AVIF y RAW requieren decodificadores compatibles. WIC puede enumerarlos sin poder activarlos. Registro limitado a formatos básicos.
- HEVC queda como códec opcional. Solo se necesita para imágenes codificadas con HEVC. Su ausencia afecta a la muestra HEIC. El visor continúa con los demás archivos.
- DNG con decodificador nativo ADNG muestra la vista incrustada. La vista es de solo lectura. Sus dimensiones corresponden a esa vista. El revelado requiere soporte RAW adicional.
- Sin soporte específico para SVG, PSD, vídeo, APNG animado o WebP animado.
- EXIF orienta la imagen. WIC convierte perfiles compatibles a sRGB. Sin calibración individual por monitor.
- Metadatos mediante Windows Property System. Disponibilidad según controlador instalado. IPTC, XMP y GPS dependen del controlador. Sin escritura de metadatos.
- Máximo 1 GiB por archivo. Hasta 160 megapíxeles de entrada. Lado máximo de 65 535. Vista limitada a 32 MP y 8192 por lado. El rombo indica reducción. En vistas reducidas, 1:1 y copia utilizan esa resolución.
- GIF limitado a 2048 fotogramas. Presupuesto de composición aproximado de 192 MiB. Retardos menores de 20 ms pasan a 100 ms. Fondo transparente durante descarte.
- Hasta 50 000 entradas o aproximadamente ocho millones de caracteres. Se omiten enlaces y archivos desconectados. Hasta 24 miniaturas de 144 píxeles. Una precarga estática hasta 12 MP.
- Cancelación cooperativa entre operaciones WIC. Los códecs ejecutan dentro del proceso. Memoria interna y bloqueos externos quedan fuera del presupuesto propio.
- Direct2D intenta aceleración primero. Ante fallo cambia a software. El parámetro --software fuerza esa ruta.

## Diagnóstico opcional de códecs

Ejecutar desde la carpeta del proyecto. Las dependencias Python son exclusivas de pruebas. Usar un entorno de pruebas separado.

```powershell
python -m pip install Pillow numpy pillow-heif tifffile rawpy
python tests/optional.py build/optional
.\build\Release\codec_probe.exe build/optional
.\build32\Release\codec_probe.exe build/optional
.\build\Release\viewer_test.exe build/fixtures build/optional
.\build32\Release\viewer_test.exe build32/fixtures build/optional
python tests/optional.py build/gradient --gradient
.\build\Release\codec_probe.exe build/gradient
.\build32\Release\codec_probe.exe build/gradient
```

Ejecutar CTest antes de viewer_test. El diagnóstico compara siete muestras mediante WIC y el visor. Examina activación COM y candidatos multimedia. Cero confirma las siete muestras. Uno indica cobertura incompleta o discrepancia. Dos indica error de preparación. MATCH verifica dimensiones, píxel central y tamaño de miniatura. Una vista ADNG no acredita revelado RAW. viewer_test comprueba también estados de interfaz y recuperación. Ninguna prueba instala extensiones.

Para las muestras opacas, el diagnóstico compara el píxel central con una referencia WIC convertida a sRGB. La variante --gradient conserva ambos tipos de DNG y cambia el mosaico para verificar gradaciones. Con HEIF pero sin HEVC, la muestra HEIC requiere otro decodificador. Consultar el informe antes de interpretar el código de salida.

## Integración futura

El destino CMake es OrosiPhotos. Preparar artefactos con cmake --install. Mantener rutas externas al árbol protegido. Verificar huellas antes del despliegue. La frontera de lectura está en src/image.hpp. RasterStudio y PhotonicRAW pueden usar Abrir con cuando estén registrados. No existen dependencias de Leeway.

Consultar [validación y pendientes](VALIDATION.md).
