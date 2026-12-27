# FortressGame — OT6.5 (CL-2870186)

Source snapshot of the FortressGame restoration project, targeting Fortnite Online Test 6.5. The supplied snapshot identifies its native build as gameplay update 58.

## Layout

- `src/` — native game server and injector sources.
- `Fortress-Backend/` — Node.js backend, game data and tests.
- `tools/` — patch, inspection and development utilities.
- `Build.bat` — Windows x86 build script.
- `FortressGame.bat` — game launcher.
- `.github/workflows/` — automated native build and backend test workflows.

## Get a prebuilt Windows x86 build (no local MSVC required)

1. Open the repository's [Actions](https://github.com/Aquastub/Fortress/actions) page.
2. Select the latest successful **Build FortressGame** run for the branch you want.
3. In the run's Artifacts section, download **FortressGame-Windows-x86**.
4. Extract the ZIP. It contains `gameserver.dll`, `injector.exe`, and the build marker.

The Windows x86 workflow provisions the MSVC toolchain on the GitHub-hosted runner, compiles both native binaries, verifies the outputs, packages them, and uploads the ZIP automatically. You do not need Visual Studio or MSVC installed on your own PC just to obtain the binaries. Workflow artifacts are temporary (currently retained for 14 days); trigger a new run if an artifact has expired.

The build can be started manually from Actions using **Build FortressGame** → **Run workflow**. Pushes and pull requests affecting `src/**`, `Build.bat`, or the build workflow also trigger it.

## Local setup (optional)

A local native build still requires Windows, Node.js 18 or later, and Visual Studio Build Tools with Desktop development with C++ (MSVC x86 and Windows SDK). Run `Build.bat` to create `out/gameserver.dll` and `out/injector.exe`. The script rebuilds both outputs on every run so an older injector cannot silently survive a newer source build.

Place your separately obtained compatible game installation beside this repository under the name `Fortnite (2252016-3240987)`, as expected by the supplied launcher. Then run `FortressGame.bat`. The launcher can install backend dependencies and create local settings on first launch. If you have an existing backend, keep its local data and settings; the launcher may prefer a sibling backend directory over the bundled source.

Run backend tests from `Fortress-Backend` with `npm install` followed by `npm test`.

## Repository hygiene

Local authentication tokens, backend `data/`, `.env`, installed dependencies, and generated `out/` files are intentionally excluded. Keep existing local backend data outside version control; do not delete it when updating. The original game client is not included in this repository snapshot.

This repository is intended for private development. The supplied archive does not include a top-level license. Verify permission to redistribute upstream code and game-derived assets before making the repository public. No new license is asserted here.
