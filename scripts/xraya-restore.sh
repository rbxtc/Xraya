#!/bin/bash
# ============================================================================
# 从自动快照恢复
#
# 用法：
#     ~/xraya-restore.sh              # 列出所有快照
#     ~/xraya-restore.sh <时间>       # 恢复到该时间点的快照
#
# 例：
#     ~/xraya-restore.sh "2026-11-28 10:30"
# ============================================================================

set -u
SAVE_DIR="$HOME/.xraya-autosave"
# 项目根：默认取**脚本所在的仓库根**（理由同 xraya-guard.sh），可用第 2 个参数覆盖。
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
echo "  cd $PROJECT && cmake --build build-lead"
