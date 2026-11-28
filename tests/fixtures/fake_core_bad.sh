#!/bin/sh
# fake_core_bad.sh —— 假内核：`-test` 返回 23（配置错误），复刻真内核的坏配置行为。
#
# 【实测】真内核坏配置 = exit 23，输出首行形如
#   "Failed to start: main: failed to load config files: [...] > infra/conf: ..."
# 这里刻意复刻这个句式，这样 §6.3.1 的映射表（unknown config id / reality 等）
# 才有可匹配的输入。
case "$*" in
  *-test*)
    echo "Xray 99.0.0-fake (fake core for tests)"
    echo "Failed to start: main: failed to load config files: [config.json] > infra/conf: unknown config id: tuic"
    exit 23
    ;;
  *)
    echo "Xray 99.0.0-fake (fake core for tests)"
    exit 23
    ;;
esac
