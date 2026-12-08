# Building & Installing the `SatisfactoryAI` SML Mod

The C++ plugin in `mod/SatisfactoryAI` implements the full HTTP JSON contract in [`spec/api_contract.md`](../spec/api_contract.md) using Unreal Engine's `FHttpServerModule` and Satisfactory's `FactoryGame` subsystems.

It is marked `"AcceptsAnyRemoteVersion": true` (server-side only), so **human observers can connect to a Dedicated Server using a 100% vanilla Satisfactory client** and fly around freely while recording the AI.

---

## Mode 1: Linux Dedicated Server + Vanilla Observers (Recommended for Video)

1. Build the **`LinuxServer`** target locally using [`scripts/build_mod_linux.sh`](../scripts/build_mod_linux.sh):
   ```bash
   ./scripts/build_mod_linux.sh LinuxServer
   # Override UE_DIR if your UnrealEngine-CSS fork is in a different path:
   # UE_DIR="/path/to/UnrealEngine-CSS" ./scripts/build_mod_linux.sh LinuxServer
   ```
   *(Note: Satisfactory requires the Coffee Stain Studios fork of Unreal Engine matching `SatisfactoryModLoader/FactoryGame.uproject` plus Wwise integration; see `https://docs.ficsit.app/` if `RunUAT.sh` reports an engine version mismatch.)*
2. Install **Satisfactory Mod Loader (SML)** on your Linux Dedicated Server (e.g. via `ficsit-cli` or Satisfactory Mod Manager server profile).
3. Copy the packaged `SatisfactoryAI` folder into your server's mods directory:
   ```
   <DedicatedServer>/FactoryGame/Mods/SatisfactoryAI/
   ```
4. Start the Dedicated Server and verify the HTTP bridge is live:
   ```bash
   curl http://127.0.0.1:8090/health
   # {"ok":true,"mode":"live_mod"}
   ```
5. Connect with your normal (vanilla) Satisfactory client to observe and record with OBS + the overlay (`http://127.0.0.1:8091/overlay`).
   - On a dedicated server, the AI uses its own **virtual anchor & inventory**—human observers are never teleported and their cameras are never hijacked (unless a director-cam client explicitly opts in via `observer_name`).
   - **Default Game Mode — Passive Creatures:** The mod automatically sets `EPlayerHostilityMode::PHM_Passive` on every connected `AFGPlayerState` so creatures will not attack the AI or observers. (Observers can also confirm **Options → Gameplay → Creature Hostility → Passive** in their client.)
6. Launch the Python agent:
   ```bash
   export GEMINI_API_KEY="your-key-here"
   python3 -m agent.runner --provider gemini --model gemini-2.5-flash --max-steps 200
   ```

---

## Mode 2: Single-Player / Proton (`Win64`)

1. Build the **`Win64`** target via GitHub Actions or Alpakit.
2. Install **Satisfactory Mod Manager (SMM)** on Linux and drop the packaged `SatisfactoryAI` folder into:
   ```
   ~/.local/share/Steam/steamapps/common/Satisfactory/FactoryGame/Mods/SatisfactoryAI/
   ```
3. Launch Satisfactory, load a save, verify `curl http://127.0.0.1:8090/health`, and start the Python agent.
