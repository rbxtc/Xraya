#include "CaptureRules.h"

#include <QHostAddress>

#include <algorithm>

namespace {

// §4.3 exclusion set. Order is fixed so tests compare entries and the iptables variant stays aligned.
const QStringList kReserved4 = {
    QStringLiteral("0.0.0.0/8"),    QStringLiteral("10.0.0.0/8"),
    QStringLiteral("100.64.0.0/10"), QStringLiteral("127.0.0.0/8"),
    QStringLiteral("169.254.0.0/16"), QStringLiteral("172.16.0.0/12"),
    QStringLiteral("192.168.0.0/16"), QStringLiteral("224.0.0.0/4"),
    QStringLiteral("240.0.0.0/4"),
};

const QStringList kReserved6 = {
    QStringLiteral("::1/128"),   QStringLiteral("fc00::/7"),
    QStringLiteral("fe80::/10"), QStringLiteral("ff00::/8"),
};

bool isIpv6Cidr(const QString &cidr)
{
    const int slash = cidr.indexOf(QLatin1Char('/'));
    const QString address = slash < 0 ? cidr : cidr.left(slash);
    return address.contains(QLatin1Char(':'));
}

QString joinList(const QStringList &values, const QString &separator)
{
    return values.join(separator);
}

// nft set element list: `elements = { a, b, c }`; omit the line when the set is empty.
QString nftElementsLine(const QStringList &elements, const QString &indent)
{
    if (elements.isEmpty())
        return QString();
    return QStringLiteral("%1elements = { %2 }\n").arg(indent, joinList(elements,
                                                                       QStringLiteral(", ")));
}

QString nftSetHeader(const QString &name, const QString &type, bool interval,
                     const QStringList &elements)
{
    QString out;
    out += QStringLiteral("    set %1 {\n").arg(name);
    out += QStringLiteral("        type %1\n").arg(type);
    if (interval)
        out += QStringLiteral("        flags interval\n");
    out += nftElementsLine(elements, QStringLiteral("        "));
    out += QStringLiteral("    }\n\n");
    return out;
}

} // namespace

namespace CaptureRules {

QStringList reserved4Cidrs()
{
    return kReserved4;
}

QStringList reserved6Cidrs()
{
    return kReserved6;
}

QStringList localPorts(const CaptureMode::Options &options)
{
    QList<int> ports = {options.socksPort, options.httpPort, options.apiPort,
                        CaptureMode::effectiveCapturePort(options)};
    // Keep only valid ports (capturePort may fall back to 0 when out of range; filter it out).
    QList<int> valid;
    for (const int port : ports) {
        if (port >= 1 && port <= CaptureMode::kMaxPortValue && !valid.contains(port))
            valid.append(port);
    }
    std::sort(valid.begin(), valid.end());
    QStringList out;
    out.reserve(valid.size());
    for (const int port : valid)
        out << QString::number(port);
    return out;
}

bool cidrValid(const QString &cidr)
{
    const QString value = cidr.trimmed();
    if (value.isEmpty() || value.size() > 64)
        return false;
    // Allow only address characters and slashes; reject injections such as "; rm -rf /" (§2.9).
    for (const QChar c : value) {
        const bool ok = (c >= QLatin1Char('0') && c <= QLatin1Char('9'))
                        || (c >= QLatin1Char('a') && c <= QLatin1Char('f'))
                        || (c >= QLatin1Char('A') && c <= QLatin1Char('F'))
                        || c == QLatin1Char(':') || c == QLatin1Char('.') || c == QLatin1Char('/');
        if (!ok)
            return false;
    }
    const int slash = value.indexOf(QLatin1Char('/'));
    if (value.indexOf(QLatin1Char('/'), slash + 1) >= 0)
        return false;
    const QString address = slash < 0 ? value : value.left(slash);
    if (address.isEmpty())
        return false;

    const bool v6 = address.contains(QLatin1Char(':'));
    int prefix = -1;
    if (slash >= 0) {
        bool ok = false;
        prefix = value.mid(slash + 1).toInt(&ok);
        if (!ok)
            return false;
    }
    if (v6) {
        if (prefix > 128)
            return false;
        // Use QHostAddress for real syntax validation (rejects pseudo-addresses such as "::::").
        const QHostAddress parsed{QString(address)};
        if (parsed.isNull() || parsed.protocol() != QAbstractSocket::IPv6Protocol)
            return false;
        return true;
    }

    if (prefix > 32)
        return false;
    const QStringList octets = address.split(QLatin1Char('.'));
    if (octets.size() != 4)
        return false;
    for (const QString &octet : octets) {
        if (octet.isEmpty() || octet.size() > 3)
            return false;
        bool ok = false;
        const int number = octet.toInt(&ok);
        if (!ok || number < 0 || number > 255)
            return false;
    }
    return true;
}

QStringList proxyCidrs4(const CaptureMode::Options &options)
{
    QStringList out;
    for (const QString &raw : options.excludeCidrs) {
        const QString cidr = raw.trimmed();
        if (cidr.isEmpty() || !cidrValid(cidr) || isIpv6Cidr(cidr))
            continue;
        if (!out.contains(cidr))
            out << cidr;
    }
    return out;
}

QStringList proxyCidrs6(const CaptureMode::Options &options)
{
    QStringList out;
    for (const QString &raw : options.excludeCidrs) {
        const QString cidr = raw.trimmed();
        if (cidr.isEmpty() || !cidrValid(cidr) || !isIpv6Cidr(cidr))
            continue;
        if (!out.contains(cidr))
            out << cidr;
    }
    return out;
}

CaptureMode::Command command(const QStringList &argv, bool ignoreFailure)
{
    CaptureMode::Command cmd;
    cmd.argv = argv;
    cmd.ignoreFailure = ignoreFailure;
    return cmd;
}

QString markHex(int mark)
{
    return QStringLiteral("0x%1").arg(static_cast<quint32>(mark), 0, 16);
}

QString markMask(int mark)
{
    return QStringLiteral("%1/0xffffffff").arg(markHex(mark));
}

QString nftRuleset(CaptureMode::Mode mode, const CaptureMode::Options &options)
{
    const bool tproxy = mode == CaptureMode::Tproxy;
    const bool redirect = mode == CaptureMode::Redirect;
    if (!tproxy && !redirect)
        return QString();   // TUN / LocalOnly / SystemProxy: no external rules (§3.2)

    const QString mark = markHex(options.mark);
    const QString tproxyMark = markHex(options.tproxyMark);
    const int capturePort = CaptureMode::effectiveCapturePort(options);
    const QStringList ports = localPorts(options);
    const QStringList proxy4 = proxyCidrs4(options);
    const QStringList proxy6 = proxyCidrs6(options);

    QString out;
    out += QStringLiteral("destroy table inet %1\n")
               .arg(QString::fromLatin1(CaptureMode::kNftTable));
    out += QStringLiteral("table inet %1 {\n").arg(QString::fromLatin1(CaptureMode::kNftTable));
    out += nftSetHeader(QStringLiteral("reserved4"), QStringLiteral("ipv4_addr"), true,
                        kReserved4);
    out += nftSetHeader(QStringLiteral("reserved6"), QStringLiteral("ipv6_addr"), true,
                        kReserved6);
    out += nftSetHeader(QStringLiteral("local_ports"), QStringLiteral("inet_service"), false,
                        ports);
    out += nftSetHeader(QStringLiteral("proxy_addrs"), QStringLiteral("ipv4_addr"), true, proxy4);
    // The contract template defines only v4 proxy_addrs; v6 proxy addresses are an equivalent §4.3 requirement,
    // so add a second set only when the caller provides a v6 CIDR; default output matches the contract text.
    if (!proxy6.isEmpty()) {
        out += nftSetHeader(QStringLiteral("proxy_addrs6"), QStringLiteral("ipv6_addr"), true,
                            proxy6);
    }

    // Exclusions (both chains must keep exactly the same order; §4.5 hard constraint).
    QStringList excludeRules;
    excludeRules << QStringLiteral("meta mark %1 return").arg(mark);
    excludeRules << QStringLiteral("ip daddr @reserved4 return");
    excludeRules << QStringLiteral("ip6 daddr @reserved6 return");
    if (!proxy4.isEmpty() || !proxy6.isEmpty()) {
        excludeRules << QStringLiteral("ip daddr @proxy_addrs return");
        if (!proxy6.isEmpty())
            excludeRules << QStringLiteral("ip6 daddr @proxy_addrs6 return");
    }

    if (tproxy) {
        out += QStringLiteral("    chain prerouting {\n");
        out += QStringLiteral("        type filter hook prerouting priority mangle; "
                              "policy accept;\n");
        for (const QString &rule : excludeRules)
            out += QStringLiteral("        %1\n").arg(rule);
        out += QStringLiteral("        meta l4proto { tcp, udp } th dport @local_ports return\n");
        out += QStringLiteral("        ip protocol tcp meta mark set %1 tproxy ip to :%2 accept\n")
                   .arg(tproxyMark)
                   .arg(capturePort);
        out += QStringLiteral("        ip6 nexthdr tcp meta mark set %1 tproxy ip6 to :%2 accept\n")
                   .arg(tproxyMark)
                   .arg(capturePort);
        out += QStringLiteral("        ip protocol udp meta mark set %1 tproxy ip to :%2 accept\n")
                   .arg(tproxyMark)
                   .arg(capturePort);
        out += QStringLiteral("        ip6 nexthdr udp meta mark set %1 tproxy ip6 to :%2 accept\n")
                   .arg(tproxyMark)
                   .arg(capturePort);
        out += QStringLiteral("    }\n\n");

        out += QStringLiteral("    chain output {\n");
        out += QStringLiteral("        type route hook output priority mangle; policy accept;\n");
        for (const QString &rule : excludeRules)
            out += QStringLiteral("        %1\n").arg(rule);
        out += QStringLiteral("        meta l4proto { tcp, udp } th dport @local_ports return\n");
        out += QStringLiteral("        meta l4proto { tcp, udp } meta mark set %1\n").arg(tproxyMark);
        out += QStringLiteral("    }\n");
        out += QStringLiteral("}\n");
        return out;
    }

    // ---- REDIRECT (§5.3): nat redirect plus fail-closed UDP handling ----
    out += QStringLiteral("    chain prerouting {\n");
    out += QStringLiteral("        type nat hook prerouting priority dstnat; policy accept;\n");
    for (const QString &rule : excludeRules)
        out += QStringLiteral("        %1\n").arg(rule);
    out += QStringLiteral("        tcp dport @local_ports return\n");
    out += QStringLiteral("        meta l4proto tcp redirect to :%1\n").arg(capturePort);
    out += QStringLiteral("    }\n\n");

    out += QStringLiteral("    chain output {\n");
    out += QStringLiteral("        type nat hook output priority dstnat; policy accept;\n");
    for (const QString &rule : excludeRules)
        out += QStringLiteral("        %1\n").arg(rule);
    out += QStringLiteral("        tcp dport @local_ports return\n");
    out += QStringLiteral("        meta l4proto tcp redirect to :%1\n").arg(capturePort);
    out += QStringLiteral("    }\n\n");

    // UDP reject chain: allow rules keep the same order as prerouting/output (§4.5 / §5.3 hard constraint),
    // then reject IPv6 UDP, UDP/53, UDP/443 (optional), and UDP/853 in order.
    QStringList rejectRules;
    rejectRules << QStringLiteral("ip daddr @reserved4 return");
    rejectRules << QStringLiteral("ip6 daddr @reserved6 return");
    if (!proxy4.isEmpty() || !proxy6.isEmpty()) {
        rejectRules << QStringLiteral("ip daddr @proxy_addrs return");
        if (!proxy6.isEmpty())
            rejectRules << QStringLiteral("ip6 daddr @proxy_addrs6 return");
    }
    rejectRules << QStringLiteral("udp dport @local_ports return");
    rejectRules << QStringLiteral("meta nfproto ipv6 meta l4proto udp reject with icmpv6 "
                                  "type port-unreachable");
    rejectRules << QStringLiteral("meta l4proto udp udp dport 53 reject with icmp type "
                                  "port-unreachable");
    if (options.redirectRejectQuic) {
        rejectRules << QStringLiteral("meta l4proto udp udp dport 443 reject with icmp type "
                                      "port-unreachable");
    }
    rejectRules << QStringLiteral("meta l4proto udp udp dport 853 reject with icmp type "
                                  "port-unreachable");
    if (options.redirectRejectAllUdp) {
        rejectRules << QStringLiteral("meta l4proto udp reject with icmp type port-unreachable");
    }

    out += QStringLiteral("    chain reject_udp {\n");
    out += QStringLiteral("        type filter hook prerouting priority filter; policy accept;\n");
    for (const QString &rule : rejectRules)
        out += QStringLiteral("        %1\n").arg(rule);
    out += QStringLiteral("    }\n\n");

    out += QStringLiteral("    chain reject_udp_out {\n");
    out += QStringLiteral("        type filter hook output priority filter; policy accept;\n");
    out += QStringLiteral("        meta mark %1 return\n").arg(mark);
    for (const QString &rule : rejectRules)
        out += QStringLiteral("        %1\n").arg(rule);
    out += QStringLiteral("    }\n");
    out += QStringLiteral("}\n");
    return out;
}

QList<CaptureMode::Command> nftInstall(CaptureMode::Mode mode,
                                       const CaptureMode::Options &options)
{
    const QString text = nftRuleset(mode, options);
    if (text.isEmpty())
        return {};
    const QString path = QString::fromLatin1(kRulesetPath);
    // [0] precheck (nft -c writes nothing), [1] single-transaction apply (the text includes destroy table).
    return {
        command({QStringLiteral("nft"), QStringLiteral("-c"), QStringLiteral("-f"), path}),
        command({QStringLiteral("nft"), QStringLiteral("-f"), path}),
    };
}

QList<CaptureMode::Command> nftUninstall(CaptureMode::Mode mode,
                                         const CaptureMode::Options &options)
{
    Q_UNUSED(options)
    if (mode != CaptureMode::Tproxy && mode != CaptureMode::Redirect)
        return {};
    // destroy and delete affect only our table; repeated execution fails, so tolerate absence.
    return {
        command({QStringLiteral("nft"), QStringLiteral("destroy"),
                 QStringLiteral("table"), QStringLiteral("inet"),
                 QString::fromLatin1(CaptureMode::kNftTable)}, true),
    };
}

namespace {

QStringList ipt(const QString &table, const QStringList &rest)
{
    QStringList argv = {QStringLiteral("iptables"), QStringLiteral("-w"), QStringLiteral("5"),
                        QStringLiteral("-t"), table};
    argv << rest;
    return argv;
}

QStringList ip6t(const QString &table, const QStringList &rest)
{
    QStringList argv = {QStringLiteral("ip6tables"), QStringLiteral("-w"), QStringLiteral("5"),
                        QStringLiteral("-t"), table};
    argv << rest;
    return argv;
}

// Create chain + flush (idempotent). -N fails if the chain already exists (tolerated); the following -F must succeed,
// otherwise chain creation itself failed (permission/backend unavailable) and must not be swallowed silently.
void appendCreateAndFlush(QList<CaptureMode::Command> *out, const QStringList &newChain,
                          const QStringList &flushChain)
{
    out->append(command(newChain, true));
    out->append(command(flushChain));
}

// Exclusion rules (§4.3): mark -> reserved4/6 -> proxy_addrs -> own ports.
// family selects iptables or ip6tables; rule text keeps the same order.
void appendExclusions(QList<CaptureMode::Command> *out, const QString &table,
                      const QString &chain, bool v6, const CaptureMode::Options &options,
                      const QStringList &ports, bool includeUdp)
{
    auto add = [&](const QStringList &rest) {
        out->append(command(v6 ? ip6t(table, QStringList{QStringLiteral("-A"), chain} + rest)
                              : ipt(table, QStringList{QStringLiteral("-A"), chain} + rest)));
    };
    add({QStringLiteral("-m"), QStringLiteral("mark"), QStringLiteral("--mark"),
         markMask(options.mark), QStringLiteral("-j"), QStringLiteral("RETURN")});
    const QStringList cidrs = v6 ? proxyCidrs6(options) : proxyCidrs4(options);
    const QStringList reserved = v6 ? kReserved6 : kReserved4;
    for (const QString &cidr : reserved) {
        add({QStringLiteral("-d"), cidr, QStringLiteral("-j"), QStringLiteral("RETURN")});
    }
    for (const QString &cidr : cidrs) {
        add({QStringLiteral("-d"), cidr, QStringLiteral("-j"), QStringLiteral("RETURN")});
    }
    for (const QString &port : ports) {
        add({QStringLiteral("-p"), QStringLiteral("tcp"), QStringLiteral("--dport"), port,
             QStringLiteral("-j"), QStringLiteral("RETURN")});
        if (includeUdp) {
            add({QStringLiteral("-p"), QStringLiteral("udp"), QStringLiteral("--dport"), port,
                 QStringLiteral("-j"), QStringLiteral("RETURN")});
        }
    }
}

} // namespace

QList<CaptureMode::Command> iptablesInstall(CaptureMode::Mode mode,
                                            const CaptureMode::Options &options)
{
    const bool tproxy = mode == CaptureMode::Tproxy;
    const bool redirect = mode == CaptureMode::Redirect;
    if (!tproxy && !redirect)
        return {};

    const int capturePort = CaptureMode::effectiveCapturePort(options);
    const QStringList ports = localPorts(options);
    const QString tproxyChain = QString::fromLatin1(CaptureMode::kIptTproxyChain);
    const QString tproxyOutChain = QString::fromLatin1(CaptureMode::kIptTproxyOutChain);
    const QString redirectChain = QString::fromLatin1(CaptureMode::kIptRedirectChain);

    QList<CaptureMode::Command> out;

    if (tproxy) {
        // 0) Create chain + flush
        appendCreateAndFlush(&out, ipt(QStringLiteral("mangle"),
                                       {QStringLiteral("-N"), tproxyChain}),
                             ipt(QStringLiteral("mangle"),
                                 {QStringLiteral("-F"), tproxyChain}));
        appendCreateAndFlush(&out, ipt(QStringLiteral("mangle"),
                                       {QStringLiteral("-N"), tproxyOutChain}),
                             ipt(QStringLiteral("mangle"),
                                 {QStringLiteral("-F"), tproxyOutChain}));
        appendCreateAndFlush(&out, ip6t(QStringLiteral("mangle"),
                                        {QStringLiteral("-N"), tproxyChain}),
                             ip6t(QStringLiteral("mangle"),
                                  {QStringLiteral("-F"), tproxyChain}));
        appendCreateAndFlush(&out, ip6t(QStringLiteral("mangle"),
                                        {QStringLiteral("-N"), tproxyOutChain}),
                             ip6t(QStringLiteral("mangle"),
                                  {QStringLiteral("-F"), tproxyOutChain}));

        // 1) Detach old jumps (idempotent)
        const QList<QStringList> oldJumps = {
            {QStringLiteral("PREROUTING"), QStringLiteral("-p"), QStringLiteral("tcp"),
             QStringLiteral("-j"), tproxyChain},
            {QStringLiteral("PREROUTING"), QStringLiteral("-p"), QStringLiteral("udp"),
             QStringLiteral("-j"), tproxyChain},
            {QStringLiteral("OUTPUT"), QStringLiteral("-p"), QStringLiteral("tcp"),
             QStringLiteral("-j"), tproxyOutChain},
            {QStringLiteral("OUTPUT"), QStringLiteral("-p"), QStringLiteral("udp"),
             QStringLiteral("-j"), tproxyOutChain},
        };
        for (const QStringList &jump : oldJumps) {
            out.append(command(ipt(QStringLiteral("mangle"),
                                   QStringList{QStringLiteral("-D")} + jump), true));
            out.append(command(ip6t(QStringLiteral("mangle"),
                                    QStringList{QStringLiteral("-D")} + jump), true));
        }

        // 2) Exclusion set
        appendExclusions(&out, QStringLiteral("mangle"), tproxyChain, false, options, ports, true);
        appendExclusions(&out, QStringLiteral("mangle"), tproxyChain, true, options, ports, true);

        // 3) Capture (--tproxy-mark uses the routing mark, which must differ from the allow mark)
        for (const QString &proto : {QStringLiteral("tcp"), QStringLiteral("udp")}) {
            out.append(command(ipt(QStringLiteral("mangle"),
                                   {QStringLiteral("-A"), tproxyChain, QStringLiteral("-p"),
                                    proto, QStringLiteral("-j"), QStringLiteral("TPROXY"),
                                    QStringLiteral("--on-port"),
                                    QString::number(capturePort),
                                    QStringLiteral("--tproxy-mark"),
                                    markMask(options.tproxyMark)})));
            out.append(command(ip6t(QStringLiteral("mangle"),
                                    {QStringLiteral("-A"), tproxyChain, QStringLiteral("-p"),
                                     proto, QStringLiteral("-j"), QStringLiteral("TPROXY"),
                                     QStringLiteral("--on-port"),
                                     QString::number(capturePort),
                                     QStringLiteral("--tproxy-mark"),
                                     markMask(options.tproxyMark)})));
        }

        // 4) Local outbound
        for (const bool v6 : {false, true}) {
            auto add = [&](const QStringList &rest) {
                out.append(command(v6 ? ip6t(QStringLiteral("mangle"),
                                             QStringList{QStringLiteral("-A"), tproxyOutChain}
                                                 + rest)
                                      : ipt(QStringLiteral("mangle"),
                                            QStringList{QStringLiteral("-A"), tproxyOutChain}
                                                + rest)));
            };
            add({QStringLiteral("-m"), QStringLiteral("mark"), QStringLiteral("--mark"),
                 markMask(options.mark), QStringLiteral("-j"), QStringLiteral("RETURN")});
            add({QStringLiteral("-o"), QStringLiteral("lo"), QStringLiteral("-j"),
                 QStringLiteral("RETURN")});
            add({QStringLiteral("-p"), QStringLiteral("tcp"), QStringLiteral("-j"),
                 QStringLiteral("MARK"), QStringLiteral("--set-mark"),
                 markHex(options.tproxyMark)});
            add({QStringLiteral("-p"), QStringLiteral("udp"), QStringLiteral("-j"),
                 QStringLiteral("MARK"), QStringLiteral("--set-mark"),
                 markHex(options.tproxyMark)});
        }

        // 5) Attach chains
        for (const bool v6 : {false, true}) {
            for (const QString &proto : {QStringLiteral("tcp"), QStringLiteral("udp")}) {
                const QStringList prerouting = {QStringLiteral("-A"), QStringLiteral("PREROUTING"),
                                                QStringLiteral("-p"), proto,
                                                QStringLiteral("-j"), tproxyChain};
                const QStringList output = {QStringLiteral("-A"), QStringLiteral("OUTPUT"),
                                            QStringLiteral("-p"), proto,
                                            QStringLiteral("-j"), tproxyOutChain};
                out.append(command(v6 ? ip6t(QStringLiteral("mangle"), prerouting)
                                      : ipt(QStringLiteral("mangle"), prerouting)));
                out.append(command(v6 ? ip6t(QStringLiteral("mangle"), output)
                                      : ipt(QStringLiteral("mangle"), output)));
            }
        }
        return out;
    }

    // ---- REDIRECT (nat + filter reject chain) ----
    appendCreateAndFlush(&out, ipt(QStringLiteral("nat"),
                                   {QStringLiteral("-N"), redirectChain}),
                         ipt(QStringLiteral("nat"), {QStringLiteral("-F"), redirectChain}));
    appendCreateAndFlush(&out, ip6t(QStringLiteral("nat"),
                                    {QStringLiteral("-N"), redirectChain}),
                         ip6t(QStringLiteral("nat"), {QStringLiteral("-F"), redirectChain}));

    for (const bool v6 : {false, true}) {
        for (const QString &hook : {QStringLiteral("PREROUTING"), QStringLiteral("OUTPUT")}) {
            const QStringList jump = {hook, QStringLiteral("-p"), QStringLiteral("tcp"),
                                      QStringLiteral("-j"), redirectChain};
            out.append(command(v6 ? ip6t(QStringLiteral("nat"),
                                         QStringList{QStringLiteral("-D")} + jump)
                                  : ipt(QStringLiteral("nat"),
                                        QStringList{QStringLiteral("-D")} + jump), true));
        }
    }

    appendExclusions(&out, QStringLiteral("nat"), redirectChain, false, options, ports, false);
    appendExclusions(&out, QStringLiteral("nat"), redirectChain, true, options, ports, false);

    for (const bool v6 : {false, true}) {
        const QStringList redirect = {QStringLiteral("-A"), redirectChain, QStringLiteral("-p"),
                                      QStringLiteral("tcp"), QStringLiteral("-j"),
                                      QStringLiteral("REDIRECT"), QStringLiteral("--to-ports"),
                                      QString::number(capturePort)};
        out.append(command(v6 ? ip6t(QStringLiteral("nat"), redirect)
                              : ipt(QStringLiteral("nat"), redirect)));
    }

    for (const bool v6 : {false, true}) {
        for (const QString &hook : {QStringLiteral("PREROUTING"), QStringLiteral("OUTPUT")}) {
            const QStringList jump = {QStringLiteral("-A"), hook, QStringLiteral("-p"),
                                      QStringLiteral("tcp"), QStringLiteral("-j"), redirectChain};
            out.append(command(v6 ? ip6t(QStringLiteral("nat"), jump)
                                  : ipt(QStringLiteral("nat"), jump)));
        }
    }

    // UDP fail-closed (§4.5): allow exclusions first, then reject.
    const QString rejectChain = QString::fromLatin1(CaptureMode::kIptRejectChain);
    const QString reject6Chain = QString::fromLatin1(CaptureMode::kIptReject6Chain);
    appendCreateAndFlush(&out, ipt(QStringLiteral("filter"),
                                   {QStringLiteral("-N"), rejectChain}),
                         ipt(QStringLiteral("filter"), {QStringLiteral("-F"), rejectChain}));
    appendCreateAndFlush(&out, ip6t(QStringLiteral("filter"),
                                    {QStringLiteral("-N"), reject6Chain}),
                         ip6t(QStringLiteral("filter"), {QStringLiteral("-F"), reject6Chain}));

    // Detach old jumps + add new jumps (filter OUTPUT).
    for (const bool v6 : {false, true}) {
        const QStringList jump = {QStringLiteral("-j"),
                                  v6 ? reject6Chain : rejectChain};
        out.append(command(v6 ? ip6t(QStringLiteral("filter"),
                                     QStringList{QStringLiteral("-D"), QStringLiteral("OUTPUT")}
                                         + jump)
                              : ipt(QStringLiteral("filter"),
                                    QStringList{QStringLiteral("-D"), QStringLiteral("OUTPUT")}
                                        + jump), true));
    }

    // XRAYA_REJECT (v4)
    {
        auto add = [&](const QStringList &rest) {
            out.append(command(ipt(QStringLiteral("filter"),
                                   QStringList{QStringLiteral("-A"), rejectChain} + rest)));
        };
        add({QStringLiteral("-m"), QStringLiteral("mark"), QStringLiteral("--mark"),
             markMask(options.mark), QStringLiteral("-j"), QStringLiteral("RETURN")});
        for (const QString &cidr : kReserved4)
            add({QStringLiteral("-d"), cidr, QStringLiteral("-j"), QStringLiteral("RETURN")});
        for (const QString &cidr : proxyCidrs4(options))
            add({QStringLiteral("-d"), cidr, QStringLiteral("-j"), QStringLiteral("RETURN")});
        for (const QString &port : ports) {
            add({QStringLiteral("-p"), QStringLiteral("udp"), QStringLiteral("--dport"), port,
                 QStringLiteral("-j"), QStringLiteral("RETURN")});
        }
        add({QStringLiteral("-p"), QStringLiteral("udp"), QStringLiteral("--dport"),
             QStringLiteral("53"), QStringLiteral("-j"), QStringLiteral("REJECT"),
             QStringLiteral("--reject-with"), QStringLiteral("icmp-port-unreachable")});
        if (options.redirectRejectQuic) {
            add({QStringLiteral("-p"), QStringLiteral("udp"), QStringLiteral("--dport"),
                 QStringLiteral("443"), QStringLiteral("-j"), QStringLiteral("REJECT"),
                 QStringLiteral("--reject-with"), QStringLiteral("icmp-port-unreachable")});
        }
        add({QStringLiteral("-p"), QStringLiteral("udp"), QStringLiteral("--dport"),
             QStringLiteral("853"), QStringLiteral("-j"), QStringLiteral("REJECT"),
             QStringLiteral("--reject-with"), QStringLiteral("icmp-port-unreachable")});
        if (options.redirectRejectAllUdp) {
            add({QStringLiteral("-p"), QStringLiteral("udp"), QStringLiteral("-j"),
                 QStringLiteral("REJECT"), QStringLiteral("--reject-with"),
                 QStringLiteral("icmp-port-unreachable")});
        } else {
            // Catch-all allow: other IPv4 UDP ports go direct (NTP/games/WebRTC availability, §4.5).
            add({QStringLiteral("-p"), QStringLiteral("udp"), QStringLiteral("-j"),
                 QStringLiteral("RETURN")});
        }
    }

    // XRAYA_REJECT6 (v6): reject all IPv6 UDP (exclusion set still allowed).
    {
        auto add = [&](const QStringList &rest) {
            out.append(command(ip6t(QStringLiteral("filter"),
                                    QStringList{QStringLiteral("-A"), reject6Chain} + rest)));
        };
        add({QStringLiteral("-m"), QStringLiteral("mark"), QStringLiteral("--mark"),
             markMask(options.mark), QStringLiteral("-j"), QStringLiteral("RETURN")});
        for (const QString &cidr : kReserved6)
            add({QStringLiteral("-d"), cidr, QStringLiteral("-j"), QStringLiteral("RETURN")});
        for (const QString &cidr : proxyCidrs6(options))
            add({QStringLiteral("-d"), cidr, QStringLiteral("-j"), QStringLiteral("RETURN")});
        for (const QString &port : ports) {
            add({QStringLiteral("-p"), QStringLiteral("udp"), QStringLiteral("--dport"), port,
                 QStringLiteral("-j"), QStringLiteral("RETURN")});
        }
        add({QStringLiteral("-p"), QStringLiteral("udp"), QStringLiteral("-j"),
             QStringLiteral("REJECT"), QStringLiteral("--reject-with"),
             QStringLiteral("icmp6-port-unreachable")});
    }

    for (const bool v6 : {false, true}) {
        const QStringList jump = {QStringLiteral("-A"), QStringLiteral("OUTPUT"),
                                  QStringLiteral("-j"),
                                  v6 ? reject6Chain : rejectChain};
        out.append(command(v6 ? ip6t(QStringLiteral("filter"), jump)
                              : ipt(QStringLiteral("filter"), jump)));
    }

    return out;
}

QList<CaptureMode::Command> iptablesUninstall(CaptureMode::Mode mode,
                                              const CaptureMode::Options &options)
{
    Q_UNUSED(options)
    if (mode != CaptureMode::Tproxy && mode != CaptureMode::Redirect)
        return {};

    const QString tproxyChain = QString::fromLatin1(CaptureMode::kIptTproxyChain);
    const QString tproxyOutChain = QString::fromLatin1(CaptureMode::kIptTproxyOutChain);
    const QString redirectChain = QString::fromLatin1(CaptureMode::kIptRedirectChain);
    const QString rejectChain = QString::fromLatin1(CaptureMode::kIptRejectChain);
    const QString reject6Chain = QString::fromLatin1(CaptureMode::kIptReject6Chain);

    // Both modes try to clean all own chains; missing objects are tolerated (§5.4).
    QList<CaptureMode::Command> out;
    const QList<QPair<bool, QStringList>> tproxyJumps = {
        {false, {QStringLiteral("mangle"), QStringLiteral("PREROUTING"), QStringLiteral("-p"),
                 QStringLiteral("tcp"), QStringLiteral("-j"), tproxyChain}},
        {false, {QStringLiteral("mangle"), QStringLiteral("PREROUTING"), QStringLiteral("-p"),
                 QStringLiteral("udp"), QStringLiteral("-j"), tproxyChain}},
        {false, {QStringLiteral("mangle"), QStringLiteral("OUTPUT"), QStringLiteral("-p"),
                 QStringLiteral("tcp"), QStringLiteral("-j"), tproxyOutChain}},
        {false, {QStringLiteral("mangle"), QStringLiteral("OUTPUT"), QStringLiteral("-p"),
                 QStringLiteral("udp"), QStringLiteral("-j"), tproxyOutChain}},
        {true, {QStringLiteral("mangle"), QStringLiteral("PREROUTING"), QStringLiteral("-p"),
                QStringLiteral("tcp"), QStringLiteral("-j"), tproxyChain}},
        {true, {QStringLiteral("mangle"), QStringLiteral("PREROUTING"), QStringLiteral("-p"),
                QStringLiteral("udp"), QStringLiteral("-j"), tproxyChain}},
        {true, {QStringLiteral("mangle"), QStringLiteral("OUTPUT"), QStringLiteral("-p"),
                QStringLiteral("tcp"), QStringLiteral("-j"), tproxyOutChain}},
        {true, {QStringLiteral("mangle"), QStringLiteral("OUTPUT"), QStringLiteral("-p"),
                QStringLiteral("udp"), QStringLiteral("-j"), tproxyOutChain}},
        {false, {QStringLiteral("nat"), QStringLiteral("PREROUTING"), QStringLiteral("-p"),
                 QStringLiteral("tcp"), QStringLiteral("-j"), redirectChain}},
        {false, {QStringLiteral("nat"), QStringLiteral("OUTPUT"), QStringLiteral("-p"),
                 QStringLiteral("tcp"), QStringLiteral("-j"), redirectChain}},
        {true, {QStringLiteral("nat"), QStringLiteral("PREROUTING"), QStringLiteral("-p"),
                QStringLiteral("tcp"), QStringLiteral("-j"), redirectChain}},
        {true, {QStringLiteral("nat"), QStringLiteral("OUTPUT"), QStringLiteral("-p"),
                QStringLiteral("tcp"), QStringLiteral("-j"), redirectChain}},
        {false, {QStringLiteral("filter"), QStringLiteral("OUTPUT"), QStringLiteral("-j"),
                 rejectChain}},
        {true, {QStringLiteral("filter"), QStringLiteral("OUTPUT"), QStringLiteral("-j"),
                reject6Chain}},
    };
    for (const auto &[v6, spec] : tproxyJumps) {
        const QString table = spec.value(0);
        const QStringList rest = spec.mid(1);
        out.append(command(v6 ? ip6t(table, QStringList{QStringLiteral("-D")} + rest)
                              : ipt(table, QStringList{QStringLiteral("-D")} + rest), true));
    }

    const QList<QPair<bool, QPair<QString, QString>>> chains = {
        {false, {QStringLiteral("mangle"), tproxyChain}},
        {false, {QStringLiteral("mangle"), tproxyOutChain}},
        {true, {QStringLiteral("mangle"), tproxyChain}},
        {true, {QStringLiteral("mangle"), tproxyOutChain}},
        {false, {QStringLiteral("nat"), redirectChain}},
        {true, {QStringLiteral("nat"), redirectChain}},
        {false, {QStringLiteral("filter"), rejectChain}},
        {true, {QStringLiteral("filter"), reject6Chain}},
    };
    for (const auto &[v6, spec] : chains) {
        const QString table = spec.first;
        const QString chain = spec.second;
        out.append(command(v6 ? ip6t(table, {QStringLiteral("-F"), chain})
                              : ipt(table, {QStringLiteral("-F"), chain}), true));
        out.append(command(v6 ? ip6t(table, {QStringLiteral("-X"), chain})
                              : ipt(table, {QStringLiteral("-X"), chain}), true));
    }
    return out;
}

QList<CaptureMode::Command> policyRoutingInstall(const CaptureMode::Options &options)
{
    const QString table = QString::number(options.routeTable);
    return {
        // Idempotent: delete before add (repeated add returns RTNETLINK answers: File exists).
        command({QStringLiteral("ip"), QStringLiteral("rule"), QStringLiteral("del"),
                 QStringLiteral("fwmark"), markHex(options.tproxyMark),
                 QStringLiteral("lookup"), table, QStringLiteral("pref"),
                 QStringLiteral("100")}, true),
        command({QStringLiteral("ip"), QStringLiteral("rule"), QStringLiteral("del"),
                 QStringLiteral("fwmark"), markHex(options.mark),
                 QStringLiteral("lookup"), QStringLiteral("main"), QStringLiteral("pref"),
                 QStringLiteral("90")}, true),
        command({QStringLiteral("ip"), QStringLiteral("-6"), QStringLiteral("rule"),
                 QStringLiteral("del"), QStringLiteral("fwmark"),
                 markHex(options.tproxyMark), QStringLiteral("lookup"), table,
                 QStringLiteral("pref"), QStringLiteral("100")}, true),
        command({QStringLiteral("ip"), QStringLiteral("-6"), QStringLiteral("rule"),
                 QStringLiteral("del"), QStringLiteral("fwmark"), markHex(options.mark),
                 QStringLiteral("lookup"), QStringLiteral("main"), QStringLiteral("pref"),
                 QStringLiteral("90")}, true),
        // Delete/replace only the local default route created by this mode; never flush the whole table
        // (even if routeTable is configured to another value in the future, user routes must not be cleared).
        command({QStringLiteral("ip"), QStringLiteral("route"), QStringLiteral("del"),
                 QStringLiteral("local"), QStringLiteral("0.0.0.0/0"), QStringLiteral("dev"),
                 QStringLiteral("lo"), QStringLiteral("table"), table}, true),
        command({QStringLiteral("ip"), QStringLiteral("-6"), QStringLiteral("route"),
                 QStringLiteral("del"), QStringLiteral("local"), QStringLiteral("::/0"),
                 QStringLiteral("dev"), QStringLiteral("lo"), QStringLiteral("table"), table},
                true),
        command({QStringLiteral("ip"), QStringLiteral("route"), QStringLiteral("replace"),
                 QStringLiteral("local"), QStringLiteral("0.0.0.0/0"),
                 QStringLiteral("dev"), QStringLiteral("lo"),
                 QStringLiteral("table"), table}),
        // This fails on systems with IPv6 disabled; TUN/TPROXY must still work (§4.4).
        command({QStringLiteral("ip"), QStringLiteral("route"), QStringLiteral("replace"),
                 QStringLiteral("local"), QStringLiteral("::/0"),
                 QStringLiteral("dev"), QStringLiteral("lo"),
                 QStringLiteral("table"), table}, true),
        command({QStringLiteral("ip"), QStringLiteral("rule"), QStringLiteral("add"),
                 QStringLiteral("fwmark"), markHex(options.mark),
                 QStringLiteral("lookup"), QStringLiteral("main"),
                 QStringLiteral("pref"), QStringLiteral("90")}),
        // ip -6 rule may fail when IPv6 is disabled; tolerate and continue, but inject when IPv6 is available.
        command({QStringLiteral("ip"), QStringLiteral("-6"), QStringLiteral("rule"),
                 QStringLiteral("add"), QStringLiteral("fwmark"), markHex(options.mark),
                 QStringLiteral("lookup"), QStringLiteral("main"), QStringLiteral("pref"),
                 QStringLiteral("90")}, true),
        command({QStringLiteral("ip"), QStringLiteral("rule"), QStringLiteral("add"),
                 QStringLiteral("fwmark"), markHex(options.tproxyMark),
                 QStringLiteral("lookup"), table,
                 QStringLiteral("pref"), QStringLiteral("100")}),
        command({QStringLiteral("ip"), QStringLiteral("-6"), QStringLiteral("rule"),
                 QStringLiteral("add"), QStringLiteral("fwmark"),
                 markHex(options.tproxyMark), QStringLiteral("lookup"), table,
                 QStringLiteral("pref"), QStringLiteral("100")}, true),
    };
}

QList<CaptureMode::Command> policyRoutingUninstall(const CaptureMode::Options &options)
{
    const QString table = QString::number(options.routeTable);
    return {
        command({QStringLiteral("ip"), QStringLiteral("rule"), QStringLiteral("del"),
                 QStringLiteral("fwmark"), markHex(options.tproxyMark),
                 QStringLiteral("lookup"), table, QStringLiteral("pref"),
                 QStringLiteral("100")}, true),
        command({QStringLiteral("ip"), QStringLiteral("rule"), QStringLiteral("del"),
                 QStringLiteral("fwmark"), markHex(options.mark),
                 QStringLiteral("lookup"), QStringLiteral("main"), QStringLiteral("pref"),
                 QStringLiteral("90")}, true),
        command({QStringLiteral("ip"), QStringLiteral("-6"), QStringLiteral("rule"),
                 QStringLiteral("del"), QStringLiteral("fwmark"),
                 markHex(options.tproxyMark), QStringLiteral("lookup"), table,
                 QStringLiteral("pref"), QStringLiteral("100")}, true),
        command({QStringLiteral("ip"), QStringLiteral("-6"), QStringLiteral("rule"),
                 QStringLiteral("del"), QStringLiteral("fwmark"), markHex(options.mark),
                 QStringLiteral("lookup"), QStringLiteral("main"), QStringLiteral("pref"),
                 QStringLiteral("90")}, true),
        command({QStringLiteral("ip"), QStringLiteral("route"), QStringLiteral("del"),
                 QStringLiteral("local"), QStringLiteral("0.0.0.0/0"), QStringLiteral("dev"),
                 QStringLiteral("lo"), QStringLiteral("table"), table}, true),
        command({QStringLiteral("ip"), QStringLiteral("-6"), QStringLiteral("route"),
                 QStringLiteral("del"), QStringLiteral("local"), QStringLiteral("::/0"),
                 QStringLiteral("dev"), QStringLiteral("lo"), QStringLiteral("table"), table},
                true),
    };
}

QList<CaptureMode::Command> install(CaptureMode::Mode mode,
                                    const CaptureMode::Options &options,
                                    CaptureMode::Backend backend)
{
    if (mode != CaptureMode::Tproxy && mode != CaptureMode::Redirect)
        return {};   // TUN writes no external rules (§3.2)
    QList<CaptureMode::Command> out;
    if (backend == CaptureMode::Backend::Nftables)
        out = nftInstall(mode, options);
    else if (backend == CaptureMode::Backend::Iptables)
        out = iptablesInstall(mode, options);
    else
        return {};
    if (mode == CaptureMode::Tproxy)
        out += policyRoutingInstall(options);
    return out;
}

QList<CaptureMode::Command> uninstall(CaptureMode::Mode mode,
                                      const CaptureMode::Options &options,
                                      CaptureMode::Backend backend)
{
    // TUN / LocalOnly / SystemProxy install no external rule objects (§3.2 rule 2):
    // cleanup must never call nft / iptables / ip route.
    if (mode != CaptureMode::Tproxy && mode != CaptureMode::Redirect)
        return {};

    // Cleanup does not rely on the current mode/backend value: residue may come from another mode
    // in a previous session, so try both nft and iptables and tolerate missing deletion targets (§5.6).
    QList<CaptureMode::Command> out;
    // Order (§1.3 failure rollback b/c): remove policy routing first, then delete nft/iptables rules.
    // Policy routing belongs to TPROXY only; REDIRECT never installs it.
    if (mode == CaptureMode::Tproxy)
        out += policyRoutingUninstall(options);
    if (backend == CaptureMode::Backend::Nftables)
        out += nftUninstall(mode, options);
    else if (backend == CaptureMode::Backend::Iptables)
        out += iptablesUninstall(mode, options);
    else {
        out += nftUninstall(mode, options);
        out += iptablesUninstall(mode, options);
    }
    return out;
}

QStringList installedObjects(CaptureMode::Mode mode, CaptureMode::Backend backend)
{
    // §1.3 / §6.1: TUN installs no external rule objects; always [].
    if (mode != CaptureMode::Tproxy && mode != CaptureMode::Redirect)
        return {};
    const QString ipRule = QStringLiteral("iprule:0x%1/%2")
                               .arg(CaptureMode::kDefaultTproxyMark, 0, 16)
                               .arg(CaptureMode::kDefaultRouteTable);
    const QString ipRoute = QStringLiteral("iproute:%1")
                                .arg(CaptureMode::kDefaultRouteTable);
    if (backend == CaptureMode::Backend::Nftables) {
        QStringList objects{QStringLiteral("nft:inet %1")
                                .arg(QString::fromLatin1(CaptureMode::kNftTable))};
        if (mode == CaptureMode::Tproxy) {
            objects << ipRule << ipRoute;
        }
        return objects;
    }
    if (backend == CaptureMode::Backend::Iptables) {
        if (mode == CaptureMode::Tproxy) {
            return {QStringLiteral("ipt:mangle:%1")
                        .arg(QString::fromLatin1(CaptureMode::kIptTproxyChain)),
                    QStringLiteral("ipt:mangle:%1")
                        .arg(QString::fromLatin1(CaptureMode::kIptTproxyOutChain)),
                    ipRule,
                    ipRoute};
        }
        return {QStringLiteral("ipt:nat:%1")
                    .arg(QString::fromLatin1(CaptureMode::kIptRedirectChain)),
                QStringLiteral("ipt6:nat:%1")
                    .arg(QString::fromLatin1(CaptureMode::kIptRedirectChain)),
                QStringLiteral("ipt:filter:%1")
                    .arg(QString::fromLatin1(CaptureMode::kIptRejectChain)),
                QStringLiteral("ipt6:filter:%1")
                    .arg(QString::fromLatin1(CaptureMode::kIptReject6Chain))};
    }
    return {};
}

} // namespace CaptureRules
