#pragma once
//
// Entry point for parsing vless, vmess, trojan, shadowsocks and hysteria2 share URIs.

#include "Profile.h"

#include <QDateTime>
#include <QString>
#include <QStringList>
#include <QVector>

namespace UriParser {

struct ParseError {
    QString code;
    QString field;
    QString detail;
};

struct ParseOutcome {
    bool         ok = false;
    ProfileDraft profile;
    ParseError   error;
    QStringList  warnings;

};

struct SubscriptionMeta {
    bool      hasUserInfo = false;
    qint64    upload = 0;
    qint64    download = 0;
    qint64    total = 0;
    QDateTime expire;
    QString   title;                  // #profile-title
    int       updateIntervalHours = 0; // #profile-update-interval
};

struct LineResult {
    int          lineNo = 0;
    ParseOutcome outcome;
    QString      maskedHead;
};

struct ParsedSubscription {
    enum class SourceFormat {
        ShareLinks,
        ClashYaml,
        SingBoxJson,
    };

    QVector<LineResult> nodes;
    QVector<LineResult> skipped;
    SubscriptionMeta    meta;
    SourceFormat        sourceFormat = SourceFormat::ShareLinks;

    bool decodedFromBase64 = false;
};

ParseOutcome parse(const QString &uri);

ParsedSubscription parseLines(const QString &text);

ParsedSubscription parseLines(const QString &text, QString *decodeErrorCode,
                              QString *decodeErrorDetail);

bool isSupportedScheme(const QString &scheme);

QString unsupportedReason(const QString &scheme);

namespace codes {
inline const QString kSubFormat   = QStringLiteral("XE-SUB-FMT-004");
inline const QString kNodeProto   = QStringLiteral("XE-NODE-PROTO-010");
inline const QString kNodeField   = QStringLiteral("XE-NODE-FIELD-011");
inline const QString kNodeValue   = QStringLiteral("XE-NODE-VALUE-012");
} // namespace codes

} // namespace UriParser
