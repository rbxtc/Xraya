# Architecture

Xraya is a native Qt Widgets application that turns user-managed node
profiles into a running `xray-core` process.

```text
Qt Widgets UI  ──signals/slots──▶  domain services  ──QProcess──▶  xray-core
      ▲                                  │
      └──────────── state / stats ───────┘
```

There is no server, database or plugin runtime. The application reads local
JSON files, parses share links, builds an Xray configuration, starts one child
process and renders its state.

## Modules

| Directory | Responsibility |
| --- | --- |
| `src/core/` | Models (`Profile`, `Subscription`, `Settings`), routing rules and the `ConnectionController` state machine. |
| `src/parser/` | Share-URI, Clash, sing-box and YAML parsing. Pure functions with no I/O. |
| `src/net/` | Subscription fetching, GeoIP lookup, HTTP delay probing and route tracing. |
| `src/store/` | `ProfileStore`, the single in-memory owner of profiles and subscriptions, with explicit persistence. |
| `src/support/` | Paths, logging, atomic JSON storage, redaction, system proxy and autostart helpers. |
| `src/xray/` | `ConfigBuilder` (pure), `XrayProcess` (the only process launcher) and `StatsPoller`. |
| `src/ui/` | Material 3 Expressive widget library built on Qt Widgets. |
| `src/` | Application shell (`MainWindow`), map view, bottom sheet and the four main pages. |
| `resources/` | Stylesheet template, SVG icons, fonts and world map data, compiled into the binary. |

The application compiles into the `xraya_core` static library. The executable
and both test binaries link the same library and the same UI resources.

## Connection flow

1. `ConnectionController::connect()` validates the selected profile and the
   configured core path.
2. `ConfigBuilder::pickPortPair()` selects two free local ports.
3. `ConfigBuilder::build()` produces the Xray JSON configuration.
4. The previous `config.json` is renamed to `config.json.bak`; the new file is
   written atomically with owner-only permissions.
5. `XrayProcess` validates the configuration with `xray run -test`, acquires a
   single-instance lock, removes stale processes and launches the core.
6. The process reports `ready()` after the SOCKS inbound accepts connections.
7. `StatsPoller` queries the stats API and emits uplink/downlink rates.

`Connected` means the local proxy ports are usable. It does not prove that the
remote node can reach the internet; that is measured separately by the real
HTTP delay probe.

## Threading model

All application objects live on the GUI thread and communicate through Qt
signals and slots. Process I/O, socket probes and timers are asynchronous; no
worker threads are required. Long-running operations expose progress through
signals rather than blocking the event loop.

## Persistence

- `profiles.json` and `subscriptions.json` live in the data directory.
- `settings.json` lives in the configuration directory.
- Writes go through `JsonStore`, which writes a temporary file, flushes it and
  renames it into place. Corrupt files are quarantined instead of deleted.
- Profile and subscription changes are saved explicitly by the owning page.

## UI structure

`MainWindow` owns a stacked page host (Map, Nodes, Routing, Logs, Settings) and
a persistent sidebar. The map page hosts `MapView`, `MapPane` and the
`BottomSheet`. The bottom sheet has collapsed, half and expanded detents and
contains the connection summary plus four live-data cards. Pages never launch
processes directly; they call domain services and react to signals.

## Testing

- `xraya_tests` runs logic tests with `QCoreApplication`.
- `xraya_gui_tests` runs widget tests with `QApplication` and the offscreen
  platform plugin.
- Both targets are registered with CTest; layout cases are repeated at 1.25x,
  1.5x and 2x scale factors.

## Extension points

- New share-link protocols are added as parser functions and registered in
  `UriParser`.
- New outbound fields belong in `ConfigBuilder` and `Profile`.
- New UI components should be implemented in `src/ui/M3.*` and painted from
  `Theme::palette()` rather than styled through object names.
