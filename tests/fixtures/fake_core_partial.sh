#!/bin/sh
# fake_core_partial.sh - emits trailing bytes without a newline in both the
# `-test` and real phases, then exits.
case "$*" in
  *-test*)
    echo "Configuration OK."
    printf 'partial-test-tail'
    exit 0
    ;;
  *)
    echo "Xray 99.0.0-fake (fake core for tests)"
    echo "2026-01-01 00:00:00.000000 [Warning] core: Xray 99.0.0-fake started"
    printf 'partial-runtime-tail'
    exit 0
    ;;
esac
