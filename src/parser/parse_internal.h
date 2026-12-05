#pragma once

#include "UriParser.h"

#include <QString>
#include <QStringList>

namespace UriParser::detail {

struct SchemeRegistrar {
    SchemeRegistrar(const char *scheme, ParseOutcome (*fn)(const QString &));
};

void registerScheme(const QString &scheme, ParseOutcome (*fn)(const QString &));

ParseOutcome (*lookup(const QString &scheme))(const QString &);

} // namespace UriParser::detail

#define XRAYA_REGISTER_SCHEME_CAT_IMPL(scheme, fn, tag)                          \
    [[maybe_unused]] static const ::UriParser::detail::SchemeRegistrar          \
        s_reg_scheme_##tag((scheme), (fn))

#define XRAYA_REGISTER_SCHEME_CAT(scheme, fn, tag)                               \
    XRAYA_REGISTER_SCHEME_CAT_IMPL(scheme, fn, tag)

#define XRAYA_REGISTER_SCHEME(scheme, fn)                                        \
    XRAYA_REGISTER_SCHEME_CAT((scheme), (fn), __LINE__)

namespace UriParser::detail {

inline const QString kAllowInsecureWarning = QStringLiteral(
    "该节点使用了已移除的 allowInsecure 参数，已自动忽略"
    "（如需跳过证书校验请改用 pinnedPeerCertSha256）");

inline constexpr int kDefaultSocksPort = 10808;
inline constexpr int kDefaultHttpPort = 10809;

inline constexpr int kMaxNameLength = 64;

struct UriParts {
    QString scheme;
    QString fragmentRaw;
    QString queryRaw;
    QString authorityAndPath;
    QString pathRaw;
    bool    hasFragment = false;
    bool    hasQuery = false;
};

bool splitUri(const QString &uri, UriParts *out, ParseError *err);

bool splitHostPort(const QString &authority, QString *userinfo, bool *hasUserInfo,
                   QString *host, QString *portText);

QString stripBrackets(const QString &host);

bool parsePortText(const QString &text, int *port, ParseError *err);

bool isSelfLoop(const QString &host, int port);

QString queryValue(const QString &queryRaw, const QString &key);
bool    queryHas(const QString &queryRaw, const QString &key);

bool isAllowInsecureKey(const QString &key);
bool hasAllowInsecureKey(const QString &queryRaw);

QStringList splitCommaList(const QString &value);

QString firstOfCommaList(const QString &value, bool *hadExtra);

bool mapTransport(const QString &type, Transport *out, bool *h2Migrated, bool *unsupported,
                  QString *detail);

bool validateCombination(Transport transport, Security security, QString *reason);

QString normalizeFingerprint(const QString &fp, QStringList *warnings);

bool isSupportedSsMethod(const QString &method);

bool normalizeUuid(const QString &in, QString *out);

bool applyStreamQuery(const QString &queryRaw, Protocol protocol, Profile *profile,
                      QStringList *warnings, ParseError *err);

QString finalizeName(const QString &rawName, const QString &fallback);

} // namespace UriParser::detail
