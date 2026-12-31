#!/bin/sh
# fake_core_stderr.sh - writes markers to stderr in both the `-test` and real
# phases to verify merged-channel log capture and level grading.
case "$*" in
  *-test*)
    echo "Configuration OK."
    echo "[Warning] test stderr marker" >&2
    exit 0
    ;;
  *)
    echo "Xray 99.0.0-fake (fake core for tests)"
    echo "[Error] runtime stderr marker" >&2
    exit 0
    ;;
esac
