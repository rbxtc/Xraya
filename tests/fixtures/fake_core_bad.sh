#!/bin/sh
# fake_core_bad.sh - fake core whose `-test` run fails with exit code 23
# (invalid configuration), matching the real core's error wording.
case "$*" in
  *-test*)
    echo "Xray 99.0.0-fake (fake core for tests)"
    echo "Failed to start: main: failed to load config files: [config.json] > infra/conf: unknown config id: tuic"
    exit 23
    ;;
  *)
    echo "Xray 99.0.0-fake (fake core for tests)"
    exit 23
    ;;
esac
