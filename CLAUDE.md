# VibeMelo

Note-based pitch and time editor for recorded audio (vocals first): audio is analysed into notes drawn as blobs on a
pitch/time grid; each note's pitch, vibrato, drift, formants, level and timing can be edited and is resynthesised.
Ships as VST3, AU (macOS) and Standalone from one JUCE 8 / CMake codebase. macOS is the main target; the code must stay
cross-platform (macOS, Windows, Linux). Development and verification happen on this Linux box in a container.

## Layout

- `Source/Core/` — plain C++20, **no JUCE**. `Model/` (data model, the contract everything shares), `Analysis/`
  (pitch detection, note segmentation, key/chord/tempo detection), `DSP/` (resynthesis), `Edit/` (edit operations, macros,
  music math). Built as static lib `vm_core`.
- `Source/Engine/` — JUCE, no GUI: session, undo, background analysis and rendering, playback, file I/O, project files.
- `Source/Plugin/` — `juce::AudioProcessor`. `Source/UI/` — all components. `Source/CLI/` — `vibemelo-cli`.
- `Tests/Core/<Area>/*.cpp` → `vm_test_<area>` (no JUCE). `Tests/Engine/*.cpp` → `vm_test_engine`.
  `Tests/UI/*.cpp` → `vm_test_ui` (windowless UI logic; add the UI sources it needs to its target). Kit: `Tests/TestKit.h`.
- Sources are globbed (`CONFIGURE_DEPENDS`): adding a file needs no CMake edit. Includes are relative to `Source/`
  (`#include "Core/Model/Types.h"`).
- `melodyne-screenshots/` (gitignored) — reference screenshots of an existing commercial editor with `INDEX.md` describing
  each one. Use it to understand which features and workflows are expected. See "Originality".

## Build and run (Linux, podman; the host has no compiler)

    scripts/linux/build.sh [--target <name>]...   # all, or e.g. --target vm_test_dsp, VibeMelo_Standalone, VibeMelo_VST3, vibemelo-cli
    scripts/linux/test.sh [ctest args]            # ctest for the finished build
    scripts/linux/run.sh <cmd...>                 # any command in the container, repo mounted at the same path
    scripts/linux/shot.sh out/x.png [--size WxH] [--wait S] [--script file.sh] [-- app args]   # headless Standalone screenshot

- Output in `build-linux/` (override with `VIBEMELO_BUILD_DIR`). Test binaries: `build-linux/vm_test_<area>`; run one
  directly with `scripts/linux/run.sh build-linux/vm_test_dsp ["name filter"]`.
- Builds on this machine are serialised by a lock, so a build may wait for another checkout's build. Build only the
  targets you need.
- The container has python3 + numpy, sox, xdotool, imagemagick. There is no audio device and no window manager.
- A real solo vocal recording for testing (not redistributable, never commit it): `~/.cache/vibemelo/testdata/vocal.wav`
  (visible in the container at the same path). Synthesise other test signals in code.

## Rules

- **Originality.** The reference shows what the product category does; VibeMelo is its own product. Reproduce
  functionality and workflows, not the other product's identity: no use of its name, logos, icon artwork, colour scheme
  or trademarked terms in code, UI text or docs. VibeMelo has its own visual design (see `Source/UI/Theme.h` once it exists).
- Audio thread: no locks, no allocation, no file or message-thread calls. Hand data over with atomics / lock-free swaps.
- `Source/Core/Model/Types.h` is a shared contract: additive changes only.
- Keep `Source/Core` free of JUCE and platform headers. No GPL-only or closed dependencies; no network at build time
  beyond JUCE.
- Warnings are on (`-Wall -Wextra`); keep new code warning-free. Add tests for Core and Engine behaviour.
