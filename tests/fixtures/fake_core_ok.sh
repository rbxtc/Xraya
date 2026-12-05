#!/bin/sh
# fake_core_ok.sh - fake core that passes `-test`, prints a started line on
# launch and stays alive until SIGTERM.
#
# Behavior:
#   - with -test: prints "Configuration OK." and exits 0
#   - real start: prints the started line, then waits for SIGTERM
#
# Logs intentionally go to stdout with an empty stderr, matching the real core.
case "$*" in
  *-test*)
    echo "Xray 99.0.0-fake (fake core for tests)"
    echo "Configuration OK."
    exit 0
    ;;
  *)
    # Real start: stdout only, split across two lines to exercise line buffering.
    echo "Xray 99.0.0-fake (fake core for tests)"
    echo "2026-01-01 00:00:00.000000 [Warning] core: Xray 99.0.0-fake started"
    # Stay alive until SIGTERM; the real core exits 0 on SIGTERM.
    trap 'exit 0' TERM INT
    while true; do sleep 0.05; done
    ;;
esac
