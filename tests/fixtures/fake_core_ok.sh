#!/bin/sh
# fake_core_ok.sh —— 假内核：`-test` 返回 0，真启动后打 started 并常驻
#
# 用途（T09 单测）：验证 XrayProcess 的启动流程与"日志走 stdout"这条实测结论。
# 为什么需要假内核：真内核需要合法配置与真实端口，单测里既要快又要可控；
# 而本类要验的恰恰是"退出码怎么判""stdout 怎么切行"，用假内核更精准。
#
# 行为：
#   · 带 -test 参数      → stdout 打一行 Configuration OK.，exit 0
#   · 不带 -test（真启动）→ stdout 打 started 行，然后 sleep 到被 SIGTERM
#
# 注意：**必须**把日志打到 stdout，stderr 保持为空 —— 复刻真内核的行为。
#       若这里误打到 stderr，就能立刻暴露"只连 stderr 收不到日志"的实现 bug。
case "$*" in
  *-test*)
    echo "Xray 99.0.0-fake (fake core for tests)"
    echo "Configuration OK."
    exit 0
    ;;
  *)
    # 真启动：只往 stdout 写。分两行输出，顺便验证 m_partial 的行缓冲没丢行。
    echo "Xray 99.0.0-fake (fake core for tests)"
    echo "2026-01-01 00:00:00.000000 [Warning] core: Xray 99.0.0-fake started"
    # 常驻，等 SIGTERM。真内核 SIGTERM 退出码为 0（【实测】），这里复刻。
    trap 'exit 0' TERM INT
    while true; do sleep 0.05; done
    ;;
esac
