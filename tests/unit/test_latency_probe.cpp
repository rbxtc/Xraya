
#include "LatencyProbe.h"

#include "test_registry.h"

#include <QAbstractSocket>
#include <QHostAddress>
#include <QSignalSpy>
#include <QtTest>

class LatencyProbeTest : public QObject
{
    Q_OBJECT

private slots:
    void preferIpv6PutsAllV6BeforeV4();
    void preferIpv6KeepsV4OnlyListIntact();
    void preferIpv6NeverDropsAddresses();
    void preferIpv6HandlesEmptyList();

    void invalidArgumentsFailImmediatelyWithoutFinished();
    void portZeroIsRejected();
    void portOutOfRangeIsRejected();

    void refusalOnDualStackMentionsBothFamilies();
    void refusalNeverEmitsFinished();

    void unresolvableHostReportsResolutionFailure();

    void unroutableAddressConvergesWithinBudget();

    void cancelReturnsToIdle();
    void probeIsIdempotentWhileBusy();
};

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

    QCOMPARE(out.at(0), QHostAddress(QStringLiteral("::1")));
    QCOMPARE(out.at(1), QHostAddress(QStringLiteral("2001:db8::1")));
    QCOMPARE(out.at(2), QHostAddress(QStringLiteral("127.0.0.1")));
    QCOMPARE(out.at(3), QHostAddress(QStringLiteral("192.0.2.1")));
}

void LatencyProbeTest::preferIpv6KeepsV4OnlyListIntact()
{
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

void LatencyProbeTest::invalidArgumentsFailImmediatelyWithoutFinished()
{
    LatencyProbe probe;
    QSignalSpy finishedSpy(&probe, &LatencyProbe::finished);
    QSignalSpy failedSpy(&probe, &LatencyProbe::failed);

    probe.probe(QStringLiteral("   "), 443);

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
    LatencyProbe probe;
    QSignalSpy finishedSpy(&probe, &LatencyProbe::finished);
    QSignalSpy failedSpy(&probe, &LatencyProbe::failed);

    probe.probe(QStringLiteral("localhost"), 1);
    QVERIFY(failedSpy.wait(8000));

    QCOMPARE(finishedSpy.count(), 0);
    QVERIFY2(!probe.isBusy(), "失败后必须回到空闲，否则下一次 probe() 会被当成并发");
}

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

void LatencyProbeTest::cancelReturnsToIdle()
{
    LatencyProbe probe;
    probe.probe(QStringLiteral("192.0.2.1"), 443);
    QVERIFY2(probe.isBusy(), "发起后应处于进行中");

    probe.cancel();
    QVERIFY2(!probe.isBusy(), "cancel() 之后必须立刻回到空闲");

    QSignalSpy finishedSpy(&probe, &LatencyProbe::finished);
    QSignalSpy failedSpy(&probe, &LatencyProbe::failed);
    QTest::qWait(500);
    QCOMPARE(finishedSpy.count(), 0);
    QCOMPARE(failedSpy.count(), 0);
}

void LatencyProbeTest::probeIsIdempotentWhileBusy()
{
    LatencyProbe probe;
    QSignalSpy finishedSpy(&probe, &LatencyProbe::finished);
    QSignalSpy failedSpy(&probe, &LatencyProbe::failed);

    probe.probe(QStringLiteral("192.0.2.1"), 443);
    probe.probe(QStringLiteral("192.0.2.1"), 443);

    QTRY_COMPARE_WITH_TIMEOUT(failedSpy.count(), 1,
                              LatencyProbe::kTotalBudgetMs + 4000);
    QTest::qWait(300);

    QCOMPARE(finishedSpy.count(), 0);
    QCOMPARE(failedSpy.count(), 1);
}

XRAYA_REGISTER_TEST(LatencyProbeTest)

#include "test_latency_probe.moc"
