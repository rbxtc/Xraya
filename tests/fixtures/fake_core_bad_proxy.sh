#!/bin/sh
# fake_core_bad_proxy.sh - opens the configured socks/http listeners but
# rejects SOCKS5 authentication so tunnel probing must fail.
SCRIPT_DIR=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
FAKE_CORE_REJECT_SOCKS=1 exec "$SCRIPT_DIR/fake_core_ok.sh" "$@"
