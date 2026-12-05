
#include "XhttpExtra.h"

#include "parse_internal.h"   // percentDecode / queryValue

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>
#include <QJsonValue>
#include <QRegularExpression>
#include <QUrl>

namespace {

QString decodeValue(const QString &queryRaw, const QString &key)
{
    return UriParser::detail::queryValue(queryRaw, key);
}

enum class ExpectType { Bool, Number, String, Object };

struct KeyRule {
    const char *key;
    ExpectType  type;
};

constexpr KeyRule kStrictKeys[] = {
    {"xPaddingObfsMode", ExpectType::Bool},
    {"xPaddingMethod", ExpectType::String},
    {"xPaddingPlacement", ExpectType::String},
    {"xPaddingHeader", ExpectType::String},
    {"xPaddingKey", ExpectType::String},
    {"xPaddingBytes", ExpectType::String},
    {"xmux", ExpectType::Object},
};

bool matchesType(const QJsonValue &value, ExpectType type)
{
    switch (type) {
    case ExpectType::Bool:
        return value.isBool();
    case ExpectType::Number:
        return value.isDouble();
    case ExpectType::String:
        return value.isString();
    case ExpectType::Object:
        return value.isObject();
    }
    return false;
}

QJsonObject sanitizeStrictKeys(const QJsonObject &in, QStringList *warnings)
{
    QJsonObject out = in;
    for (const KeyRule &rule : kStrictKeys) {
        const QString key = QString::fromLatin1(rule.key);
        if (!out.contains(key)) {
            continue;
        }
        if (!matchesType(out.value(key), rule.type)) {
            out.remove(key);
            if (warnings != nullptr) {
                warnings->append(
                    QStringLiteral("[降级] xhttp 混淆参数 %1 类型不合法，已忽略该项").arg(key));
            }
        }
    }
    return out;
}

} // namespace

namespace UriParser::detail {

XhttpExtra parseXhttpExtra(const QString &queryRaw, QStringList *warnings)
{
    XhttpExtra result;

    const QString rawValue = decodeValue(queryRaw, QStringLiteral("extra"));
    if (rawValue.trimmed().isEmpty()) {
        return result;   // present = false
    }
    result.present = true;

    QJsonParseError parseError{};
    const QJsonDocument document =
        QJsonDocument::fromJson(rawValue.toUtf8(), &parseError);
    if (parseError.error != QJsonParseError::NoError || !document.isObject()) {
        if (warnings != nullptr) {
            warnings->append(
                QStringLiteral("[降级] xhttp 混淆参数 extra 不是合法的 JSON 对象，已忽略"));
        }
        return result;
    }

    result.json = sanitizeStrictKeys(document.object(), warnings);
    result.usable = true;
    return result;
}

EchSetting parseEch(const QString &queryRaw, QStringList *warnings)
{
    EchSetting result;

    const QString value = decodeValue(queryRaw, QStringLiteral("ech")).trimmed();
    if (value.isEmpty()) {
        return result;   // present = false
    }
    result.present = true;

    const qsizetype plus = value.indexOf(QLatin1Char('+'));
    const bool looksInline = plus > 0
        && value.mid(plus + 1).startsWith(QLatin1String("https://"), Qt::CaseInsensitive)
        && value.left(plus).contains(QLatin1Char('.'));

    if (looksInline) {
        result.configList = value;
        result.supported = true;
        return result;
    }

    static const QRegularExpression kBase64ish(QStringLiteral("^[A-Za-z0-9+/=_-]{16,}$"));
    if (kBase64ish.match(value).hasMatch()) {
        result.configList = value;
        result.supported = true;
        return result;
    }

    if (warnings != nullptr) {
        warnings->append(
            QStringLiteral("[降级] ech 参数格式无法识别，已忽略（不影响该节点连接）"));
    }
    return result;
}

} // namespace UriParser::detail
