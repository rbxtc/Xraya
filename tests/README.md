# Tests

Xraya uses a separate executable for each test layer.

- `xraya_tests` is a `QCoreApplication` binary for pure logic tests covering
  parsers, configuration generation, persistence, probes and process
  supervision.
- `xraya_gui_tests` is a `QApplication` binary for widget-level regression
  tests covering layout, theming, map visibility and bottom-sheet bindings.

## Running in isolation

Keep builds, temporary data, logs and screenshots in the sibling work directory.
The following commands require Linux user and network namespace support.
They do not change host networking.

~~~bash
export W="$(dirname "$PWD")/xraya-work"
mkdir -p "$W"/{tmp,run,config,cache,data,state}
chmod 700 "$W/run"
export TMPDIR="$W/tmp" XDG_RUNTIME_DIR="$W/run"
export XDG_CONFIG_HOME="$W/config" XDG_CACHE_HOME="$W/cache"
export XDG_DATA_HOME="$W/data" XDG_STATE_HOME="$W/state"
export DBUS_SESSION_BUS_ADDRESS="unix:path=$W/run/invalid"
export DBUS_SYSTEM_BUS_ADDRESS="unix:path=$W/run/invalid"
unset http_proxy https_proxy all_proxy HTTP_PROXY HTTPS_PROXY ALL_PROXY

cmake -S . -B "$W/build-release" -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build "$W/build-release" -j 3
unshare -rnm -- bash -ec '
  mount --make-rprivate /
  mount --bind "$TMPDIR" /tmp
  ip link set lo up
  exec ctest --test-dir "$W/build-release" --output-on-failure -j 1
'
~~~

CTest repeats layout cases at 1.25x, 1.5x and 2x scale factors. The full GUI
suite runs at 1x. The unit executable accepts one suite-name substring.
The GUI executable accepts Qt Test function names. Always rebuild after source
changes before using test results.

Helper peer-credential cases require an unprivileged wheel UID. Run the same
private mount and network setup with
unshare -nm --map-current-user --keep-caps, retaining the invoking UID.
A root-mapped run skips those cases. Record its skipped count and the separate
UID-preserving result. CaptureNamespaceSmokeTest and helper capture tests run
real nft, iptables, ip and Xray commands inside private network namespaces.
Never execute those checks against host rules or routes.

Run CaptureModeProtocolTest after dropping the namespace capabilities.
CAP_DAC_OVERRIDE would let a non-root process connect to a mode-0000 socket
and invalidate the permission-denial test. After the private mount and network
setup, run the following in the UID-preserving namespace.

~~~bash
setpriv --bounding-set=-all --inh-caps=-all --ambient-caps=-all --no-new-privs \
  "$W/build-release/xraya_tests" CaptureModeProtocolTest
~~~

Run XrayBinaryValidationTest separately with the original UID mapping so the
installed binary's root ownership is visible. This suite only validates
paths and executes the validated file descriptor with the version argument.
The helper lifecycle suite repeats the startup disconnect scenario 16 times
and checks notification order, process termination, socket destruction,
busy rejection and a clean reconnect.

## Sanitizers and runtime evidence

Use separate external build trees for Release, ASan plus UBSan, and TSan.
Run their network suites serially. Example sanitizer flags for Clang are
-O1 -gline-tables-only -fno-omit-frame-pointer -fsanitize=address,undefined
or -fsanitize=thread. Apply the matching flag to executable linker options.
Keep leak detection and halt-on-error enabled during the ASan acceptance run.

RealXrayE2ETest uses /usr/bin/xray as an actual loopback peer and checks payloads
through SOCKS5 and HTTP. Local upstream servers provide deterministic normal,
forbidden, truncated, oversized and stalled responses. Both connection and
latency tests distinguish complete and truncated 403 responses. The GUI suite
reloads latency data during the final completion signal and exercises rollback
when the backup destination is blocked. Configuration tests
assert exact public JSON fields independently of Xray's permissive parser.
Fake-core tests separately exercise process failure and rollback paths.

Record actual pass, fail and skipped totals. Missing kernel features,
namespace permissions or sanitizer runtime limitations are unverified checks.
Third-party sanitizer findings need a standalone control reproducer before
attribution. An unsuppressed failing run remains a failing run in the report.

## Motion and screenshots

Set XRAYA_FORCE_MOTION=1 for animated lifecycle and rapid reversal tests.
Set XRAYA_REDUCED_MOTION=1 for the static path. Use separate processes because
the motion policy is cached.

Set XRAYA_SHOT_DIR to an external directory and run the GUI function
captureScreenshotsWhenRequested. Repeat with QT_SCALE_FACTOR set to 1, 1.25,
1.5 and 2. The probe captures dark and light fixtures at compact, standard and
large logical window sizes. Simulated connected screenshots are visual
fixtures. They provide no network readiness evidence.

~~~bash
cat > "$W/offscreen.json" <<'JSON'
{"screens":[{"name":"audit","width":3840,"height":2160,"logicalDpi":96,"logicalBaseDpi":96}]}
JSON
QT_QPA_PLATFORM="offscreen:configfile=$W/offscreen.json" QT_SCALE_FACTOR=1 \
XRAYA_SHOT_DIR="$W/after/100" \
  "$W/build-release/xraya_gui_tests" captureScreenshotsWhenRequested
~~~

Run the screenshot command inside the same isolation wrapper used for tests.
Keep comparison images and the final verification report outside the repository.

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
