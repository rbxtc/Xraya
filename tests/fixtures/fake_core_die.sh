#!/bin/sh
# fake_core_die.sh - fake core that passes `-test` but exits with code 0
# immediately on a real start. Used to verify Starting -> Failed handling when
# the process terminates on its own.
case "$*" in
  *-test*)
    echo "Configuration OK."
    exit 0
    ;;
  *)
    echo "Xray 99.0.0-fake (fake core for tests)"
    exit 0
    ;;
esac
