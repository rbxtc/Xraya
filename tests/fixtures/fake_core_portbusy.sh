#!/bin/sh
# fake_core_portbusy.sh —— 假内核：`-test` 通过（端口冲突 -test 查不出来），
# 真启动时退出 255（端口被非 xray 进程占用）。
#
# 【实测】这是"23 与 255 必须分开"的证据来源：
#   · -test 阶段端口冲突**查不出来**（-test 不绑端口），所以 exit 0；
#   · 真启动才报 `bind: address already in use`，退出码 **255**（不是 23）。
# 单测用它验证：255 走 XE-CORE-PORT-024 而不是 XE-CORE-START-023。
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
