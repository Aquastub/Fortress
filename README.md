# FortressGame — OT6.5 (CL-2870186)

Source snapshot of the FortressGame restoration project, targeting Fortnite Online Test 6.5. The supplied snapshot identifies its native build as gameplay update 58.

## Layout

- `src/` — native game server and injector sources.
- `Fortress-Backend/` — Node.js backend, game data and tests.
- `tools/` — patch, inspection and development utilities.
- `Build.bat` — Windows x86 build script.
- `FortressGame.bat` — game launcher.

## Local setup

1. Install Node.js 18 or later and Visual Studio 2022 Build Tools with Desktop development with C++ (MSVC x86 and Windows SDK).
2. Place your separately obtained compatible game installation beside this repository under the name `Fortnite (2252016-3240987)`, as expected by the supplied launcher.
3. Run `Build.bat` first to create `out/gameserver.dll` and `out/injector.exe`.
4. Run `FortressGame.bat`. The supplied launcher can install backend dependencies and create local settings on first launch. If you have an existing backend, keep its local data and settings; the launcher may prefer a sibling backend directory over the bundled source.

Run backend tests, after installing dependencies, from `Fortress-Backend` with `npm test`.

## Repository hygiene

Local authentication tokens, backend `data/`, `.env`, installed dependencies, and generated `out/` files are intentionally excluded. The original source archive was not modified. Keep existing local backend data outside version control; do not delete it when updating. Rebuild binaries locally. The original game client is not included in this repository snapshot.

This repository is intended for private development. The supplied archive does not include a top-level license. Verify permission to redistribute upstream code and game-derived assets before making the repository public. No new license is asserted here. The Windows build and runtime have not been tested during repository preparation.
