# TurboEditor1988

**TurboEditor1988** — a Kate-class text editor wearing a Borland/Turbo
Vision shell, with cool-retro-term's CRT pipeline running over the whole window.

![TurboEditor1988 icon](packaging/turbo-kate.png)

## Install

Download `TurboEditor1988-x86_64.AppImage` from the
[latest release](https://github.com/DrXadium/TurboEditor1988/releases/latest),
make it executable, and run it:

```sh
chmod +x TurboEditor1988-x86_64.AppImage
./TurboEditor1988-x86_64.AppImage
```

Each release also carries `TurboEditor1988-x86_64.AppImage.sha256`, the
checksum the in-app updater verifies before replacing anything. Verify a
download by hand with `sha256sum -c TurboEditor1988-x86_64.AppImage.sha256`.

### Auto-update

On launch the app queries the repository's releases and, when a newer tag than
its own version exists, **Help → About** shows an *Update now* plate. Choosing
it downloads the new AppImage plus its `.sha256`, verifies the digest, and
swaps the installed file into place (an interrupted update leaves the previous
AppImage untouched). Releases are published manually — there is no CI
automation — so an update appears only when a new tag is published.

## What it is

TurboEditor1988 is a desktop text editor built on KDE's KTextEditor engine. The
editor itself is full-featured; the shell around it is deliberately DOS-era:
blue desktop, grey panels, double-line frames, `[ ]` checkboxes, green action
plates, and a CRT glass that can add scanlines, bloom, burn-in, phosphor colour,
and a rolling sweep line across the entire interface.

## Features

- KTextEditor editing: syntax highlighting, folding, block selection, search and
  replace, sessions, autosave and crash recovery.
- Turbo Vision chrome: TV menus, tab chips, spin boxes, dropdowns, modals and
  file pickers drawn by the project's own widgets — no native file dialogs.
- Four-stage CRT pipeline (burn-in → bloom → dynamic pass → static pass) ported
  from cool-retro-term and generalised for an edge-to-edge GUI with no bezel.
- Named effect profiles: save the current look under a name, keep several, and
  switch between them from Settings → CRT.
- A master **Enable CRT effects** switch that unloads the pipeline without
  losing the selected look.
- Phosphor and background colour pickers with the house colour-picker modal.
- Settings, sessions, recents and effect profiles persist between runs.

## Build

Requirements (Fedora package names; equivalent packages work elsewhere):

- CMake ≥ 3.31 and a C++20 compiler
- Qt 6.10: `qt6-qtbase-devel`, `qt6-qtdeclarative-devel`,
  `qt6-qtshadertools` (provides `qsb`)
- KF6: `kf6-ktexteditor-devel`, `kf6-sonnet-devel`,
  `kf6-syntax-highlighting-devel`

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j"$(nproc)"
```

Run it:

```sh
CRT_KATE_FX=1 ./build/turbo-kate
```

The effects pipeline is deliberately opt-in at the process level, so the
shaders are only instantiated when `CRT_KATE_FX` is set. The in-app master
switch then controls the look at runtime; the last chosen values are loaded on
the next launch.

The released AppImage sets `CRT_KATE_FX=1` in its own launcher, so downloading
it and running it is enough to get the CRT look. Start it plain with
`CRT_KATE_FX=0 ./TurboEditor1988-x86_64.AppImage`; the in-app master switch
still works either way.

## Tests

```sh
QT_QPA_PLATFORM=offscreen ctest --test-dir build -j4
bash scripts/run_qml_tests.sh tst_effectchain
bash scripts/run_qml_tests.sh tst_sweep
```

The QML suites also compile the shader sources with `qsb` and run the pixel
assertions in `scripts/check_fx_pixels.py`.

## Releases

Releases are manual (no CI): bump the version in `CMakeLists.txt`, tag `vX.Y.Z`
*before* building so `git describe` bakes it in, run
`scripts/make_appimage.sh`, publish a GitHub release carrying the AppImage and
its `.sha256`, and install atomically. The full checklist lives in the internal
`HANDOFF.md` (not published); the gist above is what a contributor needs to
produce an equivalent build.

## Configuration

Settings live in `~/.config/CRT-Kate/crt.ini` (the legacy storage directory is
kept so saved sessions and profiles survive the display-name change). Named
effect profiles are stored in the same file.

## Licence

GPL-3.0-or-later. See [LICENSE](LICENSE).

The CRT shaders and the effect model are adapted from
[cool-retro-term](https://github.com/Swordfish90/cool-retro-term), which is
GPL-3.0. KTextEditor and the KDE Frameworks are LGPL-2.1-or-later.
