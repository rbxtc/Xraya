#!/bin/bash
# ============================================================================
# Restore a project snapshot created by xraya-guard.sh.
#
# Usage:
#     scripts/xraya-restore.sh                 # list snapshots
#     scripts/xraya-restore.sh <timestamp>     # restore the matching snapshot
# ============================================================================

set -u
SAVE_DIR="$HOME/.xraya-autosave"
# Project root defaults to the repository containing this script; the second
# argument overrides it.
SCRIPT_DIR="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"
DEFAULT_PROJECT="$(cd -- "$SCRIPT_DIR/.." && pwd)"
PROJECT="${2:-$DEFAULT_PROJECT}"

if [ ! -d "$SAVE_DIR/.git" ]; then
    echo "没有找到快照仓库 $SAVE_DIR"
    echo "请先运行：$HOME/xraya-guard.sh &"
    exit 1
fi

cd "$SAVE_DIR" || exit 1

if [ $# -eq 0 ]; then
    echo "可用快照（最新在上）："
    echo "-----------------------------------------------------"
    git log --pretty=format:'  %h  %s' | head -40
    echo
    echo "-----------------------------------------------------"
    echo "恢复命令：$0 \"<上面某个时间>\""
    exit 0
fi

TARGET="$1"
COMMIT=$(git log --pretty=format:'%h|%s' | grep -F "$TARGET" | head -1 | cut -d'|' -f1)

if [ -z "$COMMIT" ]; then
    echo "找不到匹配 '$TARGET' 的快照"
    exit 1
fi

echo "即将把 $(git log -1 --format='%s' "$COMMIT") 的内容恢复到 $PROJECT"
echo "当前 $PROJECT 的内容会被覆盖（build 目录不受影响）"
read -r -p "确认？(yes/no) " ANSWER
if [ "$ANSWER" != "yes" ]; then
    echo "已取消"
    exit 0
fi

git archive "$COMMIT" | tar -x -C "$PROJECT"
echo "恢复完成。请重新构建："
echo "  cd $PROJECT && cmake -S . -B build && cmake --build build"
