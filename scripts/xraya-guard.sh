#!/bin/bash
# ============================================================================
# 防丢脚本 —— 让 DSH 意外关闭时工作不丢
#
# 用法：在你开的终端里跑一次（而不是在 DSH 里跑）：
#     ~/xraya-guard.sh &
#
# 它会做什么：
#   1. 每 30 秒把项目快照提交到一个**独立的 git 仓库**（.autosave/），
#      完全不碰你现在的主仓库，不会干扰任何 git 操作
#   2. 记录最近 200 个快照，超过自动清理最老的
#
# 怎么恢复：
#     ls ~/.xraya-autosave/            # 看历史快照
#     ~/xraya-restore.sh <时间戳>      # 恢复到某个快照
# ============================================================================

set -u

# 项目根：默认取**脚本所在的仓库根**，而不是某台机器的绝对路径。
# 公开仓库里写死 /mnt/data/Xraya 对任何 clone 下来的人都是无效默认值
# （脚本会指向不存在的目录），所以这里用脚本自身位置反推。
# 仍可用第一个参数覆盖。
SCRIPT_DIR="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"
DEFAULT_PROJECT="$(cd -- "$SCRIPT_DIR/.." && pwd)"
PROJECT="${1:-$DEFAULT_PROJECT}"
SAVE_DIR="$HOME/.xraya-autosave"
INTERVAL=30          # 秒
KEEP=200             # 保留多少个快照

mkdir -p "$SAVE_DIR"
cd "$SAVE_DIR" || exit 1

# 首次初始化
if [ ! -d .git ]; then
    git init -q
    git config user.email "autosave@xraya.local"
    git config user.name "xraya-autosave"
    echo "[guard] 初始化快照仓库于 $SAVE_DIR"
fi

echo "[guard] 开始监视 $PROJECT，每 ${INTERVAL}s 快照一次（Ctrl-C 停止）"

while true; do
    # 用 rsync 同步（排除 build 目录，太占空间）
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
        # 清理旧快照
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
