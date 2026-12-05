#!/bin/bash
# ============================================================================
# Autosave helper: keeps work safe when the editing session terminates abruptly.
#
# Usage (run it in a normal terminal):
#     scripts/xraya-guard.sh &
#
# Behavior:
#   1. Commits a project snapshot every 30 seconds into a separate git
#      repository under ~/.xraya-autosave without touching the working tree.
#   2. Keeps the most recent 200 snapshots and prunes older ones.
#
# Restore:
#     scripts/xraya-restore.sh                 # list snapshots
#     scripts/xraya-restore.sh <timestamp>     # restore one snapshot
# ============================================================================

set -u

# Project root defaults to the repository containing this script. An explicit
# first argument overrides it.
SCRIPT_DIR="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"
DEFAULT_PROJECT="$(cd -- "$SCRIPT_DIR/.." && pwd)"
PROJECT="${1:-$DEFAULT_PROJECT}"
SAVE_DIR="$HOME/.xraya-autosave"
INTERVAL=30          # seconds between snapshots
KEEP=200             # number of snapshots to keep

mkdir -p "$SAVE_DIR"
cd "$SAVE_DIR" || exit 1

# First-run initialization.
if [ ! -d .git ]; then
    git init -q
    git config user.email "autosave@xraya.local"
    git config user.name "xraya-autosave"
    echo "[guard] 初始化快照仓库于 $SAVE_DIR"
fi

echo "[guard] 开始监视 $PROJECT，每 ${INTERVAL}s 快照一次（Ctrl-C 停止）"

while true; do
    # Mirror the tree, excluding build output and caches.
    rsync -a --delete \
        --exclude='build*' \
        --exclude='.git' \
        --exclude='.cache' \
        --exclude='temp' \
        "$PROJECT/" "$SAVE_DIR/tree/" 2>/dev/null

    cd "$SAVE_DIR" || exit 1
    if [ -n "$(git status --porcelain 2>/dev/null)" ]; then
        git add -A >/dev/null 2>&1
        git commit -q -m "autosave $(date '+%Y-%m-%d %H:%M:%S')" 2>/dev/null
        # Prune snapshots beyond KEEP.
        COUNT=$(git rev-list --count HEAD 2>/dev/null || echo 0)
        if [ "$COUNT" -gt "$KEEP" ]; then
            KEEP_HASH=$(git rev-list HEAD | tail -1)
            git checkout -q "$(git rev-list HEAD | sed -n "$((COUNT - KEEP + 1))p")" 2>/dev/null
            git checkout -q -B tmpclean 2>/dev/null
            git rebase -q --onto "$KEEP_HASH" 2>/dev/null || true
            git checkout -q master 2>/dev/null || git checkout -q main 2>/dev/null || true
        fi
        echo "[guard] $(date '+%H:%M:%S') 已快照（共 $(git rev-list --count HEAD) 个）"
    fi
    sleep "$INTERVAL"
done
