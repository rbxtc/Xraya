#pragma once
//
// Builds xray-core JSON configuration from a profile and application settings.
//
// Traffic-capture contract (locked; see docs/capture-modes.md):
//   §3.2/§3.3/§3.4  TUN / TPROXY / REDIRECT JSON templates
//   §3.5            field type hard constraints (gateway is []string, …)
//   §3.7            capturePort resolution (same algorithm as the helper)
//   §4.1/§4.2       anti-loop mark: exactly one source of truth,
//                   CaptureMode::kDefaultMark. Never write the 0x1f3a literal
//                   here — a second copy would silently drift from the
//                   firewall's allow rule.
//   §7.2/§7.4       BuildOptions fields + implementation discipline.
//
// ConfigBuilder is a pure JSON generator: it never runs nft/iptables/ip and
// never touches the filesystem. TUN mode therefore emits no rules at all.

#include "Profile.h"
#include "RoutingRule.h"
#include "support/CaptureMode.h"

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
    // Optional authenticated loopback listener for the initial proxy health check.
    int probePort = 0;
    QString probeToken;

    // Traffic capture mode, same values as CaptureMode::Mode:
    //   0 = local ports only (socks/http, current behavior),
    //   1 = system proxy (generated config is identical to mode 0),
    //   2 = TUN virtual interface,
    //   3 = TPROXY (transparent TCP+UDP),
    //   4 = REDIRECT (transparent TCP).
    // In modes 2/3/4 the socks/http inbounds are kept as a fallback so that a
    // failed privilege escalation / rule installation does not leave the app
    // without any working proxy entrypoint (docs §1.3).
    int captureMode = CaptureMode::LocalOnly;

    // Port of the transparent-proxy dokodemo-door inbound (TPROXY/REDIRECT
    // only). 0 means "auto": start at httpPort+1, scan up to 64 candidates,
    // wrap to 1024 above 65535 and skip socksPort/httpPort/apiPort
    // (docs §3.7; must stay byte-identical to CaptureMode::effectiveCapturePort).
    // Any other value must be within 1..65535 and must not collide with the
    // local ports; otherwise build() returns XE-CORE-CAPTURE-026.
    int capturePort = 0;

    // Anti-loop / allow mark, written into streamSettings.sockopt.mark of every
    // outbound that actually dials out (proxy + direct/freedom; blackhole is
    // skipped) in TPROXY/REDIRECT. Ignored by modes 0/1/2 (TUN relies on
    // autoOutboundsInterface instead, docs §3.2).
    // The only legal source is CaptureMode::kDefaultMark (docs §4.1/§7.2).
    int mark = CaptureMode::kDefaultMark;

    // TUN parameters (captureMode == 2 only). Field types are load-bearing:
    // gateway / autoSystemRoutingTable are string arrays, autoOutboundsInterface
    // is a string, autoSystemDnsToGateway is a bool (docs §3.5).
    QString tunDevice = QStringLiteral("xraya-tun");
    int tunMtu = 1500;
    QString tunGateway = QStringLiteral("198.18.0.1/15");
    QStringList tunAutoSystemRoutingTable = {QStringLiteral("0.0.0.0/0"),
                                             QStringLiteral("::/0")};
    QString tunOutboundsInterface = QStringLiteral("auto");
    bool tunSystemDnsToGateway = true;

    int routingMode = 0;
    bool allowLan = false;
    bool dnsEnabled = false;
    QString dnsRemote = QStringLiteral("https://1.1.1.1/dns-query");
    QString dnsDirect = QStringLiteral("223.5.5.5");
    bool muxEnabled = false;
    bool allowInsecure = false;
    bool geoAssetsAvailable = false;
    // Xray log level: "info" or "warning". Defaults to "info" so outbound
    // runtime errors are visible on stdout/stderr.
    QString logLevel = QStringLiteral("info");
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

    // Effective transparent-proxy port of the generated config (the value that
    // the firewall rules must use as --on-port/--to-ports). 0 for modes 0/1/2.
    // ConnectionController must forward this value — not the raw 0 — to
    // CaptureMode::Options::capturePort (docs §3.7).
    int capturePort = 0;

    QString error() const { return errorDetail; }
};

namespace ConfigBuilder {

// Builds a complete Xray configuration. Never throws.
BuildResult build(const Profile &p, const BuildOptions &opt);

// Returns the first free TCP port at or after `preferred`.
int pickLocalPort(int preferred, int maxTries = 20);

// Picks two distinct free ports, preferring the configured values.
// Nonzero API and transparent listener ports are excluded from both candidates.
bool pickPortPair(int socksBase, int httpBase,
                  int *socksPort, int *httpPort, QString *errorCode,
                  int apiPort = 0, int capturePort = 0);

std::expected<std::pair<int, int>, QString> pickPortPair(int socksBase, int httpBase,
                                                         int apiPort = 0);

// Resolves the transparent-proxy port with the exact algorithm the privileged
// helper uses (docs §3.7). Pure: no sockets are probed. Callers that need the
// port before build() (e.g. to show it in the UI) should use this.
int effectiveCapturePort(const BuildOptions &opt);

inline constexpr int kMaxLocalPort = 65535;
inline constexpr int kMaxPortTries = 20;
inline constexpr char kNetworkTcp[] = "tcp";
inline constexpr char kRealityPubKeyField[] = "publicKey";

// BuildOptions::captureMode values (same numbering as CaptureMode::Mode).
inline constexpr int kCaptureModeLocalOnly = 0;
inline constexpr int kCaptureModeSystemProxy = 1;
inline constexpr int kCaptureModeTun = 2;
inline constexpr int kCaptureModeTproxy = 3;
inline constexpr int kCaptureModeRedirect = 4;

// Inbound tags of the capture-mode inbounds (docs §7.2).
inline constexpr char kTagProbeIn[] = "health-in";
inline constexpr char kTagTunIn[] = "tun-in";
inline constexpr char kTagTproxyIn[] = "tproxy-in";
inline constexpr char kTagRedirectIn[] = "redirect-in";

// Stable error code for invalid capture mode / capture port / mark / TUN
// parameter combinations (docs §7.3).
inline constexpr char kCodeCapture026[] = "XE-CORE-CAPTURE-026";

// True for the modes that install firewall rules and therefore need the
// anti-loop mark (TPROXY, REDIRECT).
inline constexpr bool isTransparentCaptureMode(int mode)
{
    return mode == kCaptureModeTproxy || mode == kCaptureModeRedirect;
}

} // namespace ConfigBuilder
