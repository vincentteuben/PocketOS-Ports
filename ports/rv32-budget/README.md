# PocketOS RV32 frame budget

`sh build.sh rv32-budget` runs the production Core, SILK and the Tab5 app
catalogue on an emulated RV32IMAFC processor and counts the instructions
that every rendered frame retires. The count is exact and repeatable: two
runs of the same tree give the same numbers on any host. No Tab5 is needed.

```
scenario               frames     first      mean       min       max   stack
LAUNCHER                   30    14.19    14.02     13.90     14.36    4000
HELLO                      30     2.54     2.36      2.24      2.70    2656
```

Use it to see what a change costs before it reaches a device, to find where
the instructions of a slow screen go, and to try a compiler setting.
**Instructions are not time.** Measure time on a Tab5.

## Commands

```sh
sh build.sh rv32-budget                      # every scenario, as a table
sh build.sh rv32-budget count TIME FENIX     # only these apps
sh build.sh rv32-budget profile LAUNCHER     # where the instructions go
sh build.sh rv32-budget compare base.tsv     # run again and compare with a saved run
sh build.sh rv32-budget selftest             # the tool checks itself
sh build.sh rv32-budget toolchain            # fetch the pinned compiler (307 MB)
```

`count` writes `build/<options>-<size>/budget.tsv` next to this file. Copy it
before a change, then `compare` prints the difference per scenario, says
whether every frame still has the same pixels, and fails when a scenario
costs more than 0.5% extra. `frames=N` sets the number of steady frames
(default 30).

`profile` samples the program counter about every 6,000 instructions, at
intervals that change every time, and prints the heaviest functions and
source lines per scenario. Each sample also holds the return address
register, so a routine that calls nothing is listed with its caller:

```
== LAUNCHER: 14.22 M per frame, 66353 samples
   92.4%    13.14  memmove
                   100% called from pocketos::Graphics::image(PocketOSImage const&, int, int, int, unsigned short)
    2.3%     0.33  pocketos::Graphics::text_at_height(int, int, PocketOSTextSize, int, unsigned short, char const*)
```

Sampling adds between one and two percent, so take totals from `count`.

| Variable | Default | Meaning |
| --- | --- | --- |
| `BUDGET_OPT` | `tab5` | `tab5`: the IDF default `-Og`, as the image is built today. `perf`: `-O2` (`CONFIG_COMPILER_OPTIMIZATION_PERF`). `size`: `-Os`. `o3`: `-O3 -fno-strict-aliasing` for the whole component. The options in `tab5_native/main/CMakeLists.txt` apply on top in every case, as they do in the IDF build. |
| `BUDGET_SIZE` | `720x1280` | Framebuffer size. |
| `BUDGET_SETTINGS` | `src/platform/tab5_native` | Directory with `pocket_os_settings.h`. |
| `RV32_CXX` | found | `riscv32-esp-elf-g++`. Searched in the Tab5 PlatformIO cache under `.pio`, `build/toolchain`, `PATH`, `~/.platformio` and `~/.espressif`. |
| `RV32_QEMU` | `qemu-system-riscv32` | Ubuntu: `sudo apt install qemu-system-misc`. macOS: `brew install qemu`. |

## What is the same as a Tab5 image

- The sources: `src/sources.sh`, with the Tab5 `pocket_os_settings.h`.
- The compiler: `riscv32-esp-elf` `esp-14.2.0_20251107`, which ESP-IDF 5.5.2
  and pioarduino 55.03.37 both pin for the ESP32-P4.
- The options: what ESP-IDF 5.5.2 gives a C++ source of an esp32p4 app,
  then the options of the Tab5 component and of single sources, which
  `build.sh` reads from the component's `CMakeLists.txt`. They were checked
  against the `compile_commands.json` that ESP-IDF 5.5.2 writes for
  `src/platform/tab5_native`. Two differences. `-Werror=all` is left out, so
  a diagnostic at another level is shown without hiding the measurement.
  `-march` leaves out the P4's own extensions (`xesppie` for the Tab5's chip
  revision): QEMU does not execute them, and for this tree the compiler
  writes the same assembly for every source with and without.
- The C library: newlib from the same toolchain. A Tab5 image calls the
  ESP32-P4 ROM for `memcpy`, `memmove` and `memset`. The ROM copies follow
  the same algorithms (checked against `esp32p4_rev0_rom.elf`): `memcpy`
  moves 36 bytes in 23 instructions when both pointers are aligned alike and
  single bytes otherwise, `memset` writes 16 bytes in 6, and `memmove`
  always moves single bytes. The toolchain's `memmove` spends seven
  instructions a byte going forwards where the ROM spends six; the other
  two are within 5%.

## What is not measured

- Time. Memory speed, caches, external RAM and interrupts are absent.
- The Tab5 platform layer, the panel transfer, PPA and every peripheral. The
  platform here is a framebuffer, a clock that advances one frame interval
  per loop, a scripted finger, storage in memory and fixed sensor values.
- FreeRTOS, other tasks, and the ESP-IDF components.

## Scenarios

`boot` runs the boot animation to its end. `LAUNCHER` is measured idle,
while a page is swiped away and back, and under a SILK notification. Each
catalogue app is launched through the console command the device uses:
`<APP> open` covers the launch and the SILK transition, `<APP>` the steady
frames after it. FENIX is also measured after one tap, in its 2D scene.

The columns are million instructions for the first frame, the mean, the
cheapest and the dearest frame, and the deepest stack use in bytes. The TSV
also holds one hash over every pixel of every frame of the scenario, and
the heap in use.

## How it works

`budget.cpp` is the platform and the scenarios. `machine.cpp` and
`machine.ld` are the reset code, the system calls of newlib over QEMU
semihosting, and the memory layout of QEMU's `virt` board. QEMU runs with
`-icount shift=0`, where the `minstret` counter of the emulated processor is
exact, and its timer advances one tick per hundred instructions; the
profile uses that timer. `report.py` reads the runs.
