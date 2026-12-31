#pragma once
//
// Node data model shared by parsers, the profile store, the config builder and the UI.

#include <QDateTime>
#include <QJsonObject>
#include <QString>
#include <QStringList>
#include <QVariant>

#include <expected>
#include <type_traits>

// Protocols the UI can display. Tuic and Unsupported may be stored and shown
// but cannot be connected with the bundled core.
enum class Protocol {
    Vmess,
    Vless,
    Trojan,
    Shadowsocks,
    Hysteria2,
    Socks,
    Http,
    Tuic,
    Unsupported
};

// Transport names map directly to the `network` field of an Xray outbound.
// Hysteria is a dedicated transport for Hysteria2 and is not interchangeable
// with the generic transports.
enum class Transport {
    Tcp,
    Ws,
    Grpc,
    Xhttp,
    HttpUpgrade,
    Hysteria
};

enum class Security { None, Tls, Reality };

// Single source of truth for the protocol support matrix.
inline bool isKernelSupported(Protocol p)
{
    switch (p) {
    case Protocol::Vmess:
    case Protocol::Vless:
    case Protocol::Trojan:
    case Protocol::Shadowsocks:
    case Protocol::Hysteria2:
    case Protocol::Socks:
    case Protocol::Http:
        return true;
    case Protocol::Tuic:
    case Protocol::Unsupported:
        return false;
    }
    return false;
}

inline QString protocolDisplayName(Protocol p)
{
    switch (p) {
    case Protocol::Vmess:        return QStringLiteral("VMess");
    case Protocol::Vless:        return QStringLiteral("VLESS");
    case Protocol::Trojan:       return QStringLiteral("Trojan");
    case Protocol::Shadowsocks:  return QStringLiteral("Shadowsocks");
    case Protocol::Hysteria2:    return QStringLiteral("Hysteria2");
    case Protocol::Socks:        return QStringLiteral("Socks");
    case Protocol::Http:         return QStringLiteral("HTTP");
    case Protocol::Tuic:         return QStringLiteral("TUIC");
    case Protocol::Unsupported:  return QStringLiteral("不支持");
    }
    return QStringLiteral("未知");
}

inline QString transportName(Transport t)
{
    switch (t) {
    case Transport::Tcp:         return QStringLiteral("tcp");
    case Transport::Ws:          return QStringLiteral("ws");
    case Transport::Grpc:        return QStringLiteral("grpc");
    case Transport::Xhttp:       return QStringLiteral("xhttp");
    case Transport::HttpUpgrade: return QStringLiteral("httpupgrade");
    case Transport::Hysteria:    return QStringLiteral("hysteria");
    }
    return QStringLiteral("tcp");
}

inline QString securityName(Security s)
{
    switch (s) {
    case Security::None:    return QStringLiteral("none");
    case Security::Tls:     return QStringLiteral("tls");
    case Security::Reality: return QStringLiteral("reality");
    }
    return QStringLiteral("none");
}

// One node profile. Member names match the keys used in profiles.json.
struct Profile {
    QString id;                // locally generated UUID, never reused
    QString subscriptionId;    // "manual" for nodes created by the user

    QString name;

    Protocol protocol = Protocol::Vmess;
    QString unsupportedScheme; // original scheme when supported == false
    QString unsupportedReason; // user-facing explanation for unsupported nodes
    QString server;
    int     port = 0;          // 1..65535
    QString credentialId;      // VMess/VLESS UUID
    QString credentialPw;      // Trojan/Shadowsocks/Hysteria2 password
    QString ssMethod;          // Shadowsocks cipher
    int     alterId = 0;       // recorded for VMess; always written as 0
    QString encryption;        // VMess encryption selection

    Transport transport = Transport::Tcp;
    Security  security  = Security::None;
    QString   sni;
    QStringList alpn;
    QString   fingerprint;     // chrome/firefox/safari/random
    QString   publicKey;
    QString   shortId;
    QString   spiderX;
    QString   wsPath;
    QString   wsHost;
    QString   grpcServiceName; // grpc serviceName
    bool      grpcMultiMode = false;
    QString   xhttpMode;
    QString   xhttpPath;
    QString   xhttpHost;
    QString   httpupgradePath;
    QString   httpupgradeHost;
    QString   flow;

    QJsonObject xhttpExtra;

    QString   echConfigList;

    QString rawUri;
    bool    supported = true;
    bool    h2Migrated = false;
    QString  region;
    QVariant lat;
    QVariant lon;
    QVariant latencyMs;
    QString  geoSource;        // "ip-api", "geoip" or empty (legacy values may exist)

    QDateTime createdAt;
    QDateTime updatedAt;

    // Compatibility aliases. They forward to the canonical members above, so
    // the model never stores a value twice.
    QString &uuid() { return credentialId; }
    const QString &uuid() const { return credentialId; }
    QString &password() { return credentialPw; }
    const QString &password() const { return credentialPw; }
    QString &method() { return ssMethod; }
    const QString &method() const { return ssMethod; }
    QString &tlsServerName() { return sni; }
    const QString &tlsServerName() const { return sni; }
    QString &realityPublicKey() { return publicKey; }
    const QString &realityPublicKey() const { return publicKey; }
    QString &realityShortId() { return shortId; }
    const QString &realityShortId() const { return shortId; }
    QString &realitySpiderX() { return spiderX; }
    const QString &realitySpiderX() const { return spiderX; }
    Transport &network() { return transport; }
    const Transport &network() const { return transport; }

    QJsonObject toJson() const;

    static Profile fromJson(const QJsonObject &object);

    // Returns an error message when required fields are missing or invalid.
    std::expected<void, QString> validate() const;

    // Transport-specific path and host with a fallback to the shared fields.
    QString effectivePath() const;
    QString effectiveHost() const;
};

using ProfileDraft = Profile;
