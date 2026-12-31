#!/usr/bin/env bash
#
# Xraya capture helper install / uninstall / status script.
#
# Contract: docs/capture-modes.md section 2.8.
#   - Installs only static artifacts (binary, systemd units, Polkit, tmpfiles).
#   - Contains no runtime rule-application logic: nft/iptables rules are generated
#     and applied only by xraya-capture-helper in response to GUI enable requests.
#   - Idempotent: repeated --install overwrites and daemon-reloads without error.
#
# Usage:
#   sudo ./scripts/install-capture-helper.sh            # install/upgrade
#   sudo ./scripts/install-capture-helper.sh --uninstall
#      ./scripts/install-capture-helper.sh --status
set -euo pipefail

PREFIX="${PREFIX:-/usr/local}"
LIBEXEC="$PREFIX/libexec"
UNIT_DIR="/etc/systemd/system"
POLICY_DIR="/usr/share/polkit-1/actions"
RULES_DIR="/etc/polkit-1/rules.d"
TMPFILES_DIR="/etc/tmpfiles.d"
HELPER="$LIBEXEC/xraya-capture-helper"
REPO_ROOT="$(cd -- "$(dirname -- "$0")/.." && pwd)"
if [ -z "${SRC_HELPER:-}" ]; then
  if [ -x "$REPO_ROOT/build/xraya-capture-helper" ]; then
    SRC_HELPER="$REPO_ROOT/build/xraya-capture-helper"
  else
    SRC_HELPER="$REPO_ROOT/build/xraya_capture_helper"
  fi
fi
SRC_PKG="${SRC_PKG:-$REPO_ROOT/packaging}"

# All absolute path constants are checked individually before deletion on uninstall.
UNIT_SOCKET="$UNIT_DIR/xraya-captured.socket"
UNIT_SERVICE="$UNIT_DIR/xraya-captured.service"
POLICY_FILE="$POLICY_DIR/org.xraya.capture.policy"
RULES_FILE="$RULES_DIR/49-xraya-capture.rules"
TMPFILES_FILE="$TMPFILES_DIR/xraya-capture.conf"

log() { printf '%s\n' "$*"; }
die() { printf 'Error: %s\n' "$*" >&2; exit 1; }

# Atomically replace a target via a same-directory temp file plus rename. This
# avoids ETXTBSY while the old helper is running and never leaves a partial file.
install_atomic() {
  local mode="$1" src="$2" dest="$3" dir tmp
  dir="$(dirname -- "$dest")"
  install -d -m 0755 -o root -g root -- "$dir"
  tmp="$(mktemp "${dest}.new.XXXXXX")" \
    || die "Cannot create temporary file: ${dest}.new.XXXXXX"
  if ! install -m "$mode" -o root -g root -- "$src" "$tmp"; then
    rm -f -- "$tmp"
    die "Install failed: $src -> $dest"
  fi
  if ! mv -f -- "$tmp" "$dest"; then
    rm -f -- "$tmp"
    die "Replace failed: $dest"
  fi
}

render_service() {
  local template="$1" helper="$2"
  while IFS= read -r line || [ -n "$line" ]; do
    case "$line" in
      ExecStart=*)
        printf 'ExecStart=%s --socket /run/xraya/capture.sock --state /run/xraya/capture-state.json\n' "$helper"
        ;;
      *)
        printf '%s\n' "$line"
        ;;
    esac
  done < "$template"
}

require_root() {
  [ "$(id -u)" -eq 0 ] || die "Run as root (sudo $0)"
}

preflight() {
  case "$PREFIX" in
    /*) ;;
    *) die "PREFIX must be an absolute path: $PREFIX" ;;
  esac
  command -v systemctl >/dev/null || die "systemd is missing"
  command -v systemd-tmpfiles >/dev/null || die "systemd-tmpfiles is missing"
  getent group wheel >/dev/null \
    || die "The wheel group is missing (adapt the unit/Polkit rules for distros using sudo)"
  [ -x "$SRC_HELPER" ] \
    || die "Helper executable not found: $SRC_HELPER (run cmake --build build first)"
  for unit in xraya-captured.socket xraya-captured.service; do
    [ -f "$SRC_PKG/$unit" ] || die "Packaging file missing: $SRC_PKG/$unit"
  done
  for f in org.xraya.capture.policy 49-xraya-capture.rules xraya-capture.conf; do
    [ -f "$SRC_PKG/$f" ] || die "Packaging file missing: $SRC_PKG/$f"
  done
  if ! command -v nft >/dev/null && ! command -v iptables >/dev/null; then
    log "Warning: neither nft nor iptables is installed; TPROXY/REDIRECT will be unavailable (TUN still works)."
  fi
}

install_all() {
  install_atomic 0755 "$SRC_HELPER" "$HELPER"
  install_atomic 0644 "$SRC_PKG/xraya-captured.socket"  "$UNIT_SOCKET"
  local service_tmp
  service_tmp="$(mktemp "${UNIT_SERVICE}.new.XXXXXX")" \
    || die "Cannot create temporary service file"
  if ! render_service "$SRC_PKG/xraya-captured.service" "$HELPER" > "$service_tmp"; then
    rm -f -- "$service_tmp"
    die "Failed to render service file"
  fi
  install_atomic 0644 "$service_tmp" "$UNIT_SERVICE"
  rm -f -- "$service_tmp"
  install_atomic 0644 "$SRC_PKG/org.xraya.capture.policy" "$POLICY_FILE"
  install_atomic 0644 "$SRC_PKG/49-xraya-capture.rules"  "$RULES_FILE"
  install_atomic 0644 "$SRC_PKG/xraya-capture.conf"      "$TMPFILES_FILE"

  # /run/xraya must be 0750 root:wheel; tmpfiles is the only mechanism that can set the group.
  systemd-tmpfiles --create "$TMPFILES_FILE"

  systemctl daemon-reload
  systemctl enable --now xraya-captured.socket
  systemctl is-active --quiet xraya-captured.socket || die "socket failed to start"
  [ -S /run/xraya/capture.sock ] || die "socket node did not appear: /run/xraya/capture.sock"

  # Read-only self-test: only verifies prerequisites and changes no rules.
  "$HELPER" --self-test

  log "Installed: $("$HELPER" --version)"
  log "Add your user to the wheel group and log in again to use TUN / TPROXY / REDIRECT."
  log "      sudo usermod -aG wheel \$USER"
}

uninstall_all() {
  # Clean residual rules before deleting the binary; otherwise nobody can clean them.
  if [ -x "$HELPER" ]; then
    "$HELPER" --cleanup-only 2>/dev/null || true
  fi
  systemctl disable --now xraya-captured.socket 2>/dev/null || true
  systemctl stop xraya-captured.service 2>/dev/null || true
  # Stopping the service triggers helper exit rollback; clean again before
  # deleting the binary so no rules can remain.
  if [ -x "$HELPER" ]; then
    "$HELPER" --cleanup-only 2>/dev/null || true
  fi

  for path in "$HELPER" "$UNIT_SOCKET" "$UNIT_SERVICE" "$POLICY_FILE" "$RULES_FILE" \
              "$TMPFILES_FILE"; do
    case "$path" in
      "$LIBEXEC"/*|"$UNIT_DIR"/*|"$POLICY_DIR"/*|"$RULES_DIR"/*|"$TMPFILES_DIR"/*)
        rm -f -- "$path"
        ;;
      *)
        die "Refusing to delete a non-whitelisted path: $path"
        ;;
    esac
  done
  rm -rf -- /run/xraya
  systemctl daemon-reload
  log "Uninstalled (if an nft residue remains: nft destroy table inet xray_capture)"
}

status_all() {
  systemctl status --no-pager xraya-captured.socket || true
  systemctl status --no-pager xraya-captured.service || true
  if [ -S /run/xraya/capture.sock ]; then
    ls -l /run/xraya/capture.sock
  else
    log "No socket"
  fi
  nft list table inet xray_capture 2>/dev/null || log "No nft residue"
  ip rule show 2>/dev/null | grep -E 'fwmark 0x1f3[ab]' || log "No policy-routing residue"
  ip -6 rule show 2>/dev/null | grep -E 'fwmark 0x1f3[ab]' || log "No IPv6 policy-routing residue"
}

case "${1:---install}" in
  --install|"") require_root; preflight; install_all ;;
  --uninstall)  require_root; uninstall_all ;;
  --status)     status_all ;;
  *)
    printf 'Usage: %s [--install|--uninstall|--status]\n' "$0" >&2
    exit 2
    ;;
esac
