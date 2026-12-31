#!/bin/sh
# fake_core_slow_test.sh - hangs in the `-test` phase and records whether a
# real launch ever happens through FAKE_CORE_REAL_MARKER.
case "$*" in
  *-test*)
    echo "Xray 99.0.0-fake (fake core for tests)"
    echo "configuration test waiting"
    trap 'exit 0' TERM INT
    while true; do sleep 0.05; done
    ;;
  *)
    echo "Xray 99.0.0-fake (fake core for tests)"
    echo "real launch should not happen"
    if [ -n "$FAKE_CORE_REAL_MARKER" ]; then
      printf 'launched' > "$FAKE_CORE_REAL_MARKER"
    fi
    exit 0
    ;;
esac
