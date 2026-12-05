
#include "RouteProbe.h"

#include "test_registry.h"

#include <QSignalSpy>
#include <QtTest>

class RouteProbeTest : public QObject
{
    Q_OBJECT

private slots:
    void parseTracerouteIpv4();
    void parseTracerouteTakesFirstRttWhenMultiple();
    void parseTracerouteNoReply();
    void parseTracerouteIpv6();
    void parseTracerouteSkipsHeaderWarningAndUsesParenthesizedAddress();
    void parseTracerouteDoesNotFabricateMissingTtl();
    void parseTracepathOutput();
    void emptyOutputYieldsEmptyList();
    void missingToolHelperReturnsEmpty();
    void blankTargetFailsWithoutFinished();
};

void RouteProbeTest::parseTracerouteIpv4()
{
    const QString out = QStringLiteral(
        "traceroute to example.com (93.184.216.34), 30 hops max, 60 byte packets\n"
        " 1  192.168.1.1  1.234 ms  1.100 ms  1.050 ms\n"
        " 2  10.0.0.1  5.678 ms  5.600 ms  5.500 ms\n"
        " 3  203.0.113.9  20.400 ms  20.300 ms  20.200 ms\n");

    const QVector<RouteProbe::Hop> hops = RouteProbe::parseTraceroute(out);

    QCOMPARE(hops.size(), 3);
    QCOMPARE(hops.at(0).ttl, 1);
    QCOMPARE(hops.at(0).address, QStringLiteral("192.168.1.1"));
    QCOMPARE(hops.at(0).rttMs, 1);          // qRound(1.234)
    QVERIFY(hops.at(0).hasReply);

    QCOMPARE(hops.at(1).ttl, 2);
    QCOMPARE(hops.at(1).address, QStringLiteral("10.0.0.1"));
    QCOMPARE(hops.at(1).rttMs, 6);          // qRound(5.678)

    QCOMPARE(hops.at(2).ttl, 3);
    QCOMPARE(hops.at(2).address, QStringLiteral("203.0.113.9"));
    QCOMPARE(hops.at(2).rttMs, 20);
    QVERIFY(hops.at(2).hasReply);
}

void RouteProbeTest::parseTracerouteTakesFirstRttWhenMultiple()
{
    const QString out = QStringLiteral(
        " 1  192.0.2.1  10.100 ms  20.200 ms  30.300 ms\n");

    const QVector<RouteProbe::Hop> hops = RouteProbe::parseTraceroute(out);

    QCOMPARE(hops.size(), 1);
    QCOMPARE(hops.at(0).rttMs, 10);
}

void RouteProbeTest::parseTracerouteNoReply()
{
    const QString out = QStringLiteral(
        " 1  192.168.1.1  1.000 ms\n"
        " 2  * * *\n"
        " 3  10.0.0.1  2.000 ms\n");

    const QVector<RouteProbe::Hop> hops = RouteProbe::parseTraceroute(out);

    QCOMPARE(hops.size(), 3);

    QCOMPARE(hops.at(1).ttl, 2);
    QVERIFY(hops.at(1).address.isEmpty());
    QCOMPARE(hops.at(1).rttMs, -1);
    QVERIFY(!hops.at(1).hasReply);

    QCOMPARE(hops.at(2).ttl, 3);
    QVERIFY(hops.at(2).hasReply);
}

// ③ IPv6

void RouteProbeTest::parseTracerouteIpv6()
{
    const QString out = QStringLiteral(
        "traceroute to 2001:db8::1 (2001:db8::1), 30 hops max, 80 byte packets\n"
        " 1  2001:db8::1  3.456 ms  3.400 ms  3.300 ms\n"
        " 2  2001:db8::2  8.900 ms  8.800 ms  8.700 ms\n");

    const QVector<RouteProbe::Hop> hops = RouteProbe::parseTraceroute(out);

    QCOMPARE(hops.size(), 2);
    QCOMPARE(hops.at(0).address, QStringLiteral("2001:db8::1"));
    QCOMPARE(hops.at(1).address, QStringLiteral("2001:db8::2"));
    QCOMPARE(hops.at(1).rttMs, 9);
}

void RouteProbeTest::parseTracerouteSkipsHeaderWarningAndUsesParenthesizedAddress()
{
    const QString out = QStringLiteral(
        "traceroute: Warning: example.com has multiple addresses; using 93.184.216.34\n"
        "traceroute to example.com (93.184.216.34), 30 hops max, 60 byte packets\n"
        " 1  gateway (192.168.1.1)  0.512 ms  0.500 ms  0.490 ms\n"
        "\n"
        " 2  * * *\n");

    const QVector<RouteProbe::Hop> hops = RouteProbe::parseTraceroute(out);

    QCOMPARE(hops.size(), 2);
    QCOMPARE(hops.at(0).ttl, 1);
    QCOMPARE(hops.at(0).address, QStringLiteral("192.168.1.1"));
    QVERIFY(hops.at(0).hasReply);
    QVERIFY(!hops.at(1).hasReply);
}

void RouteProbeTest::parseTracerouteDoesNotFabricateMissingTtl()
{
    const QString out = QStringLiteral(
        " 1  192.168.1.1  1.000 ms\n"
        " 3  10.0.0.1  2.000 ms\n");

    const QVector<RouteProbe::Hop> hops = RouteProbe::parseTraceroute(out);

    QCOMPARE(hops.size(), 2);
    QCOMPARE(hops.at(0).ttl, 1);
    QCOMPARE(hops.at(1).ttl, 3);
}

void RouteProbeTest::parseTracepathOutput()
{
    const QString out = QStringLiteral(
        " 1?: [LOCALHOST]                      pmtu 1500\n"
        " 1:  192.168.1.1                      1.234ms \n"
        " 1:  192.168.1.1                      1.100ms \n"
        " 2:  10.0.0.1                         2.345ms \n"
        " 3:  203.0.113.9                      9.876ms reached\n"
        " 4:  no reply\n"
        "     Too many hops: pmtu 1500\n"
        "     Resume: pmtu 1500\n");

    const QVector<RouteProbe::Hop> hops = RouteProbe::parseTracepath(out);

    QCOMPARE(hops.size(), 4);

    QCOMPARE(hops.at(0).ttl, 1);
    QCOMPARE(hops.at(0).address, QStringLiteral("192.168.1.1"));
    QCOMPARE(hops.at(0).rttMs, 1);
    QVERIFY(hops.at(0).hasReply);

    QCOMPARE(hops.at(1).ttl, 2);
    QCOMPARE(hops.at(1).rttMs, 2);

    QCOMPARE(hops.at(2).ttl, 3);
    QCOMPARE(hops.at(2).address, QStringLiteral("203.0.113.9"));

    QCOMPARE(hops.at(3).ttl, 4);
    QVERIFY(!hops.at(3).hasReply);
    QVERIFY(hops.at(3).address.isEmpty());
    QCOMPARE(hops.at(3).rttMs, -1);
}

void RouteProbeTest::emptyOutputYieldsEmptyList()
{
    QVERIFY(RouteProbe::parseTraceroute(QString()).isEmpty());
    QVERIFY(RouteProbe::parseTracepath(QString()).isEmpty());
    QVERIFY(RouteProbe::parseTraceroute(QStringLiteral("\n\n")).isEmpty());
    QVERIFY(RouteProbe::parseTracepath(QStringLiteral("   \n\t\n")).isEmpty());
}

void RouteProbeTest::missingToolHelperReturnsEmpty()
{
    QVERIFY(RouteProbe::findToolExecutable({ QStringLiteral("xraya-no-such-tool-xyz") })
                .isEmpty());
    QVERIFY(RouteProbe::findToolExecutable({}).isEmpty());
}

void RouteProbeTest::blankTargetFailsWithoutFinished()
{
    RouteProbe probe;
    QSignalSpy failedSpy(&probe, &RouteProbe::failed);

    bool finishedSeen = false;
    QObject::connect(&probe, &RouteProbe::finished,
                     [&finishedSeen](const QVector<RouteProbe::Hop> &, bool) {
                         finishedSeen = true;
                     });

    QVERIFY2(probe.toolName().isEmpty(), "尚未开始探测时工具名应为空");

    probe.start(QStringLiteral("   "));

    QCOMPARE(failedSpy.count(), 1);
    QVERIFY2(!finishedSeen, "参数不合法时不能发 finished");
    QVERIFY2(!probe.isBusy(), "参数不合法时不该留下进行中的状态");
}

XRAYA_REGISTER_TEST(RouteProbeTest)

#include "test_route_probe.moc"
