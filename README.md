# FortressGame — OT6.5 (CL-2870186)

Source snapshot of the FortressGame restoration project, targeting Fortnite Online Test 6.5. The supplied snapshot identifies its native build as gameplay update 58.

## Layout

- `src/` — native game server and injector sources.
- `Fortress-Backend/` — Node.js backend, game data and tests.
- `tools/` — patch, inspection and development utilities, including the automatic native-build updater.
- `Build.bat` — optional local Windows x86 build script.
- `FortressGame.bat` — game launcher.
- `.github/workflows/` — automated native build, artifact packaging and backend test workflows.

## Native builds — no local MSVC required

The launcher does **not** compile C++ on the player's PC. A successful build on `main` runs on a GitHub-hosted Windows runner, provisions MSVC x86 there, compiles `gameserver.dll` and `injector.exe`, verifies the outputs, packages them and updates the rolling prerelease named **FortressGame - Latest CI Build** (tag `ci-latest`).

When `FortressGame.bat` starts, it downloads the latest CI package from that release, verifies the ZIP against its SHA-256 sidecar, checks that all required files are present, and installs the binaries into `out/`. If GitHub cannot provide a verified build, the launcher stops rather than compiling locally or launching an unverified old DLL.

Pull-request builds still upload a temporary `FortressGame-Windows-x86` Actions artifact for validation. Only successful builds on `main` update the rolling release consumed by the launcher.

You can also inspect the [Actions builds](https://github.com/Aquastub/Fortress/actions) and [rolling CI release](https://github.com/Aquastub/Fortress/releases/tag/ci-latest).

## Local setup

1. Install Node.js 18 or later. No Visual Studio or MSVC installation is needed to run a published build.
2. Place your separately obtained compatible game installation beside this repository under the name `Fortnite (2252016-3240987)`, as expected by the supplied launcher.
3. Run `FortressGame.bat`. It obtains the verified native binaries automatically, builds the game patch pak, and starts or connects to the backend.
4. If hosting locally, keep the backend folder next to FortressGame. The launcher can install backend dependencies and create local settings on first launch. Preserve existing backend `data/` and `.env` files when updating.

Run backend tests from `Fortress-Backend` with `npm install` followed by `npm test`.

## Optional local native development

Developers who intentionally want to compile from source can install Visual Studio Build Tools with Desktop development with C++ (MSVC x86 and Windows SDK), then run `Build.bat`. This is not part of the normal launcher or hotfix process.

## Repository hygiene

Local authentication tokens, backend `data/`, `.env`, installed dependencies, and generated `out/` files are intentionally excluded. Keep existing local backend data outside version control; do not delete it when updating. The original game client is not included in this repository snapshot.

This repository is intended for private development. The supplied archive does not include a top-level license. Verify permission to redistribute upstream code and game-derived assets before making the repository public. No new license is asserted here.
