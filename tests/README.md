# Tests

Xraya uses two test executables:

- `xraya_tests` is a `QCoreApplication` binary for pure logic tests covering
  parsers, configuration generation, persistence, probes and process
  supervision.
- `xraya_gui_tests` is a `QApplication` binary for widget-level regression
  tests covering layout, theming, map visibility and bottom-sheet bindings.

## Running

```bash
cmake -S . -B build -G Ninja
cmake --build build
ctest --test-dir build --output-on-failure
```

CTest applies `QT_QPA_PLATFORM=offscreen` and runs layout cases again at
1.25x, 1.5x and 2x scale factors. To run the GUI suite manually:

```bash
QT_QPA_PLATFORM=offscreen ./build/xraya_gui_tests
```

A single suite or case can be selected by name:

```bash
./build/xraya_tests TestUriParser
QT_QPA_PLATFORM=offscreen ./build/xraya_gui_tests drawerHeaderShowsNodeProtocolAndSpeed
```

## Layout

```text
tests/
  unit/       logic tests and the small self-registering test harness
  gui/        QApplication tests, fixtures and optional screenshot capture
  data/       subscription and parser input fixtures
  fixtures/   fake core scripts and Xray configuration fixtures
```

Test sources are compiled directly into their executable. The registry in
`unit/test_registry.h` relies on static initialization, so placing test code in
a static library could lead to an empty suite.

## Adding a test

Unit tests use `XRAYA_REGISTER_TEST(Name)` and implement the suite with Qt
Test. GUI tests are regular Qt Test slots inside `tests/gui/test_gui.cpp`.
Include `test_support.h` for temporary paths and file helpers.
