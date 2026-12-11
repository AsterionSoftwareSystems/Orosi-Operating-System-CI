Wallpapers
===========

Only approved Orosi wallpapers from the Orosi System Assets v5 delivery are
shipped. Third-party stock photos previously kept here (Magnific/Freepik,
Unsplash, Pexels and the unrecorded Sunlit Meadow.jpg) were removed from the
build, installer and CD lists under MANDATO v2 rule 0b (2026-12-11); see
LICENSE.txt for the historical provenance record. Orosi-Dark.theme and
Orosi-Green.theme now use Midnight Blue Glass.png and Golden Bubbles
Emerald.png instead of the removed Night Sky.jpg and Forest Canopy.jpg.

All 19 PNGs ship byte-identical to the delivered files with ASCII filenames
and no resampling. desk.cpl enumerates this directory dynamically.

|-------------------------------|----------------------|-------------------------|
| Filename                      | Source               | Origin                  |
|-------------------------------|----------------------|-------------------------|
| BlueHorizon.png               | SISTEMA Fondos (v5)  | Owner approved (Orosi)  |
| Layered Glass 16x9.png        | SISTEMA v5           | Owner supplied (Orosi)  |
| Layered Glass.png             | SISTEMA v5           | Owner supplied (Orosi)  |
| Persian Windows.png           | SISTEMA v5           | Owner supplied (Orosi)  |
| Midnight Blue Glass.png       | SISTEMA Fondos (v5)  | Owner approved (Orosi)  |
| Cosmic Oil Bubbles.png        | SISTEMA WALLPAPERS v5| Owner approved (Orosi)  |
| Neon Oil Bubbles.png          | SISTEMA WALLPAPERS v5| Owner approved (Orosi)  |
| Golden Bubbles Emerald.png    | SISTEMA WALLPAPERS v5| Owner approved (Orosi)  |
| Starlit Pines.png             | SISTEMA WALLPAPERS v5| Owner approved (Orosi)  |
| Neon Rain Drops.png           | SISTEMA WALLPAPERS v5| Owner approved (Orosi)  |
| Iridescent Droplets.png       | SISTEMA WALLPAPERS v5| Owner approved (Orosi)  |
| Illuminated Mountain Sunset.png | SISTEMA WALLPAPERS v5 | Owner approved (Orosi) |
| Alpine Peaks Lake.png         | SISTEMA WALLPAPERS v5| Owner approved (Orosi)  |
| Mountain Lake Sunset.png      | SISTEMA WALLPAPERS v5| Owner approved (Orosi)  |
| Milky Way Panorama.png        | SISTEMA WALLPAPERS v5| Owner approved (Orosi)  |
| Arctic Bridge Sunset.png      | SISTEMA WALLPAPERS v5| Owner approved (Orosi)  |
| Dawn Rock Reflections.png     | SISTEMA WALLPAPERS v5| Owner approved (Orosi)  |
| Modern Villa Misty Lake.png   | SISTEMA WALLPAPERS v5| Owner approved (Orosi)  |
| Milky Way Nebula.png          | SISTEMA WALLPAPERS v5| Owner approved (Orosi)  |
|-------------------------------|----------------------|-------------------------|

"Layered Glass 16x9.png" is the default wallpaper, drawn with WallpaperStyle
10 (Fill): scaled with its aspect ratio kept and cropped centred to the
screen, so it is not distorted at 16:10, 5:4 or 4:3. Changing the default
means updating HKCU Control Panel\Desktop\Wallpaper in
boot/bootdata/hivedef.inf. That value is not overwritten when it already
exists, so an upgrade keeps the wallpaper set in the default user hive.
BlueHorizon.png, the previous default, stays installed and selectable.

Two exact duplicate files in WALLPAPERS Finales ("Gotas sobre textura
iridiscente(1).png" and "Reflejos del amanecer entre rocas(1).png") are not
shipped twice; three others were already integrated as "Layered Glass
16x9.png", "Layered Glass.png" and "Persian Windows.png".

The wallpapers are included in every built image.
