<h1 align="left">
  <img src="mart_icon_transparent_512.png" width="40" alt="" align="top">
  Mart Desktop Pet
</h1>

Mart floats toward your cursor. When he touches it, the cursor becomes a bullet:
it gets fired away, ricochets around the monitor, and throws sparks every time it
hits an edge. **Wiggle your mouse** to cancel the velocity.

<p align="left">
  <img src="https://img.shields.io/badge/claude-%23D97757.svg?style=for-the-badge&logo=claude&logoColor=white" alt="Claude" />
  <img src="https://img.shields.io/badge/c%2B%2B-%2300599C.svg?style=for-the-badge&logo=cplusplus&logoColor=white" alt="C++" />
  <img src="https://img.shields.io/badge/Fuck%20it-Ship%20it-blue?style=for-the-badge" alt="Fuck it">
   <img src="https://img.shields.io/badge/LICENSE-THE%20UNLICENSE-red?style=for-the-badge" alt="LICENSE">
</p>

## Run
Double-click `Mart.exe`. No installer, no DLLs.

* Tray icon (Mart's face) -> right-click: toggle "Mart hits the cursor", **Mart Slide**, open another Mart,
  turn audio on/off, pick the **audio output device** (dropdown), or Quit
* **Ctrl+Alt+M** opens another Mart near the cursor; touching Marts merge and grow
* **Ctrl+Alt+Shift+M** toggles Mart Slide mode (same as the tray menu item)
* **Ctrl+Alt+Q** quits from anywhere
* Mart won't hit while you're holding a mouse button (so he can't fling a window you're dragging)

## Slide mode

Toggle it with **Ctrl+Alt+Shift+M** or from the tray menu. In slide mode Mart acts like a nextbot: he circles your cursor, stops for a beat to wind up, then locks on and charges. After a hit he circles again, and he won't lock on while the cursor is still flying around (wiggle it back under control first).

With several Marts, **every** Mart switches to slide mode and runs its own circle / wind-up / charge cycle, and any of them can land the hit. Sliding Marts never merge; merging works as before when slide mode is off.

## Audio

Mart mixes his own sound (WASAPI) from clips embedded in the exe, so the tray menu's **Audio output device** dropdown can send it to any playback device. "System default" follows whatever Windows is currently using. The choice is remembered. If the saved device is unplugged, Mart falls back to the default until it comes back.

If there's no sound, `%TEMP%\MartDesktopPet\audio.log` records what the audio setup did and the exact step/HRESULT where it failed. If WASAPI can't be opened at all, Mart falls back to plain waveOut on the default device.

To change the clips, edit the MP3s in `assets/` and run `python tools/make_audio.py` (needs `pip install miniaudio`) to rebuild `assets/audio.bin`.

## Tuning
Everything is in `Config` at the top of `src/mart_sim.h`:
launchSpeed, martMaxSpeed, martTurnRate, hitCooldown, brakePerWiggle, wiggleMinSpeed, ...

## Build
Linux (cross-compile):  `./build.sh`   (needs `mingw-w64`)
Windows (MSYS2/MinGW):
    windres mart.rc -O coff -o build/mart_res.o
    g++ -std=c++17 -O2 -mwindows -static src/main.cpp build/mart_res.o -o build/Mart.exe -luser32 -lgdi32 -lshell32 -lwinmm -ladvapi32 -lole32

Tests (headless, any OS):  `g++ -std=c++17 tests/sim_test.cpp -o sim_test && ./sim_test`  and  `g++ -std=c++17 tests/mixer_test.cpp -o mixer_test && ./mixer_test`

Renderer stress benchmark (run from the repository root; reports simulation and 1080p render milliseconds per frame while scaling up to 16 extra Marts):  `g++ -O2 -std=c++17 tests/render_bench.cpp -o render_bench && ./render_bench`

## Layout
* `src/mart_sim.h`  - Mart AI, cursor bullet, ricochet, wiggle detector, particles (no OS code)
* `src/mart_gfx.h`  - software renderer (sprites, sparks, glows, dirty rects)
* `src/main.cpp`    - Win32 overlay window, tray, hotkey, main loop
* `tools/make_frames.py` - slices the Mart GIFs into frame blobs (embedded in the exe)

Right-click the tray icon and uncheck **Audio** to mute Mart. The setting is saved in the current Windows user's registry and persists across launches.

Audio files are loaded from `assets` beside `Mart.exe`, or from the project-level `assets` folder when `Mart.exe` is in `build/`. The OGG clips have MP3 copies for Windows MCI playback.

If the overlay ever shows stale pixels on your machine, run `Mart.exe --full` (pushes the whole surface every frame).
