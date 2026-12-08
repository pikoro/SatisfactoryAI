# Building & Installing the `SatisfactoryAI` SML Mod

The C++ plugin in `mod/SatisfactoryAI` implements the full HTTP JSON contract in [`spec/api_contract.md`](../spec/api_contract.md) using Unreal Engine's `FHttpServerModule` and Satisfactory's `FactoryGame` subsystems.

## Building

Satisfactory on Linux runs the Windows binary under Steam/Proton, so the mod compiles as a Win64 Unreal Engine plugin against the **Satisfactory Modding Starter Project** (`SatisfactoryModLoader` + `UnrealEngine-CSS`):

### Option A: Local Build (Linux via `msvc-wine` or Windows)
1. Follow the official setup at `https://docs.ficsit.app/` (*Getting Started → Setting up the Starter Project*, or *Modding from a Linux Machine* for `msvc-wine`).
2. Copy or symlink `mod/SatisfactoryAI` into `<SatisfactoryModLoader>/Mods/SatisfactoryAI`.
3. Generate project files and package with **Alpakit** targeting **Windows (Shipping)**.

### Option B: GitHub Actions (Windows Runner)
Wire `.github/workflows/build-mod.yml` with `satisfactorymodding/satisfactory-modding-ue-action` matching your installed Satisfactory game CL version to produce the `.pak` + `.dll` artifact automatically.

## Installing on Linux (Steam / Proton)
1. Install **Satisfactory Mod Manager (SMM)** (native Linux AppImage/Flatpak) so SML is loaded into your Satisfactory Proton prefix.
2. Drop the packaged `SatisfactoryAI` folder into:
   ```
   ~/.local/share/Steam/steamapps/common/Satisfactory/FactoryGame/Mods/SatisfactoryAI/
   ```
3. Launch Satisfactory and load a save. Verify the bridge is live from a Linux terminal:
   ```bash
   curl http://127.0.0.1:8090/health
   # {"ok":true,"mode":"live_mod"}
   ```
4. Point the Python agent at the live game:
   ```bash
   export GEMINI_API_KEY="your-key-here"
   python3 -m agent.runner --provider gemini --model gemini-2.5-flash --max-steps 200
   ```
