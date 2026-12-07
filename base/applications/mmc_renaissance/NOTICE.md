# Management Renaissance (native management console)

- **Origin:** the Codex delivery "Management Renaissance", handed to MSPC on 2026-12-06 (hive `shared/libernt/management-renaissance`, release zip sha256 6bf7f401c27c66562a743b2af2652081af397b35303986c9f764b211abef55e).
- **Imported unmodified:** `src/`, `resources/` and `tests/providers.cpp`, `tests/window.cpp`, `tests/compatibility.cpp`. These are new code under GPL-3.0-or-later (see COPYING).
- **Not imported:** `src/mfc42_context.cpp` and the delivery's MFC42/WDK build path, which needs Microsoft WDK headers and an import library (owner decision 2026-12-07: never in the Orosi tree, CI or packages). `OROSI_MFC42_ADAPTER` is OFF and configure refuses ON; `.gitignore` keeps the delivery's private `build/`, `mfc42/`, `WDK/` and `.iso` inputs out.
- **No `services.exe` alias:** in Orosi `services.exe` is the Service Control Manager. The Services console is reached through `services.msc` and `servman.exe`; no module, launcher or image entry uses the name `services.exe`.
- **`tests/host.cpp`** is built in its default (independent COM host) mode; its `services` mode is Windows reference testing only.
- **Mirror:** the sources refer to Orosi's own msinfo32 resources, certmgr `CCert.hpp`, the mscutils `.msc` descriptors and the mmc_new icon through `../upstream/base/applications/...`. CMakeLists.txt mirrors exactly those files from this tree into the build directory, so the tree holds one copy.
- **Status:** built only. The consoles replace the current Orosi applications module by module (ORSI-INTEGRATION-PLAN.md). Superseded code moves to orosi_platform; nothing is deleted.
