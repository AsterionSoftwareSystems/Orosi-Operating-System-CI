# Management Renaissance (native management console)

- **Origin:** the Codex delivery "Management Renaissance", handed to MSPC on 2026-12-06 (hive `shared/libernt/management-renaissance`, release zip sha256 6bf7f401c27c66562a743b2af2652081af397b35303986c9f764b211abef55e).
- **Imported unmodified:** `src/`, `resources/` and `tests/providers.cpp`, `tests/window.cpp`, `tests/compatibility.cpp`. These are new code under GPL-3.0-or-later (see COPYING).
- **Not imported:** `src/mfc42_context.cpp` and the delivery's MFC42/WDK build path, which needs Microsoft WDK headers and an import library (owner decision 2026-12-07: never in the Orosi tree or packages), and `tests/host.cpp`, which needs `wrl/implements.h`, not yet in Orosi.
- **Mirror:** the sources refer to Orosi's own msinfo32 resources, certmgr `CCert.hpp`, the mscutils `.msc` descriptors and the mmc_new icon through `../upstream/base/applications/...`. CMakeLists.txt mirrors exactly those files from this tree into the build directory, so the tree holds one copy.
- **Status:** built only. The consoles replace the current Orosi applications module by module (ORSI-INTEGRATION-PLAN.md). Superseded code moves to orosi_platform; nothing is deleted.
