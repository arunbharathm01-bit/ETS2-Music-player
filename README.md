# ETS2 Legacy Radio & Music Player HUD

A lightweight, self-contained **32-bit (x86) C++ plugin and DirectX 9 proxy DLL** for **Euro Truck Simulator 2** (built and tested for legacy **v1.3.1s** as well as newer Telemetry SDK builds). It adds an in-game local audio player with **track duration scrubbing**, global hotkeys, and a toggleable DirectX 9 mini-player overlay—with zero external DLL dependencies.

---

## Features
* **Track Duration Scrubbing:** Jump forward or backward by 10 seconds with hotkeys, or click/drag directly on the in-game timeline bar.
* **Multi-Format Audio Engine:** Powered by `miniaudio` (`v0.11.26`), supporting `.mp3`, `.wav`, and `.flac` files with automatic folder scanning (`Documents\Euro Truck Simulator 2\music\`) and auto-advance.
* **Fixed-Function D3D9 Overlay:** Renders a clean mini-player HUD (track title, `MM:SS / MM:SS`, interactive timeline, volume, and track counter) using pure D3D9 state blocks—no `d3dx9` or ImGui dependencies.
* **Legacy & Modern Compatibility:** Works as a drop-in `d3d9.dll` proxy for early ETS2 versions (`1.3.1s` using `Direct3D9Ex`) and exports SCS Telemetry SDK v1.0 symbols (`scs_telemetry_init` / `scs_telemetry_shutdown`).
* **Zero Runtime Dependencies:** Statically linked PE32 binary relying only on standard Windows system DLLs (`d3d9`, `msvcrt`, `kernel32`, `user32`, `gdi32`, `shell32`).

---

## Installation

### Method A: ETS2 v1.3.1s (D3D9 Proxy Mode)
1. Download or build `d3d9.dll` (32-bit PE32).
2. Copy `d3d9.dll` directly into your game's `bin\win_x86\` folder (next to `eurotrucks2.exe`).
3. Place your `.mp3`, `.wav`, or `.flac` files inside `Documents\Euro Truck Simulator 2\music\`.
4. Launch the game.

### Method B: ETS2 v1.4.1+ (Telemetry SDK Plugin Mode)
1. Rename the DLL.
2. Place it inside `<ETS2_Install_Folder>\bin\win_x86\plugins\`.

---

## Controls & Hotkeys
*(Active only while the Euro Truck Simulator 2 window has focus)*

| Keybind | Action |
| :--- | :--- |
| **`F8`** | Toggle mini-player HUD overlay |
| **`Ctrl + Space`** | Play / Pause |
| **`Ctrl + Right Arrow`** | Scrub forward `+10s` |
| **`Ctrl + Left Arrow`** | Scrub backward `-10s` |
| **`Ctrl + Up Arrow`** | Next track |
| **`Ctrl + Down Arrow`** | Previous track |
| **`Page Up` / `Page Down`** | Volume `+5%` / `-5%` |
| **Mouse Click (on HUD)** | Click anywhere on the progress bar to scrub |

---

## Building from Source

### Windows (MinGW-w64 / MSYS2)
```bat
build.bat
```

### Linux Cross-Compile (`i686-w64-mingw32-g++`)
```bash
chmod +x build.sh
./build.sh
```

Both build scripts compile the 32-bit DLL, verify PE32 exports, and run the automated D3D9 test harness (`test/host.exe`) to validate audio playback, hotkeys, and pixel read-back.

---

## Project Structure
```text
├── include/
│   ├── miniaudio.h           # Single-header audio decoding & playback engine
│   ├── scssdk.h              # Self-contained SCS Telemetry SDK v1.0 headers
│   ├── scssdk_telemetry.h
│   └── scssdk_value.h
├── src/
│   └── plugin.cpp            # D3D9 proxy/hooks, audio engine, hotkeys, and HUD renderer
├── test/
│   └── host.cpp              # Synthetic D3D9 host harness with back-buffer verification
├── build.bat                 # Windows build & test script
└── build.sh                  # Linux cross-compile build script
```

---

## License
MIT License — free to use, modify, and distribute.
