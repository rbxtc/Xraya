//
// test_latency_probe.cpp —— LatencyProbe（一键测延迟）的契约测试
//
// 为什么这个文件存在（2026-11-28）：
//   这个功能上线时**一条自动化覆盖都没有**。QA 手工测出了两个真 bug
//   （8 个候选 × 3 秒 = 24 秒挂死；双栈域名白等 v6 满 3 秒），它们能活到
//   被手测发现，正是因为没有任何东西拦。仓库里其他模块不是这样：Clash/
//   sing-box 有 31 条单测，B10 有 GUI 回归，连速度格"不显示假 0"都有
//   正反两条断言。
//
// 本文件钉的五类不变式：
//   ① 「IPv6 优先」是 prefer 而非 only —— 绝不能丢弃 v4
//   ② 参数不合法 → 立即 failed，且**绝不 emit finished**
//   ③ 双栈全失败 → 报错带「已试遍」，且**不 emit finished**
//   ④ 无法解析 → 明确报解析失败，不冒充超时、不冒充成功
//   ⑤ 不可路由地址 → 会自己收敛（不挂死），耗时受预算约束
//
// ⚠️ 已知未覆盖（写在这里是因为"假装覆盖了"比"没覆盖"更危险）：
//    「全局预算定时器在 teardownSocket() 之后仍会触发」这条**没有**测到。
//    它需要**多个都会挂住的候选**才能复现（拒绝连接是毫秒级返回，根本
//    走不到预算路径），而候选来自真实 DNS，无法保证某个域名解析出 N 个
//    不可路由地址。192.0.2.1 只有单个候选，测的是 3 秒单次超时。
//    要真正钉住它，LatencyProbe 需要开一个测试缝（可注入候选 / 可替换
//    socket 工厂）。那是实现者的文件，测试作者不擅自改产品 API 去"方便
//    测试" —— 那会让测试和实现互相迁就。
//
// 全部用例**不依赖外部网络**：用的都是 localhost、RFC 5737 的 TEST-NET-1
// 和 .invalid 保留域名，在任何能启动 QCoreApplication 的环境里结果一致。
//

#include "LatencyProbe.h"

#include "test_registry.h"

#include <QAbstractSocket>
#include <QHostAddress>
#include <QSignalSpy>
#include <QtTest>

// 注意：**不能**把带 Q_OBJECT 的测试类放进匿名命名空间。
// 实测 moc 生成的代码会写成 `(anonymous namespace)::LatencyProbeTest`，
// 而类的成员在命名空间外定义，于是链接期报 "no member named ... in
// (anonymous namespace)::LatencyProbeTest"。仓库里其它单测也都是不包裹的。
class LatencyProbeTest : public QObject
{
    Q_OBJECT

private slots:
    // ---- ① IPv6 优先的纯函数语义 ----
    void preferIpv6PutsAllV6BeforeV4();
    void preferIpv6KeepsV4OnlyListIntact();
    void preferIpv6NeverDropsAddresses();
    void preferIpv6HandlesEmptyList();

    // ---- ② 参数校验：失败不发 finished ----
    void invalidArgumentsFailImmediatelyWithoutFinished();
    void portZeroIsRejected();
    void portOutOfRangeIsRejected();

    // ---- ③ 双栈全失败：分类 + 「已试遍」 + 不发 finished ----
    void refusalOnDualStackMentionsBothFamilies();
    void refusalNeverEmitsFinished();

    // ---- ④ 解析失败 ----
    void unresolvableHostReportsResolutionFailure();

    // ---- ⑤ 不可路由地址会收敛 ----
    void unroutableAddressConvergesWithinBudget();

    // ---- 生命周期 ----
    void cancelReturnsToIdle();
    void probeIsIdempotentWhileBusy();
};

// ===========================================================================
// ① preferIpv6：这是用户那句「有 ipv6 就用 ipv6」的唯一纯函数形态。
//    语义是 **prefer 而非 only** —— 大量机场节点域名只有 A 记录，
//    丢弃 v4 等于让它们永远测不出结果。
// ===========================================================================

void LatencyProbeTest::preferIpv6PutsAllV6BeforeV4()
{
    const QList<QHostAddress> in = {
        QHostAddress(QStringLiteral("127.0.0.1")),
        QHostAddress(QStringLiteral("::1")),
        QHostAddress(QStringLiteral("192.0.2.1")),
        QHostAddress(QStringLiteral("2001:db8::1")),
    };

    const QList<QHostAddress> out = LatencyProbe::preferIpv6(in);

    QCOMPARE(out.size(), in.size());
    QCOMPARE(out.at(0).protocol(), QAbstractSocket::IPv6Protocol);
    QCOMPARE(out.at(1).protocol(), QAbstractSocket::IPv6Protocol);
    QCOMPARE(out.at(2).protocol(), QAbstractSocket::IPv4Protocol);
    QCOMPARE(out.at(3).protocol(), QAbstractSocket::IPv4Protocol);

    // 同族内部**保持原有顺序**：DNS 返回顺序是权威的优先级信息，
    // 重排同族内部会让"第一个候选"变成随机的。
    QCOMPARE(out.at(0), QHostAddress(QStringLiteral("::1")));
    QCOMPARE(out.at(1), QHostAddress(QStringLiteral("2001:db8::1")));
    QCOMPARE(out.at(2), QHostAddress(QStringLiteral("127.0.0.1")));
    QCOMPARE(out.at(3), QHostAddress(QStringLiteral("192.0.2.1")));
}

void LatencyProbeTest::preferIpv6KeepsV4OnlyListIntact()
{
    // 这条钉的是"绝不丢弃 v4"：只有 A 记录时，顺序必须原样返回。
    // 如果实现写成"只留 v6"，这里会变成空列表 —— 那正是"机场节点全测不出"
    // 的成因。
    const QList<QHostAddress> in = {
        QHostAddress(QStringLiteral("192.0.2.1")),
        QHostAddress(QStringLiteral("192.0.2.2")),
        QHostAddress(QStringLiteral("192.0.2.3")),
    };

    const QList<QHostAddress> out = LatencyProbe::preferIpv6(in);

    QCOMPARE(out, in);
}

void LatencyProbeTest::preferIpv6NeverDropsAddresses()
{
    // 反向断言：不管输入长什么样，输出数量必须等于输入数量。
    // 少了任何一个都可能让一个本来能连上的候选永远不被尝试。
    QList<QHostAddress> in;
    for (int i = 0; i < 5; ++i)
        in.append(QHostAddress(QStringLiteral("2001:db8::%1").arg(i)));
    for (int i = 0; i < 7; ++i)
        in.append(QHostAddress(QStringLiteral("192.0.2.%1").arg(i + 1)));

    QCOMPARE(LatencyProbe::preferIpv6(in).size(), in.size());
}

void LatencyProbeTest::preferIpv6HandlesEmptyList()
{
    QVERIFY(LatencyProbe::preferIpv6({}).isEmpty());
}

// ===========================================================================
// ② 参数校验
//
// 关键不在"报了错"，而在**没有 emit finished** —— finished 的第一个参数
// 是 rttMs，发 finished(0) 会被界面读成"零延迟"。本项目在速度格上已经
// 因为"把测不到显示成 0"栽过一次，这里不重犯。
// ===========================================================================

void LatencyProbeTest::invalidArgumentsFailImmediatelyWithoutFinished()
{
    LatencyProbe probe;
    QSignalSpy finishedSpy(&probe, &LatencyProbe::finished);
    QSignalSpy failedSpy(&probe, &LatencyProbe::failed);

    probe.probe(QStringLiteral("   "), 443);   // 空白 host

    QCOMPARE(failedSpy.count(), 1);
    QCOMPARE(finishedSpy.count(), 0);
    QVERIFY2(!probe.isBusy(), "参数不合法时不该留下进行中的状态");
}

void LatencyProbeTest::portZeroIsRejected()
{
    LatencyProbe probe;
    QSignalSpy finishedSpy(&probe, &LatencyProbe::finished);
    QSignalSpy failedSpy(&probe, &LatencyProbe::failed);

    probe.probe(QStringLiteral("example.com"), 0);

    QCOMPARE(failedSpy.count(), 1);
    QCOMPARE(finishedSpy.count(), 0);
}

void LatencyProbeTest::portOutOfRangeIsRejected()
{
    LatencyProbe probe;
    QSignalSpy finishedSpy(&probe, &LatencyProbe::finished);
    QSignalSpy failedSpy(&probe, &LatencyProbe::failed);

    probe.probe(QStringLiteral("example.com"), 65536);

    QCOMPARE(failedSpy.count(), 1);
    QCOMPARE(finishedSpy.count(), 0);
}

// ===========================================================================
// ③ 双栈全失败
//
// localhost 稳定解析出 ::1 与 127.0.0.1 两条（已验证），端口 1 上没有
// 服务在听 → 两条候选都秒拒。这顺带覆盖了「v6 失败后仍会试 v4」：
// 若实现在第一个候选失败时就放弃，最终的失败文案不会带「已试遍」。
// ===========================================================================

void LatencyProbeTest::refusalOnDualStackMentionsBothFamilies()
{
    LatencyProbe probe;
    QSignalSpy finishedSpy(&probe, &LatencyProbe::finished);
    QSignalSpy failedSpy(&probe, &LatencyProbe::failed);

    probe.probe(QStringLiteral("localhost"), 1);

    QVERIFY2(failedSpy.wait(8000), "双栈全拒时必须在预算内给出失败，而不是一直挂着");
    QCOMPARE(finishedSpy.count(), 0);

    const QString reason = failedSpy.at(0).at(0).toString();
    QVERIFY2(reason.contains(QStringLiteral("已试遍")),
             qPrintable(QStringLiteral("双栈全部失败时文案应含「已试遍」，实际是：%1")
                            .arg(reason)));
}

void LatencyProbeTest::refusalNeverEmitsFinished()
{
    // 失败路径**永远**不能发 finished —— 这是"查不到 ≠ 0"的代码化。
    LatencyProbe probe;
    QSignalSpy finishedSpy(&probe, &LatencyProbe::finished);
    QSignalSpy failedSpy(&probe, &LatencyProbe::failed);

    probe.probe(QStringLiteral("localhost"), 1);
    QVERIFY(failedSpy.wait(8000));

    QCOMPARE(finishedSpy.count(), 0);
    QVERIFY2(!probe.isBusy(), "失败后必须回到空闲，否则下一次 probe() 会被当成并发");
}

// ===========================================================================
// ④ 解析失败
//    .invalid 是 RFC 2606 保留的顶级域，保证解析不出来。
// ===========================================================================

void LatencyProbeTest::unresolvableHostReportsResolutionFailure()
{
    LatencyProbe probe;
    QSignalSpy finishedSpy(&probe, &LatencyProbe::finished);
    QSignalSpy failedSpy(&probe, &LatencyProbe::failed);

    probe.probe(QStringLiteral("no-such-host-xraya-test.invalid"), 443);

    QVERIFY2(failedSpy.wait(15000), "解析失败必须在预算内报出来");
    QCOMPARE(finishedSpy.count(), 0);

    const QString reason = failedSpy.at(0).at(0).toString();
    QVERIFY2(reason.contains(QStringLiteral("解析")),
             qPrintable(QStringLiteral("解析不出来时应明说，而不是报成超时或连接失败：%1")
                            .arg(reason)));
}

// ===========================================================================
// ⑤ 不可路由地址必须自己收敛
//
// 192.0.2.1 是 RFC 5737 的 TEST-NET-1，保证不可路由 —— 它既不会"连接被拒"
// （那需要目标主机回 RST），也不会成功，只会一路沉默到超时。这正是
// QA 报的"8 个候选 × 3 秒 = 24 秒"里单个候选的那 3 秒。
//
// 断言的是"有上界"而不是"精确几秒"：本机防火墙可能回 ICMP 导致提前
// 失败，那同样是合法的收敛。**判据是"不会挂死"，不是"必须等满"。**
// ===========================================================================

void LatencyProbeTest::unroutableAddressConvergesWithinBudget()
{
    LatencyProbe probe;
    QSignalSpy finishedSpy(&probe, &LatencyProbe::finished);
    QSignalSpy failedSpy(&probe, &LatencyProbe::failed);

    QElapsedTimer clock;
    clock.start();
    probe.probe(QStringLiteral("192.0.2.1"), 443);

    const bool settled = failedSpy.wait(LatencyProbe::kTotalBudgetMs + 4000);
    const qint64 elapsed = clock.elapsed();

    QVERIFY2(settled,
             qPrintable(QStringLiteral("不可路由地址必须在预算内收敛，实际等了 %1 ms 仍无结果")
                            .arg(elapsed)));
    QCOMPARE(finishedSpy.count(), 0);
    QVERIFY2(elapsed <= LatencyProbe::kTotalBudgetMs + 3000,
             qPrintable(QStringLiteral("收敛耗时 %1 ms 超出预算 %2 ms + 余量")
                            .arg(elapsed)
                            .arg(LatencyProbe::kTotalBudgetMs)));
    QVERIFY(!probe.isBusy());
}

// ===========================================================================
// 生命周期
// ===========================================================================

void LatencyProbeTest::cancelReturnsToIdle()
{
    LatencyProbe probe;
    probe.probe(QStringLiteral("192.0.2.1"), 443);   // 会挂着的那条
    QVERIFY2(probe.isBusy(), "发起后应处于进行中");

    probe.cancel();
    QVERIFY2(!probe.isBusy(), "cancel() 之后必须立刻回到空闲");

    // cancel 之后不能再冒出上一次的结果 —— 否则界面会显示一个
    // 用户已经放弃的测量的延迟。
    QSignalSpy finishedSpy(&probe, &LatencyProbe::finished);
    QSignalSpy failedSpy(&probe, &LatencyProbe::failed);
    QTest::qWait(500);
    QCOMPARE(finishedSpy.count(), 0);
    QCOMPARE(failedSpy.count(), 0);
}

void LatencyProbeTest::probeIsIdempotentWhileBusy()
{
    // 用户连点两下不该产生两个并发测量：结果是哪一个取决于竞速，不可复现。
    LatencyProbe probe;
    QSignalSpy finishedSpy(&probe, &LatencyProbe::finished);
    QSignalSpy failedSpy(&probe, &LatencyProbe::failed);

    probe.probe(QStringLiteral("192.0.2.1"), 443);
    probe.probe(QStringLiteral("192.0.2.1"), 443);

    // ⚠️ 不能直接 failedSpy.wait(...)：QSignalSpy::wait() 只在**等待期间**
    //    收到信号时返回 true，而这条用例的收敛可能发生在 wait() 之前
    //    （第二次 probe 取消了第一次，但"取消"本身不发信号；最终仍要等
    //     一次真实超时）。实测就是这个原因让它在 14 秒后返回 false ——
    //    产品行为是对的（失败一次、成功零次），是断言的写法太脆。
    //
    //    改成轮询式等待：先查已有计数，再等事件循环推进。
    QTRY_COMPARE_WITH_TIMEOUT(failedSpy.count(), 1,
                              LatencyProbe::kTotalBudgetMs + 4000);
    QTest::qWait(300);   // 给"被取消的那次"一点时间冒头（它不该冒）

    QCOMPARE(finishedSpy.count(), 0);
    QCOMPARE(failedSpy.count(), 1);
}


XRAYA_REGISTER_TEST(LatencyProbeTest)

#include "test_latency_probe.moc"
