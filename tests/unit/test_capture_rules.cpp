
#include "CaptureMode.h"
#include "CaptureRules.h"

#include "test_registry.h"

#include <QtTest>

#include <QList>
#include <QString>
#include <QStringList>

#include <algorithm>
#include <functional>

namespace {

using Backend = CaptureMode::Backend;
using Command = CaptureMode::Command;
using Mode = CaptureMode::Mode;

CaptureMode::Options makeOptions()
{
    CaptureMode::Options options;
    options.capturePort = 0;
    options.socksPort = 10808;
    options.httpPort = 12000;
    options.apiPort = 10085;
    options.xrayPath = QStringLiteral("/usr/bin/xray");
    return options;
}

QString commandText(const QList<Command> &commands)
{
    QStringList lines;
    for (const Command &command : commands) {
        lines << command.argv.join(QLatin1Char(' '))
                     + (command.ignoreFailure ? QStringLiteral("   [ignoreFailure]")
                                              : QString());
    }
    return lines.join(QLatin1Char('\n'));
}

bool hasCommand(const QList<Command> &commands, const QStringList &argv, bool ignoreFailure)
{
    for (const Command &command : commands) {
        if (command.argv == argv && command.ignoreFailure == ignoreFailure)
            return true;
    }
    return false;
}

bool hasArgvContaining(const QList<Command> &commands,
                       const std::function<bool(const QStringList &)> &predicate)
{
    for (const Command &command : commands) {
        if (predicate(command.argv))
            return true;
    }
    return false;
}

bool argvContainsPair(const QStringList &argv, const QString &first, const QString &second)
{
    for (int i = 0; i + 1 < argv.size(); ++i) {
        if (argv.at(i) == first && argv.at(i + 1) == second)
            return true;
    }
    return false;
}

QStringList iptPrefix(const QString &table)
{
    return { QStringLiteral("iptables"), QStringLiteral("-w"), QStringLiteral("5"),
             QStringLiteral("-t"), table };
}

QStringList ip6tPrefix(const QString &table)
{
    return { QStringLiteral("ip6tables"), QStringLiteral("-w"), QStringLiteral("5"),
             QStringLiteral("-t"), table };
}

QStringList withPrefix(const QStringList &prefix, const QStringList &rest)
{
    QStringList out = prefix;
    out << rest;
    return out;
}

CaptureMode::Options validOptions()
{
    CaptureMode::Options options;
    options.capturePort = 0;
    options.socksPort = 10808;
    options.httpPort = 10809;
    options.apiPort = 10085;
    options.xrayPath = QStringLiteral("/usr/bin/xray");
    return options;
}

} // namespace

class CaptureRulesTest : public QObject
{
    Q_OBJECT

private slots:
    void nftTproxyStructure()
    {
        const CaptureMode::Options options = makeOptions();
        const QString expectedPort = QString::number(CaptureMode::effectiveCapturePort(options));
        QCOMPARE(expectedPort, QStringLiteral("12001"));

        const QString text = CaptureRules::nftRuleset(Mode::Tproxy, options);
        QVERIFY(!text.isEmpty());
        QVERIFY2(text.startsWith(QStringLiteral("destroy table inet xray_capture\n")),
                 "nft 文本必须以 destroy table inet xray_capture 开头（原子替换）");
        QVERIFY(text.contains(QStringLiteral("table inet xray_capture {")));

        QVERIFY(text.contains(QStringLiteral("set reserved4 {")));
        QVERIFY(text.contains(QStringLiteral("set reserved6 {")));
        QVERIFY(text.contains(QStringLiteral("set local_ports {")));
        QVERIFY(text.contains(QStringLiteral("set proxy_addrs {")));
        QVERIFY2(!text.contains(QStringLiteral("proxy_addrs6")),
                 "未提供 v6 排除 CIDR 时不应生成 proxy_addrs6 集合");

        QVERIFY2(text.contains(QStringLiteral("elements = { %1 }")
                                   .arg(CaptureRules::reserved4Cidrs().join(
                                       QStringLiteral(", ")))),
                 "reserved4 集合必须完整包含 §4.3 排除网段");
        QVERIFY2(text.contains(QStringLiteral("elements = { %1 }")
                                   .arg(CaptureRules::reserved6Cidrs().join(
                                       QStringLiteral(", ")))),
                 "reserved6 集合必须完整包含 §4.3 排除网段");
        QVERIFY2(text.contains(QStringLiteral("elements = { 10085, 10808, 12000, 12001 }")),
                 "local_ports 集合必须包含去重升序的 socks/http/api/effectiveCapturePort");
        QCOMPARE(CaptureRules::localPorts(options),
                 QStringList({ QStringLiteral("10085"), QStringLiteral("10808"),
                               QStringLiteral("12000"), QStringLiteral("12001") }));

        QVERIFY2(text.contains(QStringLiteral("type filter hook prerouting priority mangle")),
                 "TPROXY prerouting 链必须是 filter/mangle");
        QVERIFY2(text.contains(QStringLiteral("type route hook output priority mangle")),
                 "TPROXY output 链必须是 route/mangle");

        // Bypass mark first, once in each chain.
        QCOMPARE(text.count(QStringLiteral("meta mark 0x1f3a return")), 2);
        QVERIFY(text.contains(QStringLiteral("ip daddr @reserved4 return")));
        QVERIFY(text.contains(QStringLiteral("ip6 daddr @reserved6 return")));
        QVERIFY(text.contains(
            QStringLiteral("meta l4proto { tcp, udp } th dport @local_ports return")));

        QVERIFY(text.contains(QStringLiteral(
            "ip protocol tcp meta mark set 0x1f3b tproxy ip to :%1 accept").arg(expectedPort)));
        QVERIFY(text.contains(QStringLiteral(
            "ip6 nexthdr tcp meta mark set 0x1f3b tproxy ip6 to :%1 accept").arg(expectedPort)));
        QVERIFY(text.contains(QStringLiteral(
            "ip protocol udp meta mark set 0x1f3b tproxy ip to :%1 accept").arg(expectedPort)));
        QVERIFY(text.contains(QStringLiteral(
            "ip6 nexthdr udp meta mark set 0x1f3b tproxy ip6 to :%1 accept").arg(expectedPort)));
        QVERIFY(text.contains(
            QStringLiteral("meta l4proto { tcp, udp } meta mark set 0x1f3b")));
        QVERIFY2(!text.contains(QStringLiteral("reject_udp")),
                 "TPROXY 不生成 REDIRECT 的 UDP 拒绝链");
    }

    void nftRedirectStructureAndUdpSwitches()
    {
        const CaptureMode::Options options = makeOptions();
        const QString expectedPort = QString::number(CaptureMode::effectiveCapturePort(options));

        const QString text = CaptureRules::nftRuleset(Mode::Redirect, options);
        QVERIFY(text.startsWith(QStringLiteral("destroy table inet xray_capture\n")));
        QVERIFY(text.contains(QStringLiteral("table inet xray_capture {")));
        QVERIFY2(text.contains(QStringLiteral("elements = { 10085, 10808, 12000, 12001 }")),
                 "REDIRECT local_ports 必须与 effectiveCapturePort 一致");
        QVERIFY2(text.contains(QStringLiteral("meta mark 0x1f3a return")),
                 "REDIRECT 必须放行带放行 mark 的出站连接");
        QCOMPARE(text.count(QStringLiteral("meta mark 0x1f3a return")), 3);
        QVERIFY(text.contains(QStringLiteral("ip daddr @reserved4 return")));
        QVERIFY(text.contains(QStringLiteral("ip6 daddr @reserved6 return")));
        QVERIFY2(text.contains(
                     QStringLiteral("type nat hook prerouting priority dstnat")),
                 "REDIRECT prerouting 必须是 nat/dstnat");
        QVERIFY2(text.contains(QStringLiteral("type nat hook output priority dstnat")),
                 "REDIRECT output 必须是 nat/dstnat");
        QVERIFY(text.contains(QStringLiteral("tcp dport @local_ports return")));
        QVERIFY(text.contains(
            QStringLiteral("meta l4proto tcp redirect to :%1").arg(expectedPort)));
        QCOMPARE(text.count(QStringLiteral("meta l4proto tcp redirect to :%1").arg(expectedPort)),
                 2);
        QVERIFY2(!text.contains(QStringLiteral("tproxy"), Qt::CaseInsensitive),
                 "REDIRECT nft 文本不得出现 tproxy");
        QVERIFY(text.contains(QStringLiteral("chain reject_udp {")));
        QVERIFY(text.contains(QStringLiteral("chain reject_udp_out {")));
        QVERIFY(text.contains(QStringLiteral(
            "meta nfproto ipv6 meta l4proto udp reject with icmpv6 type port-unreachable")));
        QVERIFY(text.contains(QStringLiteral(
            "meta l4proto udp udp dport 53 reject with icmp type port-unreachable")));
        QVERIFY(text.contains(QStringLiteral(
            "meta l4proto udp udp dport 443 reject with icmp type port-unreachable")));
        QVERIFY(text.contains(QStringLiteral(
            "meta l4proto udp udp dport 853 reject with icmp type port-unreachable")));
        QVERIFY2(!text.contains(
                     QStringLiteral("meta l4proto udp reject with icmp type port-unreachable")),
                 "redirectRejectAllUdp=false 时不应有 catch-all UDP reject");

        CaptureMode::Options noQuic = options;
        noQuic.redirectRejectQuic = false;
        const QString noQuicText = CaptureRules::nftRuleset(Mode::Redirect, noQuic);
        QVERIFY2(!noQuicText.contains(QStringLiteral("udp dport 443 reject")),
                 "redirectRejectQuic=false 时必须去掉 UDP/443 拒绝");
        QVERIFY(noQuicText.contains(QStringLiteral("udp dport 53 reject")));
        QVERIFY(noQuicText.contains(QStringLiteral("udp dport 853 reject")));

        CaptureMode::Options rejectAll = options;
        rejectAll.redirectRejectAllUdp = true;
        const QString rejectAllText = CaptureRules::nftRuleset(Mode::Redirect, rejectAll);
        const QString catchAll =
            QStringLiteral("meta l4proto udp reject with icmp type port-unreachable");
        QCOMPARE(rejectAllText.count(catchAll), 2);

        CaptureMode::Options rejectAllNoQuic = rejectAll;
        rejectAllNoQuic.redirectRejectQuic = false;
        const QString bothText = CaptureRules::nftRuleset(Mode::Redirect, rejectAllNoQuic);
        QVERIFY(!bothText.contains(QStringLiteral("udp dport 443 reject")));
        QCOMPARE(bothText.count(catchAll), 2);
    }

    void nftProxyExcludeAndInjectionDefense()
    {
        CaptureMode::Options options = makeOptions();
        options.excludeCidrs = {
            QStringLiteral("203.0.113.0/24"),
            QStringLiteral("2001:db8::/32"),
            QStringLiteral("1.2.3.4/32; rm -rf /"),
            QStringLiteral("999.1.1.1/24"),
            QStringLiteral("10.0.0.0 /8"),
            QStringLiteral("::::"),
        };

        QCOMPARE(CaptureRules::proxyCidrs4(options),
                 QStringList({ QStringLiteral("203.0.113.0/24") }));
        QCOMPARE(CaptureRules::proxyCidrs6(options),
                 QStringList({ QStringLiteral("2001:db8::/32") }));

        const QString text = CaptureRules::nftRuleset(Mode::Tproxy, options);
        QVERIFY(text.contains(QStringLiteral("set proxy_addrs {")));
        QVERIFY(text.contains(QStringLiteral("set proxy_addrs6 {")));
        QVERIFY(text.contains(QStringLiteral("elements = { 203.0.113.0/24 }")));
        QVERIFY(text.contains(QStringLiteral("elements = { 2001:db8::/32 }")));
        QVERIFY(text.contains(QStringLiteral("ip daddr @proxy_addrs return")));
        QVERIFY(text.contains(QStringLiteral("ip6 daddr @proxy_addrs6 return")));
        QVERIFY2(!text.contains(QStringLiteral("rm -rf")), "恶意 excludeCidrs 不得进入 nft 输出");
        QVERIFY2(!text.contains(QStringLiteral("1.2.3.4/32")),
                 "注入字符串整体不得进入 nft 输出");
        QVERIFY2(!text.contains(QStringLiteral("999.1.1.1")),
                 "非法 CIDR 不得进入 nft 输出");
        QVERIFY2(!text.contains(QStringLiteral("10.0.0.0 /8")),
                 "带空格 CIDR 不得进入 nft 输出");
        QVERIFY2(!text.contains(QStringLiteral("::::")), "畸形 IPv6 不得进入 nft 输出");

        const QString redirectText = CaptureRules::nftRuleset(Mode::Redirect, options);
        QVERIFY(redirectText.contains(QStringLiteral("ip daddr @proxy_addrs return")));
        QVERIFY(redirectText.contains(QStringLiteral("ip6 daddr @proxy_addrs6 return")));
        QVERIFY(!redirectText.contains(QStringLiteral("rm -rf")));
        QVERIFY(!redirectText.contains(QStringLiteral("1.2.3.4/32")));
    }

    void nftInstallUninstallAndObjects()
    {
        const CaptureMode::Options options = makeOptions();
        const QList<Command> install = CaptureRules::nftInstall(Mode::Tproxy, options);
        QCOMPARE(install.size(), 2);
        QCOMPARE(install.at(0).argv,
                 QStringList({ QStringLiteral("nft"), QStringLiteral("-c"),
                               QStringLiteral("-f"),
                               QStringLiteral("/run/xraya/ruleset.nft") }));
        QCOMPARE(install.at(0).ignoreFailure, false);
        QCOMPARE(install.at(1).argv,
                 QStringList({ QStringLiteral("nft"), QStringLiteral("-f"),
                               QStringLiteral("/run/xraya/ruleset.nft") }));
        QCOMPARE(install.at(1).ignoreFailure, false);

        for (const Mode mode : { Mode::Tproxy, Mode::Redirect }) {
            const QList<Command> uninstall = CaptureRules::nftUninstall(mode, options);
            QCOMPARE(uninstall.size(), 1);
            QCOMPARE(uninstall.first().argv,
                     QStringList({ QStringLiteral("nft"), QStringLiteral("destroy"),
                                   QStringLiteral("table"), QStringLiteral("inet"),
                                   QStringLiteral("xray_capture") }));
            QVERIFY2(uninstall.first().ignoreFailure,
                     "删除不存在的 nft 表必须被容忍（幂等卸载）");
        }

        for (const Mode mode : { Mode::LocalOnly, Mode::SystemProxy, Mode::Tun }) {
            QVERIFY(CaptureRules::nftRuleset(mode, options).isEmpty());
            QVERIFY(CaptureRules::nftInstall(mode, options).isEmpty());
            QVERIFY(CaptureRules::nftUninstall(mode, options).isEmpty());
            QVERIFY(CaptureRules::install(mode, options, Backend::Nftables).isEmpty());
            QVERIFY(CaptureRules::install(mode, options, Backend::Iptables).isEmpty());
            QVERIFY(CaptureRules::uninstall(mode, options, Backend::Nftables).isEmpty());
            QVERIFY(CaptureRules::uninstall(mode, options, Backend::Iptables).isEmpty());
            QVERIFY(CaptureRules::installedObjects(mode, Backend::Nftables).isEmpty());
            QVERIFY(CaptureRules::installedObjects(mode, Backend::Iptables).isEmpty());
        }

        const QStringList tproxyNft = CaptureRules::installedObjects(Mode::Tproxy, Backend::Nftables);
        QVERIFY(tproxyNft.contains(QStringLiteral("nft:inet xray_capture")));
        QVERIFY(tproxyNft.contains(QStringLiteral("iprule:0x1f3b/7994")));
        QVERIFY(tproxyNft.contains(QStringLiteral("iproute:7994")));

        const QStringList redirectNft =
            CaptureRules::installedObjects(Mode::Redirect, Backend::Nftables);
        QCOMPARE(redirectNft, QStringList({ QStringLiteral("nft:inet xray_capture") }));

        const QStringList tproxyIpt =
            CaptureRules::installedObjects(Mode::Tproxy, Backend::Iptables);
        QVERIFY(tproxyIpt.contains(QStringLiteral("ipt:mangle:XRAYA_TPROXY")));
        QVERIFY(tproxyIpt.contains(QStringLiteral("ipt:mangle:XRAYA_TPROXY_OUT")));
        QVERIFY(tproxyIpt.contains(QStringLiteral("iprule:0x1f3b/7994")));
        QVERIFY(tproxyIpt.contains(QStringLiteral("iproute:7994")));

        const QStringList redirectIpt =
            CaptureRules::installedObjects(Mode::Redirect, Backend::Iptables);
        QVERIFY(redirectIpt.contains(QStringLiteral("ipt:nat:XRAYA_REDIRECT")));
        QVERIFY(redirectIpt.contains(QStringLiteral("ipt6:nat:XRAYA_REDIRECT")));
        QVERIFY(redirectIpt.contains(QStringLiteral("ipt:filter:XRAYA_REJECT")));
        QVERIFY(redirectIpt.contains(QStringLiteral("ipt6:filter:XRAYA_REJECT6")));
        for (const QString &object : redirectIpt) {
            QVERIFY2(!object.startsWith(QStringLiteral("iprule:")),
                     "REDIRECT 不得记录 ip rule 对象");
            QVERIFY2(!object.startsWith(QStringLiteral("iproute:")),
                     "REDIRECT 不得记录 ip route 对象");
        }
    }

    void policyRoutingSequenceAndIdempotence()
    {
        const CaptureMode::Options options = makeOptions();
        const QList<Command> install = CaptureRules::policyRoutingInstall(options);
        QCOMPARE(install.size(), 12);

        const QList<QStringList> expected = {
            { QStringLiteral("ip"), QStringLiteral("rule"), QStringLiteral("del"),
              QStringLiteral("fwmark"), QStringLiteral("0x1f3b"), QStringLiteral("lookup"),
              QStringLiteral("7994"), QStringLiteral("pref"), QStringLiteral("100") },
            { QStringLiteral("ip"), QStringLiteral("rule"), QStringLiteral("del"),
              QStringLiteral("fwmark"), QStringLiteral("0x1f3a"), QStringLiteral("lookup"),
              QStringLiteral("main"), QStringLiteral("pref"), QStringLiteral("90") },
            { QStringLiteral("ip"), QStringLiteral("-6"), QStringLiteral("rule"),
              QStringLiteral("del"), QStringLiteral("fwmark"), QStringLiteral("0x1f3b"),
              QStringLiteral("lookup"), QStringLiteral("7994"), QStringLiteral("pref"),
              QStringLiteral("100") },
            { QStringLiteral("ip"), QStringLiteral("-6"), QStringLiteral("rule"),
              QStringLiteral("del"), QStringLiteral("fwmark"), QStringLiteral("0x1f3a"),
              QStringLiteral("lookup"), QStringLiteral("main"), QStringLiteral("pref"),
              QStringLiteral("90") },
            { QStringLiteral("ip"), QStringLiteral("route"), QStringLiteral("del"),
              QStringLiteral("local"), QStringLiteral("0.0.0.0/0"), QStringLiteral("dev"),
              QStringLiteral("lo"), QStringLiteral("table"), QStringLiteral("7994") },
            { QStringLiteral("ip"), QStringLiteral("-6"), QStringLiteral("route"),
              QStringLiteral("del"), QStringLiteral("local"), QStringLiteral("::/0"),
              QStringLiteral("dev"), QStringLiteral("lo"), QStringLiteral("table"),
              QStringLiteral("7994") },
            { QStringLiteral("ip"), QStringLiteral("route"), QStringLiteral("replace"),
              QStringLiteral("local"), QStringLiteral("0.0.0.0/0"), QStringLiteral("dev"),
              QStringLiteral("lo"), QStringLiteral("table"), QStringLiteral("7994") },
            { QStringLiteral("ip"), QStringLiteral("route"), QStringLiteral("replace"),
              QStringLiteral("local"), QStringLiteral("::/0"), QStringLiteral("dev"),
              QStringLiteral("lo"), QStringLiteral("table"), QStringLiteral("7994") },
            { QStringLiteral("ip"), QStringLiteral("rule"), QStringLiteral("add"),
              QStringLiteral("fwmark"), QStringLiteral("0x1f3a"), QStringLiteral("lookup"),
              QStringLiteral("main"), QStringLiteral("pref"), QStringLiteral("90") },
            { QStringLiteral("ip"), QStringLiteral("-6"), QStringLiteral("rule"),
              QStringLiteral("add"), QStringLiteral("fwmark"), QStringLiteral("0x1f3a"),
              QStringLiteral("lookup"), QStringLiteral("main"), QStringLiteral("pref"),
              QStringLiteral("90") },
            { QStringLiteral("ip"), QStringLiteral("rule"), QStringLiteral("add"),
              QStringLiteral("fwmark"), QStringLiteral("0x1f3b"), QStringLiteral("lookup"),
              QStringLiteral("7994"), QStringLiteral("pref"), QStringLiteral("100") },
            { QStringLiteral("ip"), QStringLiteral("-6"), QStringLiteral("rule"),
              QStringLiteral("add"), QStringLiteral("fwmark"), QStringLiteral("0x1f3b"),
              QStringLiteral("lookup"), QStringLiteral("7994"), QStringLiteral("pref"),
              QStringLiteral("100") },
        };
        const QList<bool> ignore = { true, true, true, true, true, true,
                                     false, true, false, true, false, true };
        for (int i = 0; i < expected.size(); ++i) {
            QCOMPARE(install.at(i).argv, expected.at(i));
            QCOMPARE(install.at(i).ignoreFailure, ignore.at(i));
        }
        // Delete owned rules/routes before replace/add so repeated installs are idempotent and leave other tables untouched.
        QVERIFY(install.at(0).ignoreFailure);
        QVERIFY(install.at(1).ignoreFailure);

        const QList<Command> uninstall = CaptureRules::policyRoutingUninstall(options);
        QCOMPARE(uninstall.size(), 6);
        const QList<QStringList> expectedUninstall = {
            { QStringLiteral("ip"), QStringLiteral("rule"), QStringLiteral("del"),
              QStringLiteral("fwmark"), QStringLiteral("0x1f3b"), QStringLiteral("lookup"),
              QStringLiteral("7994"), QStringLiteral("pref"), QStringLiteral("100") },
            { QStringLiteral("ip"), QStringLiteral("rule"), QStringLiteral("del"),
              QStringLiteral("fwmark"), QStringLiteral("0x1f3a"), QStringLiteral("lookup"),
              QStringLiteral("main"), QStringLiteral("pref"), QStringLiteral("90") },
            { QStringLiteral("ip"), QStringLiteral("-6"), QStringLiteral("rule"),
              QStringLiteral("del"), QStringLiteral("fwmark"), QStringLiteral("0x1f3b"),
              QStringLiteral("lookup"), QStringLiteral("7994"), QStringLiteral("pref"),
              QStringLiteral("100") },
            { QStringLiteral("ip"), QStringLiteral("-6"), QStringLiteral("rule"),
              QStringLiteral("del"), QStringLiteral("fwmark"), QStringLiteral("0x1f3a"),
              QStringLiteral("lookup"), QStringLiteral("main"), QStringLiteral("pref"),
              QStringLiteral("90") },
            { QStringLiteral("ip"), QStringLiteral("route"), QStringLiteral("del"),
              QStringLiteral("local"), QStringLiteral("0.0.0.0/0"), QStringLiteral("dev"),
              QStringLiteral("lo"), QStringLiteral("table"), QStringLiteral("7994") },
            { QStringLiteral("ip"), QStringLiteral("-6"), QStringLiteral("route"),
              QStringLiteral("del"), QStringLiteral("local"), QStringLiteral("::/0"),
              QStringLiteral("dev"), QStringLiteral("lo"), QStringLiteral("table"),
              QStringLiteral("7994") },
        };
        for (int i = 0; i < expectedUninstall.size(); ++i) {
            QCOMPARE(uninstall.at(i).argv, expectedUninstall.at(i));
            QVERIFY2(uninstall.at(i).ignoreFailure,
                     "策略路由卸载必须容忍不存在（重复清理幂等）");
        }

        CaptureMode::Options custom = options;
        custom.mark = 0x12345;
        custom.tproxyMark = 0x23456;
        custom.routeTable = 8888;
        const QList<Command> customCommands = CaptureRules::policyRoutingInstall(custom);
        const QString joined = commandText(customCommands);
        QVERIFY(joined.contains(QStringLiteral("fwmark 0x12345 lookup main pref 90")));
        QVERIFY(joined.contains(QStringLiteral("fwmark 0x23456 lookup 8888 pref 100")));
        QVERIFY(joined.contains(QStringLiteral("ip -6 rule add fwmark 0x23456 lookup 8888 pref 100")));
        QVERIFY(joined.contains(QStringLiteral("route replace local 0.0.0.0/0 dev lo table 8888")));
        QVERIFY(joined.contains(QStringLiteral("ip -6 route del local ::/0 dev lo table 8888")));
        QVERIFY2(!joined.contains(QStringLiteral("flush")),
                 "策略路由不得对任意表执行整表 flush");

        const QList<Command> fullTproxy = CaptureRules::install(Mode::Tproxy, options,
                                                                Backend::Nftables);
        QCOMPARE(fullTproxy.size(), 14);
        QCOMPARE(fullTproxy.at(0).argv.first(), QStringLiteral("nft"));
        QCOMPARE(fullTproxy.at(1).argv.first(), QStringLiteral("nft"));
        for (int i = 0; i < install.size(); ++i)
            QCOMPARE(fullTproxy.at(2 + i).argv, install.at(i).argv);

        const QList<Command> fullRedirect = CaptureRules::install(Mode::Redirect, options,
                                                                  Backend::Nftables);
        QCOMPARE(fullRedirect.size(), 2);
        for (const Command &command : fullRedirect)
            QCOMPARE(command.argv.first(), QStringLiteral("nft"));

        const QList<Command> fullTproxyIpt = CaptureRules::install(Mode::Tproxy, options,
                                                                   Backend::Iptables);
        QVERIFY(hasArgvContaining(fullTproxyIpt, [](const QStringList &argv) {
            return argv.first() == QLatin1String("ip")
                   && argv.contains(QStringLiteral("rule"))
                   && argv.contains(QStringLiteral("add"));
        }));

        const QList<Command> uninstallTproxy = CaptureRules::uninstall(Mode::Tproxy, options,
                                                                       Backend::Nftables);
        QCOMPARE(uninstallTproxy.size(), 7);
        for (int i = 0; i < uninstall.size(); ++i)
            QCOMPARE(uninstallTproxy.at(i).argv, uninstall.at(i).argv);
        QCOMPARE(uninstallTproxy.at(6).argv.first(), QStringLiteral("nft"));

        const QList<Command> uninstallTproxyIpt =
            CaptureRules::uninstall(Mode::Tproxy, options, Backend::Iptables);
        QVERIFY(uninstallTproxyIpt.size() > 4);
        QCOMPARE(uninstallTproxyIpt.at(0).argv, uninstall.at(0).argv);
        QVERIFY2(!hasArgvContaining(uninstallTproxyIpt, [](const QStringList &argv) {
                     return argv.first() == QLatin1String("nft");
                 }),
                 "显式 iptables 后端卸载不应调用 nft");

        const QList<Command> uninstallRedirect = CaptureRules::uninstall(Mode::Redirect, options,
                                                                         Backend::Nftables);
        QCOMPARE(uninstallRedirect.size(), 1);
        QCOMPARE(uninstallRedirect.first().argv.first(), QStringLiteral("nft"));
        QVERIFY2(!hasArgvContaining(uninstallRedirect,
                                    [](const QStringList &argv) {
                                        return argv.first() == QLatin1String("ip");
                                    }),
                 "REDIRECT 卸载不得包含任何 ip rule/route 命令");
    }

    void iptablesFallbackTproxy()
    {
        const CaptureMode::Options options = makeOptions();
        const QString port = QString::number(CaptureMode::effectiveCapturePort(options));
        const QList<Command> commands = CaptureRules::iptablesInstall(Mode::Tproxy, options);
        QVERIFY(!commands.isEmpty());
        for (const Command &command : commands) {
            QVERIFY2(command.argv.first() == QLatin1String("iptables")
                         || command.argv.first() == QLatin1String("ip6tables"),
                     "iptables 后端只能生成 iptables/ip6tables 命令");
        }

        // Chain creation with -N tolerates an existing chain; the following -F must succeed.
        for (const QStringList &prefix :
             { iptPrefix(QStringLiteral("mangle")), ip6tPrefix(QStringLiteral("mangle")) }) {
            for (const QString &chain :
                 { QStringLiteral("XRAYA_TPROXY"), QStringLiteral("XRAYA_TPROXY_OUT") }) {
                const QStringList create =
                    withPrefix(prefix, { QStringLiteral("-N"), chain });
                const QStringList flush = withPrefix(prefix, { QStringLiteral("-F"), chain });
                bool sawCreate = false;
                for (int i = 0; i < commands.size(); ++i) {
                    if (commands.at(i).argv == create) {
                        sawCreate = true;
                        QVERIFY2(commands.at(i).ignoreFailure,
                                 "-N 已存在必须容忍失败（幂等建链）");
                        QVERIFY(i + 1 < commands.size());
                        QCOMPARE(commands.at(i + 1).argv, flush);
                        QVERIFY2(!commands.at(i + 1).ignoreFailure,
                                 "-F 失败不能被吞掉");
                        break;
                    }
                }
                QVERIFY2(sawCreate, qPrintable(QStringLiteral("缺少建链命令：%1")
                                                   .arg(create.join(QLatin1Char(' ')))));
            }
        }

        // Detach old jumps with ignoreFailure first, then attach the new jumps.
        const QStringList delPrerouting =
            withPrefix(iptPrefix(QStringLiteral("mangle")),
                       { QStringLiteral("-D"), QStringLiteral("PREROUTING"), QStringLiteral("-p"),
                         QStringLiteral("tcp"), QStringLiteral("-j"),
                         QStringLiteral("XRAYA_TPROXY") });
        const QStringList addPrerouting =
            withPrefix(iptPrefix(QStringLiteral("mangle")),
                       { QStringLiteral("-A"), QStringLiteral("PREROUTING"), QStringLiteral("-p"),
                         QStringLiteral("tcp"), QStringLiteral("-j"),
                         QStringLiteral("XRAYA_TPROXY") });
        QVERIFY(hasCommand(commands, delPrerouting, true));
        QVERIFY(hasCommand(commands, addPrerouting, false));
        QVERIFY2(hasArgvContaining(commands, [&](const QStringList &argv) {
                     return argv == delPrerouting;
                 }),
                 "旧跳转删除命令必须存在");
        for (const QString &proto : { QStringLiteral("tcp"), QStringLiteral("udp") }) {
            QVERIFY(hasCommand(commands,
                               withPrefix(iptPrefix(QStringLiteral("mangle")),
                                          { QStringLiteral("-D"), QStringLiteral("PREROUTING"),
                                            QStringLiteral("-p"), proto, QStringLiteral("-j"),
                                            QStringLiteral("XRAYA_TPROXY") }),
                               true));
            QVERIFY(hasCommand(commands,
                               withPrefix(ip6tPrefix(QStringLiteral("mangle")),
                                          { QStringLiteral("-D"), QStringLiteral("PREROUTING"),
                                            QStringLiteral("-p"), proto, QStringLiteral("-j"),
                                            QStringLiteral("XRAYA_TPROXY") }),
                               true));
            QVERIFY(hasCommand(commands,
                               withPrefix(iptPrefix(QStringLiteral("mangle")),
                                          { QStringLiteral("-D"), QStringLiteral("OUTPUT"),
                                            QStringLiteral("-p"), proto, QStringLiteral("-j"),
                                            QStringLiteral("XRAYA_TPROXY_OUT") }),
                               true));
            QVERIFY(hasCommand(commands,
                               withPrefix(ip6tPrefix(QStringLiteral("mangle")),
                                          { QStringLiteral("-D"), QStringLiteral("OUTPUT"),
                                            QStringLiteral("-p"), proto, QStringLiteral("-j"),
                                            QStringLiteral("XRAYA_TPROXY_OUT") }),
                               true));
        }

        // Exclusions, local ports, capture, and local outbound marking.
        for (const QStringList &prefix :
             { iptPrefix(QStringLiteral("mangle")), ip6tPrefix(QStringLiteral("mangle")) }) {
            const QString expectedReserved =
                prefix.at(0) == QLatin1String("ip6tables")
                    ? QStringLiteral("fc00::/7")
                    : QStringLiteral("10.0.0.0/8");
            QVERIFY(hasCommand(commands,
                               withPrefix(prefix,
                                          { QStringLiteral("-A"), QStringLiteral("XRAYA_TPROXY"),
                                            QStringLiteral("-m"), QStringLiteral("mark"),
                                            QStringLiteral("--mark"),
                                            QStringLiteral("0x1f3a/0xffffffff"),
                                            QStringLiteral("-j"), QStringLiteral("RETURN") }),
                               false));
            QVERIFY(hasArgvContaining(commands, [&](const QStringList &argv) {
                return argv.size() > 6 && argv.at(0) == prefix.at(0)
                       && argv.mid(1, 4) == prefix.mid(1, 4)
                       && argv.contains(QStringLiteral("XRAYA_TPROXY"))
                       && argvContainsPair(argv, QStringLiteral("-d"),
                                           expectedReserved)
                       && argv.contains(QStringLiteral("RETURN"));
            }));
            for (const QString &proto : { QStringLiteral("tcp"), QStringLiteral("udp") }) {
                QVERIFY(hasCommand(commands,
                                   withPrefix(prefix,
                                              { QStringLiteral("-A"),
                                                QStringLiteral("XRAYA_TPROXY"),
                                                QStringLiteral("-p"), proto,
                                                QStringLiteral("--dport"), port,
                                                QStringLiteral("-j"), QStringLiteral("RETURN") }),
                                   false));
                QVERIFY(hasCommand(commands,
                                   withPrefix(prefix,
                                              { QStringLiteral("-A"),
                                                QStringLiteral("XRAYA_TPROXY"),
                                                QStringLiteral("-p"), proto,
                                                QStringLiteral("-j"), QStringLiteral("TPROXY"),
                                                QStringLiteral("--on-port"), port,
                                                QStringLiteral("--tproxy-mark"),
                                                QStringLiteral("0x1f3b/0xffffffff") }),
                                   false));
            }
            QVERIFY(hasCommand(commands,
                               withPrefix(prefix,
                                          { QStringLiteral("-A"), QStringLiteral("XRAYA_TPROXY_OUT"),
                                            QStringLiteral("-m"), QStringLiteral("mark"),
                                            QStringLiteral("--mark"),
                                            QStringLiteral("0x1f3a/0xffffffff"),
                                            QStringLiteral("-j"), QStringLiteral("RETURN") }),
                               false));
            QVERIFY(hasCommand(commands,
                               withPrefix(prefix,
                                          { QStringLiteral("-A"), QStringLiteral("XRAYA_TPROXY_OUT"),
                                            QStringLiteral("-o"), QStringLiteral("lo"),
                                            QStringLiteral("-j"), QStringLiteral("RETURN") }),
                               false));
            QVERIFY(hasCommand(commands,
                               withPrefix(prefix,
                                          { QStringLiteral("-A"), QStringLiteral("XRAYA_TPROXY_OUT"),
                                            QStringLiteral("-p"), QStringLiteral("tcp"),
                                            QStringLiteral("-j"), QStringLiteral("MARK"),
                                            QStringLiteral("--set-mark"),
                                            QStringLiteral("0x1f3b") }),
                               false));
        }

        // Port consistency: every --on-port equals effectiveCapturePort.
        for (const Command &command : commands) {
            for (int i = 0; i + 1 < command.argv.size(); ++i) {
                if (command.argv.at(i) == QLatin1String("--on-port"))
                    QCOMPARE(command.argv.at(i + 1), port);
            }
        }
    }

    void iptablesFallbackRedirectAndUdpSwitches()
    {
        const CaptureMode::Options options = makeOptions();
        const QString port = QString::number(CaptureMode::effectiveCapturePort(options));
        const QList<Command> commands = CaptureRules::iptablesInstall(Mode::Redirect, options);
        QVERIFY(!commands.isEmpty());
        for (const Command &command : commands) {
            QVERIFY2(command.argv.first() == QLatin1String("iptables")
                         || command.argv.first() == QLatin1String("ip6tables"),
                     "REDIRECT iptables 回退只能调用 iptables/ip6tables");
        }

        for (const QStringList &prefix :
             { iptPrefix(QStringLiteral("nat")), ip6tPrefix(QStringLiteral("nat")) }) {
            QVERIFY(hasCommand(commands,
                               withPrefix(prefix,
                                          { QStringLiteral("-A"), QStringLiteral("XRAYA_REDIRECT"),
                                            QStringLiteral("-p"), QStringLiteral("tcp"),
                                            QStringLiteral("-j"), QStringLiteral("REDIRECT"),
                                            QStringLiteral("--to-ports"), port }),
                               false));
            QVERIFY(hasCommand(commands,
                               withPrefix(prefix,
                                          { QStringLiteral("-A"), QStringLiteral("XRAYA_REDIRECT"),
                                            QStringLiteral("-m"), QStringLiteral("mark"),
                                            QStringLiteral("--mark"),
                                            QStringLiteral("0x1f3a/0xffffffff"),
                                            QStringLiteral("-j"), QStringLiteral("RETURN") }),
                               false));
            for (const QString &localPort :
                 CaptureRules::localPorts(options)) {
                QVERIFY(hasCommand(commands,
                                   withPrefix(prefix,
                                              { QStringLiteral("-A"),
                                                QStringLiteral("XRAYA_REDIRECT"),
                                                QStringLiteral("-p"), QStringLiteral("tcp"),
                                                QStringLiteral("--dport"), localPort,
                                                QStringLiteral("-j"), QStringLiteral("RETURN") }),
                                   false));
            }
        }

        const QStringList rejectPrefix = iptPrefix(QStringLiteral("filter"));
        const QStringList reject6Prefix = ip6tPrefix(QStringLiteral("filter"));
        QVERIFY(hasCommand(commands,
                           withPrefix(rejectPrefix,
                                      { QStringLiteral("-A"), QStringLiteral("XRAYA_REJECT"),
                                        QStringLiteral("-p"), QStringLiteral("udp"),
                                        QStringLiteral("--dport"), QStringLiteral("53"),
                                        QStringLiteral("-j"), QStringLiteral("REJECT"),
                                        QStringLiteral("--reject-with"),
                                        QStringLiteral("icmp-port-unreachable") }),
                           false));
        QVERIFY(hasCommand(commands,
                           withPrefix(rejectPrefix,
                                      { QStringLiteral("-A"), QStringLiteral("XRAYA_REJECT"),
                                        QStringLiteral("-p"), QStringLiteral("udp"),
                                        QStringLiteral("--dport"), QStringLiteral("443"),
                                        QStringLiteral("-j"), QStringLiteral("REJECT"),
                                        QStringLiteral("--reject-with"),
                                        QStringLiteral("icmp-port-unreachable") }),
                           false));
        QVERIFY(hasCommand(commands,
                           withPrefix(rejectPrefix,
                                      { QStringLiteral("-A"), QStringLiteral("XRAYA_REJECT"),
                                        QStringLiteral("-p"), QStringLiteral("udp"),
                                        QStringLiteral("--dport"), QStringLiteral("853"),
                                        QStringLiteral("-j"), QStringLiteral("REJECT"),
                                        QStringLiteral("--reject-with"),
                                        QStringLiteral("icmp-port-unreachable") }),
                           false));
        QVERIFY2(hasCommand(commands,
                            withPrefix(rejectPrefix,
                                       { QStringLiteral("-A"), QStringLiteral("XRAYA_REJECT"),
                                         QStringLiteral("-p"), QStringLiteral("udp"),
                                         QStringLiteral("-j"), QStringLiteral("RETURN") }),
                            false),
                 "redirectRejectAllUdp=false 时 v4 其它 UDP 兜底 RETURN");
        QVERIFY(hasCommand(commands,
                           withPrefix(reject6Prefix,
                                      { QStringLiteral("-A"), QStringLiteral("XRAYA_REJECT6"),
                                        QStringLiteral("-p"), QStringLiteral("udp"),
                                        QStringLiteral("-j"), QStringLiteral("REJECT"),
                                        QStringLiteral("--reject-with"),
                                        QStringLiteral("icmp6-port-unreachable") }),
                           false));

        CaptureMode::Options noQuic = options;
        noQuic.redirectRejectQuic = false;
        const QList<Command> noQuicCommands =
            CaptureRules::iptablesInstall(Mode::Redirect, noQuic);
        QVERIFY2(!hasArgvContaining(noQuicCommands, [](const QStringList &argv) {
                     return argv.contains(QStringLiteral("XRAYA_REJECT"))
                            && argvContainsPair(argv, QStringLiteral("--dport"),
                                                QStringLiteral("443"))
                            && argv.contains(QStringLiteral("REJECT"));
                 }),
                 "redirectRejectQuic=false 时不得生成 UDP/443 REJECT 规则");
        QVERIFY(hasArgvContaining(noQuicCommands, [](const QStringList &argv) {
            return argv.contains(QStringLiteral("XRAYA_REJECT"))
                   && argvContainsPair(argv, QStringLiteral("--dport"), QStringLiteral("53"))
                   && argv.contains(QStringLiteral("REJECT"));
        }));

        CaptureMode::Options rejectAll = options;
        rejectAll.redirectRejectAllUdp = true;
        const QList<Command> rejectAllCommands =
            CaptureRules::iptablesInstall(Mode::Redirect, rejectAll);
        QVERIFY2(!hasCommand(rejectAllCommands,
                             withPrefix(rejectPrefix,
                                        { QStringLiteral("-A"), QStringLiteral("XRAYA_REJECT"),
                                          QStringLiteral("-p"), QStringLiteral("udp"),
                                          QStringLiteral("-j"), QStringLiteral("RETURN") }),
                             false),
                 "redirectRejectAllUdp=true 时不得保留 v4 UDP 兜底 RETURN");
        QVERIFY(hasCommand(rejectAllCommands,
                           withPrefix(rejectPrefix,
                                      { QStringLiteral("-A"), QStringLiteral("XRAYA_REJECT"),
                                        QStringLiteral("-p"), QStringLiteral("udp"),
                                        QStringLiteral("-j"), QStringLiteral("REJECT"),
                                        QStringLiteral("--reject-with"),
                                        QStringLiteral("icmp-port-unreachable") }),
                           false));

        const QList<Command> full =
            CaptureRules::install(Mode::Redirect, options, Backend::Iptables);
        for (const Command &command : full) {
            QVERIFY2(command.argv.first() != QLatin1String("ip"),
                     "REDIRECT 不得下发任何策略路由命令");
        }
    }

    void iptablesUninstallCoversAllOwnChains()
    {
        const CaptureMode::Options options = makeOptions();
        const QStringList ownChains = {
            QStringLiteral("XRAYA_TPROXY"), QStringLiteral("XRAYA_TPROXY_OUT"),
            QStringLiteral("XRAYA_REDIRECT"), QStringLiteral("XRAYA_REJECT"),
            QStringLiteral("XRAYA_REJECT6"),
        };

        for (const Mode mode : { Mode::Tproxy, Mode::Redirect }) {
            const QList<Command> commands = CaptureRules::iptablesUninstall(mode, options);
            QVERIFY(!commands.isEmpty());
            for (const Command &command : commands) {
                QVERIFY2(command.ignoreFailure,
                         "iptables 卸载的所有删除/清理命令都必须容忍不存在");
                QVERIFY2(!command.argv.contains(QStringLiteral("-A")),
                         "卸载不得添加任何新规则");
            }
            for (const QString &chain : ownChains) {
                bool flushed = false;
                bool deleted = false;
                for (const Command &command : commands) {
                    if (command.argv.contains(QStringLiteral("-F"))
                        && command.argv.contains(chain)) {
                        flushed = true;
                    }
                    if (command.argv.contains(QStringLiteral("-X"))
                        && command.argv.contains(chain)) {
                        deleted = true;
                    }
                }
                QVERIFY2(flushed, qPrintable(QStringLiteral("卸载缺少 -F %1").arg(chain)));
                QVERIFY2(deleted, qPrintable(QStringLiteral("卸载缺少 -X %1").arg(chain)));
            }

            // Jump deletion covers every owned jump (IPv4 and IPv6).
            const QList<QStringList> expectedJumps = {
                withPrefix(iptPrefix(QStringLiteral("mangle")),
                           { QStringLiteral("-D"), QStringLiteral("PREROUTING"),
                             QStringLiteral("-p"), QStringLiteral("tcp"),
                             QStringLiteral("-j"), QStringLiteral("XRAYA_TPROXY") }),
                withPrefix(iptPrefix(QStringLiteral("mangle")),
                           { QStringLiteral("-D"), QStringLiteral("PREROUTING"),
                             QStringLiteral("-p"), QStringLiteral("udp"),
                             QStringLiteral("-j"), QStringLiteral("XRAYA_TPROXY") }),
                withPrefix(ip6tPrefix(QStringLiteral("mangle")),
                           { QStringLiteral("-D"), QStringLiteral("PREROUTING"),
                             QStringLiteral("-p"), QStringLiteral("tcp"),
                             QStringLiteral("-j"), QStringLiteral("XRAYA_TPROXY") }),
                withPrefix(iptPrefix(QStringLiteral("mangle")),
                           { QStringLiteral("-D"), QStringLiteral("OUTPUT"),
                             QStringLiteral("-p"), QStringLiteral("tcp"),
                             QStringLiteral("-j"), QStringLiteral("XRAYA_TPROXY_OUT") }),
                withPrefix(iptPrefix(QStringLiteral("nat")),
                           { QStringLiteral("-D"), QStringLiteral("PREROUTING"),
                             QStringLiteral("-p"), QStringLiteral("tcp"),
                             QStringLiteral("-j"), QStringLiteral("XRAYA_REDIRECT") }),
                withPrefix(iptPrefix(QStringLiteral("nat")),
                           { QStringLiteral("-D"), QStringLiteral("OUTPUT"),
                             QStringLiteral("-p"), QStringLiteral("tcp"),
                             QStringLiteral("-j"), QStringLiteral("XRAYA_REDIRECT") }),
                withPrefix(ip6tPrefix(QStringLiteral("nat")),
                           { QStringLiteral("-D"), QStringLiteral("OUTPUT"),
                             QStringLiteral("-p"), QStringLiteral("tcp"),
                             QStringLiteral("-j"), QStringLiteral("XRAYA_REDIRECT") }),
                withPrefix(iptPrefix(QStringLiteral("filter")),
                           { QStringLiteral("-D"), QStringLiteral("OUTPUT"),
                             QStringLiteral("-j"), QStringLiteral("XRAYA_REJECT") }),
                withPrefix(ip6tPrefix(QStringLiteral("filter")),
                           { QStringLiteral("-D"), QStringLiteral("OUTPUT"),
                             QStringLiteral("-j"), QStringLiteral("XRAYA_REJECT6") }),
            };
            for (const QStringList &jump : expectedJumps) {
                QVERIFY2(hasCommand(commands, jump, true),
                         qPrintable(QStringLiteral("卸载缺少跳转删除：%1")
                                        .arg(jump.join(QLatin1Char(' ')))));
            }
        }

        // Without an explicit backend (Auto/None), cleanup attempts both backends.
        const QList<Command> fallback =
            CaptureRules::uninstall(Mode::Tproxy, options, Backend::Auto);
        QVERIFY(hasArgvContaining(fallback, [](const QStringList &argv) {
            return argv.first() == QLatin1String("nft")
                   && argv.contains(QStringLiteral("destroy"));
        }));
        QVERIFY(hasArgvContaining(fallback, [](const QStringList &argv) {
            return argv.first() == QLatin1String("iptables")
                   && argv.contains(QStringLiteral("-F"))
                   && argv.contains(QStringLiteral("XRAYA_TPROXY"));
        }));
        QVERIFY(fallback.size() > 4);
    }

    void noShellConcatenationOrForeignChains()
    {
        const CaptureMode::Options options = makeOptions();
        const QStringList ownChains = {
            QStringLiteral("XRAYA_TPROXY"), QStringLiteral("XRAYA_TPROXY_OUT"),
            QStringLiteral("XRAYA_REDIRECT"), QStringLiteral("XRAYA_REJECT"),
            QStringLiteral("XRAYA_REJECT6"),
        };
        const QStringList allowedTools = {
            QStringLiteral("iptables"), QStringLiteral("ip6tables"),
            QStringLiteral("nft"), QStringLiteral("ip"),
        };

        QList<Command> all;
        for (const Mode mode : { Mode::Tproxy, Mode::Redirect }) {
            for (const Backend backend :
                 { Backend::Nftables, Backend::Iptables, Backend::Auto }) {
                all += CaptureRules::install(mode, options, backend);
                all += CaptureRules::uninstall(mode, options, backend);
            }
            all += CaptureRules::nftInstall(mode, options);
            all += CaptureRules::nftUninstall(mode, options);
            all += CaptureRules::iptablesInstall(mode, options);
            all += CaptureRules::iptablesUninstall(mode, options);
        }
        all += CaptureRules::policyRoutingInstall(options);
        all += CaptureRules::policyRoutingUninstall(options);
        QVERIFY(!all.isEmpty());

        for (const Command &command : all) {
            QVERIFY(!command.argv.isEmpty());
            const QString tool = command.argv.first();
            QVERIFY2(allowedTools.contains(tool),
                     qPrintable(QStringLiteral("出现未授权可执行文件：%1").arg(tool)));
            for (const QString &arg : command.argv) {
                QVERIFY2(!arg.isEmpty(), "argv 中不得有空参");
                QVERIFY2(!arg.contains(QLatin1Char(' ')),
                         qPrintable(QStringLiteral("argv 元素含空格（疑似 shell 拼接）：%1")
                                        .arg(arg)));
                for (const QChar forbidden :
                     { QLatin1Char(';'), QLatin1Char('|'), QLatin1Char('&'),
                       QLatin1Char('`'), QLatin1Char('$'), QLatin1Char('\n'),
                       QLatin1Char('\r') }) {
                    QVERIFY2(!arg.contains(forbidden),
                             qPrintable(QStringLiteral("argv 元素含 shell 元字符 %1：%2")
                                            .arg(forbidden).arg(arg)));
                }
                QVERIFY2(!arg.contains(QStringLiteral("iptables-restore")),
                         "禁止使用 iptables-restore（会清空用户既有规则）");
            }

            if (tool != QLatin1String("iptables") && tool != QLatin1String("ip6tables"))
                continue;
            for (int i = 0; i + 1 < command.argv.size(); ++i) {
                const QString &flag = command.argv.at(i);
                if (flag == QLatin1String("-N") || flag == QLatin1String("-F")
                    || flag == QLatin1String("-X")) {
                    const QString chain = command.argv.at(i + 1);
                    QVERIFY2(ownChains.contains(chain),
                             qPrintable(QStringLiteral("%1 不得作用于非自有链 %2")
                                            .arg(flag, chain)));
                }
                if (flag == QLatin1String("-A")) {
                    const QString chain = command.argv.at(i + 1);
                    if (chain == QLatin1String("PREROUTING")
                        || chain == QLatin1String("OUTPUT")) {
                        const int jumpIndex = command.argv.indexOf(QStringLiteral("-j"));
                        QVERIFY2(jumpIndex >= 0 && jumpIndex + 1 < command.argv.size(),
                                 "跳转到内置链的规则必须带 -j 自有链");
                        QVERIFY2(ownChains.contains(command.argv.at(jumpIndex + 1)),
                                 qPrintable(QStringLiteral("内置链 %1 只允许跳转到自有链，实际 %2")
                                                .arg(chain, command.argv.at(jumpIndex + 1))));
                    } else {
                        QVERIFY2(ownChains.contains(chain),
                                 qPrintable(QStringLiteral("-A 只能写自有链 %1").arg(chain)));
                    }
                }
            }
        }
    }
};

class CaptureOptionsValidationTest : public QObject
{
    Q_OBJECT

private slots:
    void cidrValidRejectsInjectionAndMalformed()
    {
        for (const QString &valid :
             { QStringLiteral("10.0.0.0/8"), QStringLiteral("0.0.0.0/0"),
               QStringLiteral("255.255.255.255"), QStringLiteral("192.168.1.1"),
               QStringLiteral("::/0"), QStringLiteral("2001:db8::/32"),
               QStringLiteral("::1/128"), QStringLiteral("fe80::/10") }) {
            QVERIFY2(CaptureRules::cidrValid(valid),
                     qPrintable(QStringLiteral("合法 CIDR 被拒绝：%1").arg(valid)));
        }

        const QStringList invalid = {
            QString(),
            QStringLiteral("   "),
            QStringLiteral("10.0.0.0/8; rm -rf /"),
            QStringLiteral("10.0.0.0 /8"),
            QStringLiteral("1.2.3.4/-5"),
            QStringLiteral("1.2.3.4/33"),
            QStringLiteral("1.2.3.4/24/8"),
            QStringLiteral("::::"),
            QStringLiteral("::1/129"),
            QStringLiteral("1.2.3"),
            QStringLiteral("256.1.1.1/24"),
            QStringLiteral("1.2.3.4/abc"),
            QStringLiteral("10.0.0.0/8\nmeta mark set 0"),
            QStringLiteral("10.0.0.0/8`id`"),
            QString(65, QLatin1Char('1')),
        };
        for (const QString &cidr : invalid) {
            QVERIFY2(!CaptureRules::cidrValid(cidr),
                     qPrintable(QStringLiteral("非法 CIDR 被接受：%1").arg(cidr)));
        }
    }

    void validateOptionsRejectsMaliciousInterfaces()
    {
        const CaptureMode::Options base = validOptions();
        QString message;

        const QStringList badDevices = {
            QStringLiteral("xraya-tun;rm -rf /"),
            QStringLiteral("eth 0"),
            QStringLiteral("xraya\ntun"),
            QStringLiteral("abcdefghijklmnop"),
            QStringLiteral("."),
            QStringLiteral(".."),
            QStringLiteral("xraya-tun@"),
            QStringLiteral("a/b"),
            QString(),
        };
        for (const QString &device : badDevices) {
            CaptureMode::Options o = base;
            o.tunDevice = device;
            QCOMPARE(CaptureMode::validateOptions(Mode::Tun, o, &message),
                     CaptureMode::ErrorCode::InvalidOptions);
            QVERIFY(!message.isEmpty());
            QVERIFY2(!CaptureMode::tunDeviceNameValid(device),
                     qPrintable(QStringLiteral("tunDeviceNameValid 接受了非法接口名：%1")
                                    .arg(device)));
        }
        QVERIFY(CaptureMode::tunDeviceNameValid(QStringLiteral("xraya-tun")));
        QVERIFY(CaptureMode::tunDeviceNameValid(QStringLiteral("eth0")));
        QVERIFY(CaptureMode::tunDeviceNameValid(QStringLiteral("abcdefghijklmno")));
        QVERIFY(!CaptureMode::tunDeviceNameValid(QStringLiteral("abcdefghijklmnop")));

        const QStringList badInterfaces = {
            QStringLiteral("xraya-tun;rm -rf /"),
            QStringLiteral("eth 0"),
            QStringLiteral("xraya\ntun"),
            QStringLiteral("abcdefghijklmnop"),
        };
        for (const QString &iface : badInterfaces) {
            CaptureMode::Options o = base;
            o.tunOutboundsInterface = iface;
            QCOMPARE(CaptureMode::validateOptions(Mode::Tun, o, &message),
                     CaptureMode::ErrorCode::InvalidOptions);
            QVERIFY(!message.isEmpty());
        }
        {
            CaptureMode::Options o = base;
            o.tunOutboundsInterface = QStringLiteral("eth0");
            QCOMPARE(CaptureMode::validateOptions(Mode::Tun, o, &message),
                     CaptureMode::ErrorCode::None);
        }
    }

    void validateOptionsRejectsBadPortsAndMarks()
    {
        QString message;
        const CaptureMode::Options base = validOptions();
        for (const Mode mode : { Mode::Tproxy, Mode::Redirect }) {
            for (const int port : { -1, 65536 }) {
                CaptureMode::Options o = base;
                o.capturePort = port;
                QCOMPARE(CaptureMode::validateOptions(mode, o, &message),
                         CaptureMode::ErrorCode::InvalidPort);
                QVERIFY(!message.isEmpty());
            }
            for (const int port : { 10808, 10809, 10085 }) {
                CaptureMode::Options o = base;
                o.capturePort = port;
                QCOMPARE(CaptureMode::validateOptions(mode, o, &message),
                         CaptureMode::ErrorCode::PortConflict);
                QVERIFY(!message.isEmpty());
            }
            for (const int mark : { 0, -1, CaptureMode::kDefaultTproxyMark }) {
                CaptureMode::Options o = base;
                o.mark = mark;
                QCOMPARE(CaptureMode::validateOptions(mode, o, &message),
                         CaptureMode::ErrorCode::InvalidOptions);
            }
            {
                CaptureMode::Options o = base;
                o.tproxyMark = 0;
                QCOMPARE(CaptureMode::validateOptions(mode, o, &message),
                         CaptureMode::ErrorCode::InvalidOptions);
            }
            {
                CaptureMode::Options o = base;
                o.mark = 0x20000;
                o.tproxyMark = 0x20000;
                QCOMPARE(CaptureMode::validateOptions(mode, o, &message),
                         CaptureMode::ErrorCode::InvalidOptions);
            }
            for (const int table : { 0, 253, 254, 255, -1 }) {
                CaptureMode::Options o = base;
                o.routeTable = table;
                QCOMPARE(CaptureMode::validateOptions(mode, o, &message),
                         CaptureMode::ErrorCode::InvalidOptions);
            }
        }
        for (const int badPort : { 0, 65536 }) {
            CaptureMode::Options o = base;
            o.socksPort = badPort;
            QCOMPARE(CaptureMode::validateOptions(Mode::Tproxy, o, &message),
                     CaptureMode::ErrorCode::InvalidPort);
        }
        {
            CaptureMode::Options o = base;
            o.httpPort = 0;
            QCOMPARE(CaptureMode::validateOptions(Mode::Tproxy, o, &message),
                     CaptureMode::ErrorCode::InvalidPort);
        }
        {
            CaptureMode::Options o = base;
            o.apiPort = 70000;
            QCOMPARE(CaptureMode::validateOptions(Mode::Tproxy, o, &message),
                     CaptureMode::ErrorCode::InvalidPort);
        }
        {
            CaptureMode::Options o = base;
            o.backend = Backend::None;
            QCOMPARE(CaptureMode::validateOptions(Mode::Tproxy, o, &message),
                     CaptureMode::ErrorCode::InvalidOptions);
        }
    }

    void validateOptionsRejectsBadTunParametersAndPaths()
    {
        QString message;
        const CaptureMode::Options base = validOptions();

        for (const QString &badDevice :
             { QStringLiteral("xraya-tun;rm -rf /"), QStringLiteral("eth 0"),
               QStringLiteral("xraya\ntun"), QStringLiteral("abcdefghijklmnop"),
               QStringLiteral("."), QStringLiteral(".."), QStringLiteral("a/b"),
               QStringLiteral("xraya-tun@"), QString() }) {
            CaptureMode::Options o = base;
            o.tunDevice = badDevice;
            QVERIFY2(!CaptureMode::tunDeviceNameValid(badDevice),
                     qPrintable(QStringLiteral("非法接口名被 tunDeviceNameValid 接受：%1")
                                    .arg(badDevice)));
            QCOMPARE(CaptureMode::validateOptions(Mode::Tun, o, &message),
                     CaptureMode::ErrorCode::InvalidOptions);
            QVERIFY(!message.isEmpty());
        }
        QVERIFY(CaptureMode::tunDeviceNameValid(QStringLiteral("xraya-tun")));
        QVERIFY(CaptureMode::tunDeviceNameValid(QStringLiteral("eth0")));
        QVERIFY(CaptureMode::tunDeviceNameValid(QStringLiteral("abcdefghijklmno")));

        for (const QString &badInterface :
             { QStringLiteral("xraya-tun;rm -rf /"), QStringLiteral("eth 0"),
               QStringLiteral("xraya\ntun"), QStringLiteral("abcdefghijklmnop") }) {
            CaptureMode::Options o = base;
            o.tunOutboundsInterface = badInterface;
            QCOMPARE(CaptureMode::validateOptions(Mode::Tun, o, &message),
                     CaptureMode::ErrorCode::InvalidOptions);
        }
        {
            CaptureMode::Options o = base;
            o.tunOutboundsInterface = QStringLiteral("eth0");
            QCOMPARE(CaptureMode::validateOptions(Mode::Tun, o, &message),
                     CaptureMode::ErrorCode::None);
        }

        for (const int mtu : { 575, 9001 }) {
            CaptureMode::Options o = base;
            o.tunMtu = mtu;
            QCOMPARE(CaptureMode::validateOptions(Mode::Tun, o, &message),
                     CaptureMode::ErrorCode::InvalidOptions);
        }
        for (const int mtu : { 576, 9000 }) {
            CaptureMode::Options o = base;
            o.tunMtu = mtu;
            QCOMPARE(CaptureMode::validateOptions(Mode::Tun, o, &message),
                     CaptureMode::ErrorCode::None);
        }
        for (const QString &badGateway :
             { QStringLiteral("not-a-cidr"), QStringLiteral("198.18.0.1/33"),
               QStringLiteral("198.18.0.1;rm -rf /"), QString() }) {
            CaptureMode::Options o = base;
            o.tunGateway = badGateway;
            QCOMPARE(CaptureMode::validateOptions(Mode::Tun, o, &message),
                     CaptureMode::ErrorCode::InvalidOptions);
        }
        {
            CaptureMode::Options o = base;
            o.tunAutoSystemRoutingTable.clear();
            QCOMPARE(CaptureMode::validateOptions(Mode::Tun, o, &message),
                     CaptureMode::ErrorCode::InvalidOptions);
        }
        {
            CaptureMode::Options o = base;
            o.tunAutoSystemRoutingTable = { QStringLiteral("0.0.0.0/0"),
                                            QStringLiteral("bad;route") };
            QCOMPARE(CaptureMode::validateOptions(Mode::Tun, o, &message),
                     CaptureMode::ErrorCode::InvalidOptions);
        }

        for (const QString &badCidr :
             { QStringLiteral("1.2.3.4/32;rm -rf /"), QStringLiteral("1.2.3.4 /24"),
               QStringLiteral("::::"), QStringLiteral("1.2.3.4/-5"),
               QString(65, QLatin1Char('1')) }) {
            CaptureMode::Options o = base;
            o.excludeCidrs = { badCidr };
            QCOMPARE(CaptureMode::validateOptions(Mode::Tproxy, o, &message),
                     CaptureMode::ErrorCode::InvalidOptions);
        }

        for (const Mode mode : { Mode::Tun, Mode::Tproxy, Mode::Redirect }) {
            for (const QString &badPath :
                 { QString(), QStringLiteral("xray"), QStringLiteral("/tmp/xray"),
                   QStringLiteral("/usr/bin/../bin/xray"),
                   QStringLiteral("/usr/bin-evil/xray") }) {
                CaptureMode::Options o = base;
                o.xrayPath = badPath;
                QCOMPARE(CaptureMode::validateOptions(mode, o, &message),
                         CaptureMode::ErrorCode::InvalidOptions);
            }
        }
    }

    void validateOptionsAcceptsValidOptionsAndRejectsBadMode()
    {
        QString message;
        const CaptureMode::Options base = validOptions();
        for (const Mode mode :
             { Mode::LocalOnly, Mode::SystemProxy, Mode::Tun, Mode::Tproxy, Mode::Redirect }) {
            QCOMPARE(CaptureMode::validateOptions(mode, base, &message),
                     CaptureMode::ErrorCode::None);
            QVERIFY(message.isEmpty());
        }
        QCOMPARE(CaptureMode::validateOptions(-1, base, &message),
                 CaptureMode::ErrorCode::InvalidMode);
        QVERIFY(!message.isEmpty());
        QCOMPARE(CaptureMode::validateOptions(5, base, &message),
                 CaptureMode::ErrorCode::InvalidMode);

        CaptureMode::Options valid = base;
        valid.tunMtu = 1400;
        valid.tunGateway = QStringLiteral("198.18.0.1/15");
        valid.tunAutoSystemRoutingTable = { QStringLiteral("0.0.0.0/0"),
                                            QStringLiteral("::/0") };
        valid.excludeCidrs = { QStringLiteral("203.0.113.0/24"),
                               QStringLiteral("2001:db8::/32") };
        valid.routeTable = 252;
        QCOMPARE(CaptureMode::validateOptions(Mode::Tun, valid, &message),
                 CaptureMode::ErrorCode::None);
        valid.routeTable = 256;
        QCOMPARE(CaptureMode::validateOptions(Mode::Tproxy, valid, &message),
                 CaptureMode::ErrorCode::None);
    }
};

XRAYA_REGISTER_TEST(CaptureRulesTest)
XRAYA_REGISTER_TEST(CaptureOptionsValidationTest)

#include "test_capture_rules.moc"
