# PocketOS-Ports

**ONE OS — ONE STYLE — EVERY (WEIRD) DEVICE.**

The experimental port laboratory for [PocketOS](https://github.com/vincentteuben/PocketOS).
No duplicated OS core, no permanent target branches, no changes to upstream required.
The exact upstream revision is recorded in `core.rev`; the build fetches it into
the ignored `.deps/PocketOS` directory. A clean checkout at that exact revision
can also be supplied with `POCKETOS_CORE_DIR`.

## Targets

| Target | Resolution | Native display | Qualification |
|---|---:|---|---|
| ascii-mono | 128×64 | packed 1BPP (1,024 bytes), 128×32 terminal cells | experimental |
| ascii-color | 240×135 | RGB565 / ANSI truecolor, 240×68 terminal cells | experimental |
| rv32-budget | 720×1280 default | QEMU bare RV32 instruction profiler | Dushi import; toolchain required |

The terminal targets use the real upstream Core, Silk, launcher, font and app
code. The shared renderer outputs Unicode half-blocks (`▀ ▄ █`) in a UTF-8
terminal. Color uses ANSI foreground/background truecolor (the source remains
RGB565), with a black lower half on the final odd-height row. Mono uses a fixed
weighted luminance threshold and packs pixels MSB-first. The upstream Core
still needs its RGB565 draw buffer: 1BPP describes the **native output**, not
the Core's internal framebuffer or total RAM. Damage blits update the retained
native buffer; unchanged frames are not emitted. Fixed landscape; no touch,
audio, networking or persistent storage yet. Compact app selection is enabled.

## Build and run (Linux/macOS)

Requires Git, Clang or GCC with C++17, Python 3 for fast tests, and a UTF-8
terminal with the target's full cell dimensions. For color, use a truecolor
terminal; reduce the font size to fit 240 columns × 68 rows. No SDL required.

```sh
sh build.sh fast
sh build.sh ascii-mono run
sh build.sh ascii-color run
# Or build, then launch directly:
sh build.sh ascii-mono
./build/ascii-mono
# Headless boot smoke checks:
sh build.sh ascii-mono --smoke
sh build.sh ascii-color --smoke
```

W/A/S/D = navigation; Space or Enter = select; [ and ] = previous/next page;
Backspace = return to launcher; Q or Ctrl-C = quit. Keep the terminal at least
as large as the target throughout the session. Terminal modes are restored
on normal exit and handled INT/TERM. The terminal must support Unicode blocks
and ANSI SGR sequences (truecolor for color target).

## Team Dushi — RV32 frame budget

The original profiler is imported from [Dushi's rv32-budget branch](https://github.com/mvdlinde74/PocketOS/tree/a5eeb92c68bcb4f21f904bc2266a28b441bf92ed/src/platform/rv32_budget).
Its six source files match the integrated upstream version at the pinned
Core revision; the build glue in this repo points at the separate Core checkout.
See [the target guide](ports/rv32-budget/README.md).

```sh
sh build.sh rv32-budget toolchain
sh build.sh rv32-budget selftest
sh build.sh rv32-budget count TIME FENIX
sh build.sh rv32-budget profile LAUNCHER
```

Requires QEMU RV32 and Espressif's pinned RISC-V toolchain; the explicit
toolchain command downloads about 307 MB. Counts measure retired instructions,
not device FPS. No physical Tab5 acceptance is implied.

## Contributing

- `main` is the integration branch; small short-lived `port/<name>` branches
  are for early experiments. Merge back after the port builds and its basic
  acceptance checks pass, then delete the experiment branch.
- Put each unusual target under `ports/<name>/`; document its dependencies,
  capabilities, controls, test command and known omissions.
- Adapt platform contracts, not Core internals. No copies of applications,
  UI or OS internals. Update the Core pin explicitly with regression tests.
- Run `sh build.sh fast` before merging. Targets with extra SDKs or hardware
  have explicit separate acceptance commands; never claim hardware acceptance
  from a simulator or renderer unit test.
