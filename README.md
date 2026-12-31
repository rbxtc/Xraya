# Xraya

## Project Overview

**Xraya** is a lightweight, native C++23 / Qt6 Widgets desktop GUI client for
[`Xray-core`](https://github.com/XTLS/Xray-core) on Linux. It is designed with
Material 3 Expressive aesthetics and targets KDE Plasma and pure Wayland
desktops while remaining usable on any X11 desktop.

Xraya does not implement a proxy protocol itself. It manages profiles and
subscriptions, generates a valid Xray configuration, launches and supervises
the `xray` process, and presents connection state, traffic and diagnostics in
a single native window.

## Key Features

- **Map-centric overview** with a custom-painted world map, node markers,
  route arcs and optional route tracing.
- **Subscription and profile management** for `VLESS`, `VMess`, `Trojan` and
  `Shadowsocks`, including manual node creation and share-URI import/export.
- **Latency measurement** with TCP connect probes and real HTTP delay probes
  performed through the active tunnel.
- **Routing and Geo resources**: rule-based, global-proxy and direct modes,
  editable routing rules, and offline or online GeoIP lookup.
- **Real-time traffic monitoring** powered by the Xray Stats API, with
  dual-series downlink/uplink charts.
- **System integration**: system proxy control, terminal proxy environment
  export, XDG autostart, and a system tray menu.
- **Diagnostics**: live logs, effective `config.json` preview, core version and
  PID reporting, and connection error codes with human-readable descriptions.
- **Material 3 Expressive UI** with light/dark themes, accent-color palettes,
  HiDPI support and animated bottom-sheet navigation.

## Requirements & Dependencies

- Linux desktop (KDE Plasma / Wayland recommended)
- C++23 compiler: GCC 14+ or Clang 17+
- CMake 3.24 or newer (Ninja recommended)
- Qt 6.5 or newer with the following modules:
  - `Core`, `Gui`, `Widgets`, `Network`
  - `Test` (unit and GUI tests)
  - `Svg` (optional; required for themed SVG icons)
- `xray-core` installed at `/usr/bin/xray`, or a path configured in the
  application settings

## Build & Run

```bash
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build
./build/xraya
```

Run the full test suite with CTest:

```bash
ctest --test-dir build --output-on-failure
```

The test targets set `QT_QPA_PLATFORM=offscreen` themselves, so no display
server is required. Unit tests cover parsing, configuration generation,
process supervision and persistence; GUI tests cover layout, theming and the
bottom-sheet data bindings.

## Project Structure & Configuration

```text
src/
  core/       domain models, settings, routing rules, connection state machine
  parser/     share-URI, Clash, sing-box and YAML parsers
  net/        subscription fetching, GeoIP lookup, delay and route probes
  store/      profile and subscription persistence
  support/    paths, logging, JSON storage, system proxy, autostart
  xray/       config builder, core process lifecycle, stats polling
  ui/         Material 3 Expressive widget library
  *.cpp/.h    application shell, map view, bottom sheet and main pages
resources/    stylesheet, icons, fonts and world map data
tests/
  unit/       logic tests (QCoreApplication)
  gui/        widget and pixel-level tests (QApplication, offscreen)
  data/       parser and subscription fixtures
  fixtures/   fake core scripts and Xray configuration fixtures
tools/        standalone UI and contrast probes
```

Runtime data is stored in the standard XDG locations:

- `~/.local/share/Xraya/`
  - `profiles.json`, `subscriptions.json`
  - `config/config.json` (generated for `xray-core`)
  - `config/config.json.bak`
  - `geo-cache.json`, `geo/`
  - `logs/`, `runtime/`
- `~/.config/Xraya/settings.json`

Set `XRAYA_DATA_DIR` to relocate both data and configuration directories.

## License

Xraya's source code is licensed under the [GNU General Public License,
version 3 or any later version](LICENSE) (`GPL-3.0-or-later`).

Bundled third-party assets retain their own terms. See the [icon license](resources/icons/LICENSE.txt)
and the SIL Open Font License notices for [JetBrains Mono](resources/fonts/OFL-JetBrainsMono.txt)
and [Noto Sans SC](resources/fonts/OFL-NotoSansSC.txt).
