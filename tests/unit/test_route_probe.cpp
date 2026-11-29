//
// test_route_probe.cpp —— RouteProbe（线路跳点探测）的解析契约测试
//
// 为什么这些用例全部只测静态解析函数：
//   探测本身会真的跑 traceroute / tracepath 并依赖网络与权限，放进单测里
//   必然出现"本机环境不同就红"的脆弱用例（本工程已经被这类问题返工过）。
//   进程管理只做很薄的一层（拼参数、读输出、超时 kill），真正容易写错的
//   是格式解析：IPv6、`* * *`、小数 RTT、tracepath 的 `?:` 本地占位行、
//   表头/warning 噪声。这些都能用固定字符串逐条钉住。
//
// 覆盖的不变式：
//   ① IPv4 典型输出，TTL 来自输出、RTT 取第一个；
//   ② `* * *` → hasReply=false / address 空 / rtt -1；
//   ③ IPv6 地址原样保留；
//   ④ 表头、warning、带括号的主机名行都按规则处理；
//   ⑤ tracepath 输出（含重复 TTL 与 no reply）；
//   ⑥ 空输出返回空列表（不补造）；
//   ⑦ 缺失 TTL 不补造；
//   ⑧ 缺工具时查询 helper 返回空；
//   ⑨ 参数非法时 failed 且不发 finished（不依赖网络）。
//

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

// ===========================================================================
// ① 典型 Linux traceroute 输出
// ===========================================================================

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

// ===========================================================================
// 一行多个 RTT：取第一个（与 -q 1 的口径一致）
// ===========================================================================

void RouteProbeTest::parseTracerouteTakesFirstRttWhenMultiple()
{
    const QString out = QStringLiteral(
        " 1  192.0.2.1  10.100 ms  20.200 ms  30.300 ms\n");

    const QVector<RouteProbe::Hop> hops = RouteProbe::parseTraceroute(out);

    QCOMPARE(hops.size(), 1);
    QCOMPARE(hops.at(0).rttMs, 10);
}

// ===========================================================================
// ② `* * *` 无应答
// ===========================================================================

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

    // 无应答行不得影响前后真实跳点的顺序。
    QCOMPARE(hops.at(2).ttl, 3);
    QVERIFY(hops.at(2).hasReply);
}

// ===========================================================================
// ③ IPv6
// ===========================================================================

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

// ===========================================================================
// ④ 表头 / warning / 主机名（括号内为真实地址）
// ===========================================================================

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

// ===========================================================================
// ⑦ 输出里没有的 TTL 绝不补造
// ===========================================================================

void RouteProbeTest::parseTracerouteDoesNotFabricateMissingTtl()
{
    const QString out = QStringLiteral(
        " 1  192.168.1.1  1.000 ms\n"
        " 3  10.0.0.1  2.000 ms\n");

    const QVector<RouteProbe::Hop> hops = RouteProbe::parseTraceroute(out);

    QCOMPARE(hops.size(), 2);
    QCOMPARE(hops.at(0).ttl, 1);
    QCOMPARE(hops.at(1).ttl, 3);   // 不生成 ttl=2
}

// ===========================================================================
// ⑤ tracepath 输出
// ===========================================================================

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

    // 同一 TTL 的重复探测只保留一条；`1?:` 本地占位行不计入。
    QCOMPARE(hops.size(), 4);

    QCOMPARE(hops.at(0).ttl, 1);
    QCOMPARE(hops.at(0).address, QStringLiteral("192.168.1.1"));
    QCOMPARE(hops.at(0).rttMs, 1);           // 取第一行 1.234ms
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

// ===========================================================================
// ⑥ 空输出
// ===========================================================================

void RouteProbeTest::emptyOutputYieldsEmptyList()
{
    QVERIFY(RouteProbe::parseTraceroute(QString()).isEmpty());
    QVERIFY(RouteProbe::parseTracepath(QString()).isEmpty());
    QVERIFY(RouteProbe::parseTraceroute(QStringLiteral("\n\n")).isEmpty());
    QVERIFY(RouteProbe::parseTracepath(QStringLiteral("   \n\t\n")).isEmpty());
}

// ===========================================================================
// ⑧ 缺工具（只测 helper，不依赖环境真的没装 traceroute）
// ===========================================================================

void RouteProbeTest::missingToolHelperReturnsEmpty()
{
    QVERIFY(RouteProbe::findToolExecutable({ QStringLiteral("xraya-no-such-tool-xyz") })
                .isEmpty());
    QVERIFY(RouteProbe::findToolExecutable({}).isEmpty());
}

// ===========================================================================
// ⑨ 参数非法：failed 一次，不发 finished，不留 busy 状态
// ===========================================================================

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
