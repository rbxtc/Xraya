#pragma once
//
// Builds xray-core JSON configuration from a profile and application settings.

#include "Profile.h"
#include "RoutingRule.h"

#include <QJsonObject>
#include <QString>
#include <QStringList>

#include <expected>
#include <utility>

// Inputs that come from application settings rather than the profile.
struct BuildOptions {
    int socksPort = 10808;
    int httpPort = 10809;
    int apiPort = 10085;
    bool statsEnabled = false;

    int routingMode = 0;
    bool allowLan = false;
    bool dnsEnabled = false;
    QString dnsRemote = QStringLiteral("https://1.1.1.1/dns-query");
    QString dnsDirect = QStringLiteral("223.5.5.5");
    bool muxEnabled = false;
    bool allowInsecure = false;
    bool geoAssetsAvailable = false;
    QVector<RoutingRule> customRules;
    bool adBlockEnabled = false;
    int dnsStrategy = 1;
};

struct BuildResult {
    bool ok = false;
    QJsonObject config;
    QString errorCode;
    QString errorDetail;
    QStringList warnings;

    QString error() const { return errorDetail; }
};

namespace ConfigBuilder {

// Builds a complete Xray configuration. Never throws.
BuildResult build(const Profile &p, const BuildOptions &opt);

// Returns the first free TCP port at or after `preferred`.
int pickLocalPort(int preferred, int maxTries = 20);

// Picks two distinct free ports, preferring the configured values.
bool pickPortPair(int socksBase, int httpBase,
                  int *socksPort, int *httpPort, QString *errorCode);

std::expected<std::pair<int, int>, QString> pickPortPair(int socksBase, int httpBase);

inline constexpr int kMaxLocalPort = 65535;
inline constexpr int kMaxPortTries = 20;
inline constexpr char kNetworkTcp[] = "tcp";
inline constexpr char kRealityPubKeyField[] = "publicKey";

} // namespace ConfigBuilder
