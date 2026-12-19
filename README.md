# Burnout Drift VI

[![License: MIT](https://img.shields.io/badge/License-MIT-orange.svg)](LICENSE)
[![Build](https://github.com/rxrevrxrev-maker/BurnoutDriftVI/actions/workflows/build.yml/badge.svg)](https://github.com/rxrevrxrev-maker/BurnoutDriftVI/actions/workflows/build.yml)
[![Platform](https://img.shields.io/badge/Platform-Windows%2010%2F11%20x64-blue.svg)](#requirements)

**Burnout Paradise-style arcade drift physics for all cars in Grand Theft Auto VI (Xbox Series build `1.0.2.1` on PC via VODKA).**

Instead of losing rear grip and spinning straight into a ditch, Burnout Drift VI turns every land vehicle — sports cars, muscle cars, sedans, compacts, SUVs, vans, pickups, emergency vehicles, electric cars, and quads — into a controllable, high-speed drift machine with a live in-game tuning menu on **`Right Shift`**.

> *Russian guide:* [README.ru.md](README.ru.md)

---

## Features

- **Burnout Paradise-style drift physics on ALL cars** — works on FWD, RWD, AWD, electric, gas, heavy SUVs, vans, compacts, muscle, and supercars. Boats, planes, helicopters, blimps, bicycles, and trains are automatically excluded (motorcycles are optional).
- **Anti-spinout / ditch-saver yaw governor** — closed-loop slip-angle control keeps your car locked in a buttery-smooth sideways arc instead of spinning out backwards or stalling into a ditch.
- **High-speed corner sustain & Burnout Exit Boost** — carry speed through sweeping bends and earn a crisp forward boost surge when straightening out of a sustained drift.
- **Mid-drift steering modulation** — steer **into** the drift to tighten around hairpins, or **counter-steer** to widen into sweeping highway drifts and snap cleanly straight.
- **Live in-game menu on `Right Shift`** — Dear ImGui tuning overlay with 5 one-click presets, real-time physics sliders, live telemetry, minimal corner drift HUD pill, auto-saved config, and **English / Русский** UI toggle.
- **Frame Generation & GPU safe (works on all PCs)** — uses an external transparent D3D11 overlay with **zero hooks on `dxgi.dll` or `d3d12.dll`**. Fully compatible with **NVIDIA DLSS Frame Generation (2x/4x / MFG-Unlocker)**, **AMD FSR**, **Intel XeSS**, and **HDR**.
- **Zero extra dependencies** — statically linked MSVC runtime (`/MT`). Only standard Windows 10/11 system DLLs are imported.
- **Dynamic AOB pattern scanning** — no hardcoded image base (`0x140000000`), no hardcoded user paths, safe across ASLR and all Windows 10/11 x64 PCs.
- **Only touches your car** — verifies the local player sits in the driver seat (`seat 0`) so AI traffic and parked cars keep stock physics.
- **Airborne & crash safe** — reads real grounded wheel contacts so jumps and ramps stay untouched, and disengages on heavy impacts so collisions still feel physical.
- **Standalone drop-in `.dll`** — works directly inside VODKA's native `mods\` folder with or without ViceHook / VISE (named `.dll` so ViceHook never double-loads it).

---

## Requirements

- **Windows 10 or 11 (x64)**
- **[VODKA](https://github.com/skuza-oss/vodka)** launcher/runtime (or compatible `larp` runtime with native `mods\` loading)
- **GTA VI Xbox Series build `1.0.2.1`** (`game_scarlett_master.exe`, PE timestamp `0x6AF783D4`, `SizeOfImage 0x0B06D000`)
- No extra Visual C++ Redistributable, ViceHook, or VISE required.

---

## Installation Instructions (English)

### Method 1: VODKA Launcher (Recommended)

1. Download **`BurnoutDriftVI.dll`** from the [Releases](../../releases) page.
2. Open the **VODKA** launcher.
3. Go to the **Mods** tab in the left sidebar.
4. Click **Open folder** (this opens the `mods\` folder right next to `vodka.exe`, typically `%LOCALAPPDATA%\VODKA\mods\`).
5. Copy **`BurnoutDriftVI.dll`** directly into that `mods\` folder.
   ```text
   <VODKA folder>\
   ├── vodka.exe
   ├── vodka-launcher.exe
   └── mods\
       └── BurnoutDriftVI.dll
   ```
6. Make sure the game is closed, click **Refresh** in VODKA's **Mods** tab, and confirm **`BurnoutDriftVI.dll`** is enabled (and **Disable Native Mods** is turned **Off** in launcher settings).
7. Launch the game normally from **Play**.
8. Once you are in a car, press **`Right Shift`** at any time to open/close the tuning menu!

### Method 2: Manual Installation

1. Locate your VODKA installation directory (the folder containing `vodka.exe`, usually `C:\Users\<YourName>\AppData\Local\VODKA`).
2. Create a folder named `mods` beside `vodka.exe` if it does not already exist.
3. Copy `BurnoutDriftVI.dll` into `mods\BurnoutDriftVI.dll`.
4. Start the game with `vodka-launcher.exe` or `vodka.exe`.

### Method 3: Command Line (`LARP_MODS_DIR`)

If you launch `vodka.exe` directly from PowerShell and want to keep the mod in a separate folder:

```powershell
$env:LARP_MODS_DIR = "C:\Path\To\Your\ModsFolder"
.\vodka.exe run "C:\Path\To\Game\game_scarlett_master.exe" --execute --console series-s
```

Make sure `LARP_NO_MODS` is not set to `1`.

---

## How to Drift & Controls

| Action | Default Control |
| --- | --- |
| **Open / Close Mod Menu** | **`Right Shift`** *(press `Esc` or `Right Shift` to close)* |
| **Enter a Drift (Hybrid — Burnout mode)** | Steer while tapping **Brake** (`S` / `LT`) or **Handbrake** (`Space` / `A` / `RB`), **or** turn hard at speed on throttle |
| **Tighten Drift Angle** | Steer **into** the turn |
| **Widen Drift / Straighten Out** | **Counter-steer** or release steering briefly |
| **Trigger Burnout Exit Boost** | Hold throttle while straightening out after a drift (> 0.45 s) |
| **Switch S-Curve Direction** | Flick opposite steering + tap brake/handbrake |

### Built-in Presets (Inside `Right Shift` Menu)

| Preset | Character |
| --- | --- |
| **Burnout Paradise** *(default)* | Effortless high-speed power-slides (~36°), strong anti-spinout protection, crisp exit boost |
| **Street Drift** | Tighter technical slides (~30°), brake/handbrake initiation for clean city driving |
| **Wide Sweeper** | Huge sweeping sideways arcs (~45°) with strong speed sustain |
| **Touge Grip-Drift** | Subtle sporty tail kick (~24°), weighty feel, no exit boost or reduce-grip flag |
| **Chaos Arcade** | Steer-to-drift instant sideways slides (~52°) and big exit boosts |

### Key Tuning Sliders

- **Initiation Mode**: `Hybrid (Burnout)`, `Brake / Handbrake only`, or `Steer-to-Drift (arcade)`
- **Steer Polarity**: `Auto-Detect` (recommended — locks automatically after your first normal turn), `Normal`, or `Inverted`
- **Target Drift Angle** (`15°–62°`): sweet-spot sideways slide angle
- **Entry Aggression** (`0.2x–2.5x`): how quickly the tail kicks out
- **Yaw Stability (Anti-Spin)** (`0.2x–2.5x`): ditch-saver / spin-out prevention strength
- **Mid-Drift Steer Control** (`0.2x–2.5x`): how strongly steering tightens or opens the arc
- **Speed Sustain** (`0.0–1.5`): keeps speed high through drifts instead of bogging down
- **Forward Thrust Assist** (`0.0–1.5`): helps SUVs, vans, and slower cars maintain long slides
- **Exit Snap Smoothness** (`0.2x–2.5x`): how smoothly the car straightens on exit
- **Exit Boost Strength** (`0.0–2.0`): Burnout-style surge boost when exiting a sustained drift
- **Reduce-Grip Assist**: toggles the vehicle's native `CVehicleECS_C0C` reduce-grip flag only during active drifts (for authentic tire smoke and skidmarks), restoring the original flag cleanly afterward
- **Motorcycles**: optional toggle to apply drift physics to bikes too
- **Drift HUD Pill**: minimal floating indicator showing `DRIFTING | angle | speed | charge` only while sliding
- **Telemetry**: expandable live panel showing vehicle type, grounded wheels, inputs, slip angle, yaw rate, detected steer polarity, and hook status

---

## Configuration & Logs

Settings auto-save (debounced) to **`BurnoutDriftVI.ini`** in the same folder as `BurnoutDriftVI.dll` (or `%LOCALAPPDATA%\BurnoutDriftVI\BurnoutDriftVI.ini` if the `mods\` folder is read-only).

Diagnostics are written to **`BurnoutDriftVI.log`** beside the config file.

---

## Troubleshooting

- **Mod does not appear in VODKA:** Make sure `BurnoutDriftVI.dll` is directly inside `<VODKA>\mods\` (not inside a subfolder), then click **Refresh** in the **Mods** tab.
- **Menu doesn't open on `Right Shift`:** Ensure the game window is focused. Check `BurnoutDriftVI.log` to verify the DLL loaded.
- **Overlay shows `"Pattern mismatch"`:** This build targets GTA VI Xbox Series **`1.0.2.1`** (`TimeDateStamp 0x6AF783D4`, `SizeOfImage 0x0B06D000`). Other game builds are safely left untouched.
- **Drifting turns the wrong way:** Open `Right Shift` → **Telemetry** and drive one normal turn; **Auto-Detect** locks automatically (`Pol: +1` or `-1`). You can also override **Steer Polarity** manually.
- **Cars feel too fast or too loose in drifts:** Lower **Forward Thrust Assist** / **Entry Aggression**, or pick the **Street Drift** or **Touge Grip-Drift** preset.
- **Uninstall:** Close the game, delete `BurnoutDriftVI.dll` (and optionally `BurnoutDriftVI.ini` / `BurnoutDriftVI.log`) from `<VODKA>\mods\`. No game files are ever modified!

---

## Build from Source

Requires **Visual Studio 2022 Build Tools** (C++ x64 workload + Windows SDK) and **CMake 3.20+**. Dear ImGui v1.91.9b is vendored under `third_party/imgui/` (MIT).

```powershell
# Open "x64 Native Tools Command Prompt for VS 2022" (or call vcvars64.bat)
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build --config Release
ctest --test-dir build --output-on-failure
```

Output binary: `build\BurnoutDriftVI.dll`  
Unit tests: `build\drift_physics_tests.exe`

---

## Disclaimer & Credits

- **No game files, game code, or copyrighted assets are included.** This project contains only original C++ physics/UI code and runtime signature patterns researched for offline single-player modding.
- Dear ImGui (`third_party/imgui/`) is Copyright (c) Omar Cornut, MIT License.
- Compatible with [VODKA](https://github.com/skuza-oss/vodka).
- Static ECS/vehicle offset references informed by community open-source research ([VISE](https://github.com/letilav0/VISE), [ViceHook](https://github.com/0x000NULL/vicehook), [Manual-6](https://github.com/jackonick/Manual-6)).

## License

Licensed under the [MIT License](LICENSE).
