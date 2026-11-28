#!/bin/sh
# fake_core_die.sh —— 假内核：`-test` 通过，但真启动立刻退出 0。
#
# 用途：验证 Starting → Failed（exit 0 但进程自行结束同样不正常，见 §6.4）。
# 这正是 SPEC B6 里"/bin/true 当内核"那条验收的脚本化版本。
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
