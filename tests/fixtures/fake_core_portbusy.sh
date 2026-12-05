#!/bin/sh
# fake_core_portbusy.sh - fake core that passes `-test` but fails on a real
# start with exit code 255 because the inbound port is already in use.
# This distinguishes port conflicts (255) from configuration errors (23).
case "$*" in
  *-test*)
    echo "Xray 99.0.0-fake (fake core for tests)"
    echo "Configuration OK."
    exit 0
    ;;
  *)
    echo "Xray 99.0.0-fake (fake core for tests)"
    echo "Failed to start: app/proxyman/inbound: failed to listen TCP on 10808 > transport/internet: failed to listen on address: 127.0.0.1:10808 > transport/internet/tcp: failed to listen tcp on 127.0.0.1:10808 > listen tcp 127.0.0.1:10808: bind: address already in use"
    exit 255
    ;;
esac
