<h1>
  <picture>
    <source media="(prefers-color-scheme: dark)" srcset="Resources/Logo/vibemelo-logo-dark.svg">
    <img src="Resources/Logo/vibemelo-logo-light.svg" alt="VibeMelo" height="72">
  </picture>
</h1>

Note-based pitch and time editor for recorded audio. A recording (vocals first) is analysed into notes shown on a
pitch/time grid; each note's pitch, vibrato, drift, formants, level and timing can be edited and is resynthesised
from the original audio. One JUCE 8 / CMake codebase builds a VST3, an AU (macOS) and a standalone app.

Status: first build. Developed and verified on Linux only; the macOS and Windows builds have not been run yet.
`docs/DEFERRED-SCOPE.md` lists what is deliberately not in this version (polyphonic editing, sound editor, ARA).

## Build

Requirements: CMake 3.22+, a C++20 compiler, git. JUCE 8.0.12 is fetched by CMake on first configure
(or pass `-DVIBEMELO_JUCE_DIR=/path/to/JUCE` to use a local checkout).

### macOS (Xcode command line tools or Xcode 14+)

    cmake -B build -G Xcode                      # or: -G Ninja -DCMAKE_BUILD_TYPE=Release
    cmake --build build --config Release

Builds a universal (arm64 + x86_64) binary for macOS 11+. Products, under `build/VibeMelo_artefacts/Release/`:

- `Standalone/VibeMelo.app`
- `VST3/VibeMelo.vst3` → copy to `~/Library/Audio/Plug-Ins/VST3/`
- `AU/VibeMelo.component` → copy to `~/Library/Audio/Plug-Ins/Components/` (then `killall -9 AudioComponentRegistrar`
  or log out and in so hosts rescan)

Add `-DCMAKE_OSX_ARCHITECTURES=arm64` to build for the host architecture only. The products are unsigned; to run a
copy built on another Mac, clear the quarantine flag (`xattr -dr com.apple.quarantine <product>`) or sign it.

### Windows (Visual Studio 2022)

    cmake -B build -G "Visual Studio 17 2022"
    cmake --build build --config Release

### Linux

With a compiler and the JUCE dependencies installed (see `scripts/linux/Containerfile` for the package list):

    cmake -B build -G Ninja -DCMAKE_BUILD_TYPE=Release && cmake --build build

Or without installing anything but podman, inside the project's build container:

    scripts/linux/build.sh            # everything, into build-linux/
    scripts/linux/test.sh             # unit tests
    scripts/linux/shot.sh out/x.png   # headless screenshot of the Standalone

### Tests

    ctest --test-dir build --output-on-failure      # add -C Release with Xcode / Visual Studio

`-DVIBEMELO_BUILD_TESTS=OFF` skips them.

## Using it

- Standalone: File → Import Audio (or drop a file on the window). Projects are saved as `.vibemelo` files, which
  contain the audio, the analysis and all edits.
- In a DAW: insert VibeMelo on the track, arm Transfer in the plugin, play the passage in the host; the audio is
  recorded into the plugin and analysed when the host stops. From then on the plugin plays the edited audio in
  sync with the host wherever material was transferred and passes the track through elsewhere. Everything is
  stored in the DAW session.
- `vibemelo-cli` (built next to the plugin) analyses, renders and inspects files and projects without the GUI;
  run it without arguments for help.

## Layout

See `CLAUDE.md` for the source layout, the build scripts and the project rules.

## Licence note

JUCE is used under its AGPLv3 option unless you hold a commercial JUCE licence; distributing binaries means
complying with one or the other.

## Logo

`Resources/Logo/` holds the logo. The SVGs are the sources: `vibemelo-icon.svg` (square tile),
`vibemelo-app-icon.svg` (tile with margin and shadow, used as the app icon via `ICON_BIG`), and
`vibemelo-logo-dark.svg` / `vibemelo-logo-light.svg` (tile plus wordmark for dark / light backgrounds; the
lettering is converted to outlines, so no font is needed). The PNGs are renders of those SVGs.
