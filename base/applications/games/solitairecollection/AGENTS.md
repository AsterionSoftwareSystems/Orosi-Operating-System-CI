# Orosi Solitaire Collection
Keep this application independent from the standalone Orosi games. Treat the b778f36d01e1 inventory as read-only. Maintain deterministic rules and save compatibility in engine/. Keep windows, audio, graphics and filesystem paths outside the engine. Validate every proposed move before applying it. Build Release for x86 and AMD64 with Visual Studio 2022. Run the desktop tests one architecture at a time in an interactive Windows session. Tests use disposable profiles. Preserve the original artwork or replace it with assets cleared for redistribution. Update ASSET-MAP.md when an asset contract changes.


Keep pack identifiers and version-one profile migration stable. Audio operations and game artwork decoding belong on workers. Run tools/experience.py separately for each architecture when changing input, rendering, assets or persistence.
