# Mart (desktop pet)

Mart floats toward your cursor. When he touches it, the cursor becomes a bullet:
it gets fired away, ricochets around the monitor, and throws sparks every time it
hits an edge. **Wiggle your mouse** to cancel the velocity.

## Run
Double-click `Mart.exe`. No installer, no DLLs.

* Tray icon (Mart's face) -> right-click: toggle "Mart hits the cursor", or Quit
* **Ctrl+Alt+M** opens another Mart near the cursor; touching Marts merge and grow
* **Ctrl+Alt+Q** quits from anywhere
* Mart won't hit while you're holding a mouse button (so he can't fling a window you're dragging)

## Tuning
Everything is in `Config` at the top of `src/mart_sim.h`:
launchSpeed, martMaxSpeed, martTurnRate, hitCooldown, brakePerWiggle, wiggleMinSpeed, ...

## Build
Linux (cross-compile):  `./build.sh`   (needs `mingw-w64`)
Windows (MSYS2/MinGW):
    windres mart.rc -O coff -o build/mart_res.o
    g++ -std=c++17 -O2 -mwindows -static src/main.cpp build/mart_res.o -o build/Mart.exe -luser32 -lgdi32 -lshell32 -lwinmm

Tests (headless physics, any OS):  `g++ -std=c++17 tests/sim_test.cpp -o sim_test && ./sim_test`

## Layout
* `src/mart_sim.h`  - Mart AI, cursor bullet, ricochet, wiggle detector, particles (no OS code)
* `src/mart_gfx.h`  - software renderer (sprites, sparks, glows, dirty rects)
* `src/main.cpp`    - Win32 overlay window, tray, hotkey, main loop
* `tools/make_frames.py` - slices the GIF into `assets/frames.bin` (embedded in the exe)

If the overlay ever shows stale pixels on your machine, run `Mart.exe --full` (pushes the whole surface every frame).
