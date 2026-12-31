#!/bin/sh
# fake_core_no_listen.sh - passes `-test`, prints a started line on a real
# launch, but never opens the configured socks/http listeners.
case "$*" in
  *-test*)
    echo "Xray 99.0.0-fake (fake core for tests)"
    echo "Configuration OK."
    exit 0
    ;;
  *)
    echo "Xray 99.0.0-fake (fake core for tests)"
    echo "2026-01-01 00:00:00.000000 [Warning] core: Xray 99.0.0-fake started"
    trap 'exit 0' TERM INT
    while true; do sleep 0.05; done
    ;;
esac
