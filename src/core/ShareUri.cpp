#include "ShareUri.h"

#include <QByteArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QStringList>
#include <QUrl>

namespace {

QString netName(Transport transport)
{
    switch (transport) {
    case Transport::Tcp: return QStringLiteral("tcp");
    case Transport::Ws: return QStringLiteral("ws");
    case Transport::Grpc: return QStringLiteral("grpc");
    case Transport::Xhttp: return QStringLiteral("xhttp");
    case Transport::HttpUpgrade: return QStringLiteral("httpupgrade");
    case Transport::Hysteria: return QStringLiteral("hysteria");
    }
    return QStringLiteral("tcp");
}

QString securityKey(Security security)
{
    switch (security) {
    case Security::None: return QStringLiteral("none");
    case Security::Tls: return QStringLiteral("tls");
    case Security::Reality: return QStringLiteral("reality");
    }
    return QStringLiteral("none");
}

QString encode(const QString &value)
{
    return QString::fromLatin1(QUrl::toPercentEncoding(value));
}

QString authorityHost(const QString &server)
{
    if (server.contains(QLatin1Char(':')) && !server.startsWith(QLatin1Char('[')))
        return QStringLiteral("[%1]").arg(server);
    return server;
}

void appendQuery(QStringList *query, const QString &key, const QString &value)
{
    if (!value.isEmpty())
        query->append(QStringLiteral("%1=%2").arg(key, encode(value)));
}

QString finishQuery(const QStringList &query, const QString &name)
{
    QString uri;
    if (!query.isEmpty())
        uri += QStringLiteral("?") + query.join(QLatin1Char('&'));
    if (!name.isEmpty())
        uri += QStringLiteral("#") + encode(name);
    return uri;
}

QString effectivePath(const Profile &p)
{
    if (p.transport == Transport::Xhttp && !p.xhttpPath.isEmpty())
        return p.xhttpPath;
    if (p.transport == Transport::HttpUpgrade && !p.httpupgradePath.isEmpty())
        return p.httpupgradePath;
    return p.wsPath;
}

QString effectiveHost(const Profile &p)
{
    if (p.transport == Transport::Xhttp && !p.xhttpHost.isEmpty())
        return p.xhttpHost;
    if (p.transport == Transport::HttpUpgrade && !p.httpupgradeHost.isEmpty())
        return p.httpupgradeHost;
    return p.wsHost;
}

QString buildVmess(const Profile &p)
{
    QJsonObject object;
    object.insert(QStringLiteral("v"), QStringLiteral("2"));
    object.insert(QStringLiteral("ps"), p.name);
    object.insert(QStringLiteral("add"), p.server);
    object.insert(QStringLiteral("port"), QString::number(p.port));
    object.insert(QStringLiteral("id"), p.credentialId);
    object.insert(QStringLiteral("aid"), QStringLiteral("0"));
    object.insert(QStringLiteral("scy"), p.encryption.isEmpty()
                                             ? QStringLiteral("auto")
                                             : p.encryption);
    object.insert(QStringLiteral("net"), netName(p.transport));
    object.insert(QStringLiteral("type"), QStringLiteral("none"));
    const QString host = effectiveHost(p);
    if (!host.isEmpty())
        object.insert(QStringLiteral("host"), host);
    const QString path = effectivePath(p);
    if (!path.isEmpty())
        object.insert(QStringLiteral("path"), path);
    if (p.transport == Transport::Grpc) {
        object.insert(QStringLiteral("path"), p.grpcServiceName);
        if (p.grpcMultiMode)
            object.insert(QStringLiteral("mode"), QStringLiteral("multi"));
    }
    if (p.transport == Transport::Xhttp) {
        object.insert(QStringLiteral("mode"),
                      p.xhttpMode.isEmpty() ? QStringLiteral("auto") : p.xhttpMode);
        if (!p.xhttpExtra.isEmpty())
            object.insert(QStringLiteral("extra"), p.xhttpExtra);
    }
    if (p.security != Security::None)
        object.insert(QStringLiteral("tls"), securityKey(p.security));
    if (!p.sni.isEmpty())
        object.insert(QStringLiteral("sni"), p.sni);
    if (!p.alpn.isEmpty())
        object.insert(QStringLiteral("alpn"), p.alpn.join(QLatin1Char(',')));
    if (!p.fingerprint.isEmpty())
        object.insert(QStringLiteral("fp"), p.fingerprint);

    const QByteArray json = QJsonDocument(object).toJson(QJsonDocument::Compact);
    return QStringLiteral("vmess://%1").arg(QString::fromLatin1(json.toBase64()));
}

void buildStreamQuery(const Profile &p, QStringList *query)
{
    appendQuery(query, QStringLiteral("security"), securityKey(p.security));
    appendQuery(query, QStringLiteral("type"), netName(p.transport));
    appendQuery(query, QStringLiteral("sni"), p.sni);
    appendQuery(query, QStringLiteral("fp"), p.fingerprint);
    if (!p.alpn.isEmpty())
        appendQuery(query, QStringLiteral("alpn"), p.alpn.join(QLatin1Char(',')));

    const QString host = effectiveHost(p);
    const QString path = effectivePath(p);
    if (p.transport == Transport::Grpc) {
        appendQuery(query, QStringLiteral("serviceName"), p.grpcServiceName);
        if (p.grpcMultiMode)
            appendQuery(query, QStringLiteral("mode"), QStringLiteral("multi"));
    } else {
        appendQuery(query, QStringLiteral("host"), host);
        appendQuery(query, QStringLiteral("path"), path);
        if (p.transport == Transport::Xhttp) {
            appendQuery(query, QStringLiteral("mode"),
                        p.xhttpMode.isEmpty() ? QStringLiteral("auto") : p.xhttpMode);
            if (!p.xhttpExtra.isEmpty()) {
                const QByteArray extraJson =
                    QJsonDocument(p.xhttpExtra).toJson(QJsonDocument::Compact);
                appendQuery(query, QStringLiteral("extra"),
                            QString::fromUtf8(extraJson));
            }
        }
    }

    if (p.security == Security::Reality) {
        appendQuery(query, QStringLiteral("pbk"), p.publicKey);
        appendQuery(query, QStringLiteral("sid"), p.shortId);
        appendQuery(query, QStringLiteral("spx"),
                    p.spiderX.isEmpty() ? QStringLiteral("/") : p.spiderX);
    }
    if (p.security != Security::None)
        appendQuery(query, QStringLiteral("ech"), p.echConfigList);
}

QString buildVless(const Profile &p)
{
    QStringList query;
    appendQuery(&query, QStringLiteral("encryption"), QStringLiteral("none"));
    appendQuery(&query, QStringLiteral("flow"), p.flow);
    buildStreamQuery(p, &query);
    return QStringLiteral("vless://%1@%2:%3%4")
        .arg(encode(p.credentialId), authorityHost(p.server), QString::number(p.port),
             finishQuery(query, p.name));
}

QString buildTrojan(const Profile &p)
{
    QStringList query;
    buildStreamQuery(p, &query);
    return QStringLiteral("trojan://%1@%2:%3%4")
        .arg(encode(p.credentialPw), authorityHost(p.server), QString::number(p.port),
             finishQuery(query, p.name));
}

QString buildShadowsocks(const Profile &p)
{
    const QString userInfo =
        QStringLiteral("%1:%2").arg(p.ssMethod, p.credentialPw);
    const QString encoded = QString::fromLatin1(
        userInfo.toUtf8().toBase64(QByteArray::Base64UrlEncoding
                                   | QByteArray::OmitTrailingEquals));
    QStringList query;
    if (p.transport != Transport::Tcp || p.security != Security::None)
        buildStreamQuery(p, &query);
    return QStringLiteral("ss://%1@%2:%3%4")
        .arg(encoded, authorityHost(p.server), QString::number(p.port),
             finishQuery(query, p.name));
}

QString buildHysteria2(const Profile &p)
{
    QStringList query;
    appendQuery(&query, QStringLiteral("sni"), p.sni);
    if (!p.alpn.isEmpty())
        appendQuery(&query, QStringLiteral("alpn"), p.alpn.join(QLatin1Char(',')));
    return QStringLiteral("hysteria2://%1@%2:%3%4")
        .arg(encode(p.credentialPw), authorityHost(p.server), QString::number(p.port),
             finishQuery(query, p.name));
}

QString buildProxyLike(const Profile &p, const QString &scheme)
{
    QString userInfo;
    if (!p.credentialId.isEmpty() || !p.credentialPw.isEmpty()) {
        userInfo = QStringLiteral("%1:%2").arg(encode(p.credentialId),
                                               encode(p.credentialPw));
        userInfo += QLatin1Char('@');
    }
    QStringList query;
    if (p.transport != Transport::Tcp || p.security != Security::None)
        buildStreamQuery(p, &query);
    return QStringLiteral("%1://%2%3:%4%5")
        .arg(scheme, userInfo, authorityHost(p.server), QString::number(p.port),
             finishQuery(query, p.name));
}

} // namespace

namespace ShareUri {

QString build(const Profile &profile)
{
    switch (profile.protocol) {
    case Protocol::Vmess:
        return buildVmess(profile);
    case Protocol::Vless:
        return buildVless(profile);
    case Protocol::Trojan:
        return buildTrojan(profile);
    case Protocol::Shadowsocks:
        return buildShadowsocks(profile);
    case Protocol::Hysteria2:
        return buildHysteria2(profile);
    case Protocol::Socks:
        return buildProxyLike(profile, QStringLiteral("socks"));
    case Protocol::Http:
        return buildProxyLike(profile, QStringLiteral("http"));
    case Protocol::Tuic:
    case Protocol::Unsupported:
        break;
    }
    return QString();
}

} // namespace ShareUri
