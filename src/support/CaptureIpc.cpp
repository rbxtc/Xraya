#include "CaptureIpc.h"

#include "CaptureRules.h"

#include <QCoreApplication>
#include <QFileInfo>
#include <QHostAddress>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonValue>
#include <QRegularExpression>
#include <QStringList>

#include <cmath>
#include <limits>

namespace {

// §2.5.1 rule 4: canonical parent directory whitelist. Compile-time constant,
// not extendable over IPC.
const QStringList kXrayPathWhitelist = {
    QStringLiteral("/usr/bin/"),
    QStringLiteral("/usr/libexec/"),
    QStringLiteral("/usr/local/bin/"),
    QStringLiteral("/usr/local/libexec/"),
    QStringLiteral("/opt/xraya/bin/"),
};

bool isIntegralNumber(const QJsonValue &value, qint64 *out = nullptr)
{
    if (!value.isDouble())
        return false;
    const double number = value.toDouble();
    if (!std::isfinite(number) || std::floor(number) != number)
        return false;
    // JSON numbers travel as double; values above 2^53 cannot be exact, so reject them.
    if (number < -9007199254740992.0 || number > 9007199254740992.0)
        return false;
    if (out)
        *out = static_cast<qint64>(number);
    return true;
}

bool isIntValue(const QJsonValue &value)
{
    qint64 number = 0;
    return isIntegralNumber(value, &number)
           && number >= std::numeric_limits<int>::min()
           && number <= std::numeric_limits<int>::max();
}

// Read an optional int field: use fallback when missing, return false on wrong type.
bool readInt(const QJsonObject &object, const QString &key, int fallback, int *out)
{
    const QJsonValue value = object.value(key);
    if (value.isUndefined()) {
        *out = fallback;
        return true;
    }
    if (!isIntValue(value))
        return false;
    *out = static_cast<int>(value.toDouble());
    return true;
}

bool readString(const QJsonObject &object, const QString &key, const QString &fallback,
                QString *out)
{
    const QJsonValue value = object.value(key);
    if (value.isUndefined()) {
        *out = fallback;
        return true;
    }
    if (!value.isString())
        return false;
    *out = value.toString();
    return true;
}

bool readBool(const QJsonObject &object, const QString &key, bool fallback, bool *out)
{
    const QJsonValue value = object.value(key);
    if (value.isUndefined()) {
        *out = fallback;
        return true;
    }
    if (!value.isBool())
        return false;
    *out = value.toBool();
    return true;
}

// Write the reason into *message and return the error code for the caller
// (never use message text as the code).
QString failWith(QString *message, const QString &code, const QString &text)
{
    if (message)
        *message = text;
    return code;
}

// Recursive scan: returns true when a "tproxy" key under a "settings" parent is found.
bool scanSettingsTproxy(const QJsonObject &object, bool parentIsSettings)
{
    for (auto it = object.constBegin(); it != object.constEnd(); ++it) {
        const QString key = it.key();
        const QJsonValue value = it.value();
        if (parentIsSettings && key == QLatin1String("tproxy"))
            return true;
        if (value.isObject()) {
            if (scanSettingsTproxy(value.toObject(), key == QLatin1String("settings")))
                return true;
        } else if (value.isArray()) {
            for (const QJsonValue &element : value.toArray()) {
                if (element.isObject()
                    && scanSettingsTproxy(element.toObject(),
                                          key == QLatin1String("settings"))) {
                    return true;
                }
            }
        }
    }
    return false;
}

void scanSockoptMarks(const QJsonObject &object, QList<int> *marks)
{
    for (auto it = object.constBegin(); it != object.constEnd(); ++it) {
        const QJsonValue value = it.value();
        if ((it.key() == QLatin1String("sockopt")
             || it.key() == QLatin1String("echSockopt"))
            && value.isObject()) {
            const QJsonObject sockopt = value.toObject();
            const QJsonValue mark = sockopt.value(QStringLiteral("mark"));
            if (!mark.isUndefined()) {
                if (isIntValue(mark))
                    marks->append(static_cast<int>(mark.toDouble()));
                else
                    marks->append(std::numeric_limits<int>::min());
            }
        }
        if (value.isObject()) {
            scanSockoptMarks(value.toObject(), marks);
        } else if (value.isArray()) {
            for (const QJsonValue &element : value.toArray()) {
                if (element.isObject())
                    scanSockoptMarks(element.toObject(), marks);
            }
        }
    }
}

void scanRawSockoptMarks(const QJsonValue &value, QList<QJsonValue> *marks)
{
    if (value.isObject()) {
        const QJsonObject object = value.toObject();
        for (auto it = object.constBegin(); it != object.constEnd(); ++it) {
            if ((it.key() == QLatin1String("sockopt")
                 || it.key() == QLatin1String("echSockopt"))
                && it.value().isObject()) {
                const QJsonObject sockopt = it.value().toObject();
                if (sockopt.contains(QStringLiteral("mark")))
                    marks->append(sockopt.value(QStringLiteral("mark")));
            }
            scanRawSockoptMarks(it.value(), marks);
        }
    } else if (value.isArray()) {
        for (const QJsonValue &element : value.toArray())
            scanRawSockoptMarks(element, marks);
    }
}

bool scanMalformedSockopt(const QJsonValue &value)
{
    if (value.isObject()) {
        const QJsonObject object = value.toObject();
        for (auto it = object.constBegin(); it != object.constEnd(); ++it) {
            if (it.key() == QLatin1String("sockopt")
                || it.key() == QLatin1String("echSockopt")) {
                if (!it.value().isObject())
                    return true;
                const QJsonObject sockopt = it.value().toObject();
                if (sockopt.contains(QStringLiteral("mark"))
                    && !isIntValue(sockopt.value(QStringLiteral("mark")))) {
                    return true;
                }
            }
            if (scanMalformedSockopt(it.value()))
                return true;
        }
    } else if (value.isArray()) {
        for (const QJsonValue &element : value.toArray()) {
            if (scanMalformedSockopt(element))
                return true;
        }
    }
    return false;
}

bool isIpLiteral(const QJsonValue &value)
{
    if (!value.isString())
        return false;
    const QString text = value.toString().trimmed();
    if (text.isEmpty())
        return false;
    QHostAddress address;
    return address.setAddress(text);
}

// Find the inbound whose tag matches.
QJsonObject findInbound(const QJsonArray &inbounds, const QString &tag)
{
    for (const QJsonValue &value : inbounds) {
        const QJsonObject inbound = value.toObject();
        if (inbound.value(QStringLiteral("tag")).toString() == tag)
            return inbound;
    }
    return {};
}

} // namespace

namespace CaptureIpc {

CaptureMode::ErrorCode errorCodeFromKey(const QString &key)
{
    using EC = CaptureMode::ErrorCode;
    if (key == QLatin1String(kErrPeer) || key == QLatin1String(kErrPeerGroup)
        || key == QLatin1String(kErrPeerDead)) {
        return EC::PeerRejected;
    }
    if (key == QLatin1String(kErrProto))
        return EC::ProtocolError;
    if (key == QLatin1String(kErrParam))
        return EC::InvalidOptions;
    if (key == QLatin1String(kErrBusy))
        return EC::Busy;
    if (key == QLatin1String(kErrTool))
        return EC::ToolMissing;
    if (key == QLatin1String(kErrRules))
        return EC::RulesRejected;
    if (key == QLatin1String(kErrApply))
        return EC::ApplyFailed;
    if (key == QLatin1String(kErrCore))
        return EC::CoreFailed;
    if (key == QLatin1String(kErrTimeout))
        return EC::Timeout;
    if (key == QLatin1String(kErrRollback))
        return EC::RollbackFailed;
    if (key == QLatin1String(kErrState))
        return EC::StateFailed;
    if (key == QLatin1String(kErrDenied))
        return EC::Denied;
    return EC::Internal;
}

QString errorKeyFromCode(CaptureMode::ErrorCode code)
{
    using EC = CaptureMode::ErrorCode;
    switch (code) {
    case EC::None:
        return QString();
    case EC::UnsupportedPlatform:
        return QString::fromLatin1(kErrTool);
    case EC::HelperMissing:
    case EC::HelperUnavailable:
        return QString::fromLatin1(kErrInternal);
    case EC::PeerRejected:
        return QString::fromLatin1(kErrPeer);
    case EC::ProtocolError:
        return QString::fromLatin1(kErrProto);
    case EC::Busy:
        return QString::fromLatin1(kErrBusy);
    case EC::InvalidMode:
    case EC::InvalidPort:
    case EC::PortConflict:
    case EC::InvalidOptions:
        return QString::fromLatin1(kErrParam);
    case EC::ToolMissing:
        return QString::fromLatin1(kErrTool);
    case EC::RulesRejected:
        return QString::fromLatin1(kErrRules);
    case EC::ApplyFailed:
        return QString::fromLatin1(kErrApply);
    case EC::CoreFailed:
        return QString::fromLatin1(kErrCore);
    case EC::Timeout:
        return QString::fromLatin1(kErrTimeout);
    case EC::RollbackFailed:
        return QString::fromLatin1(kErrRollback);
    case EC::StateFailed:
        return QString::fromLatin1(kErrState);
    case EC::Denied:
        return QString::fromLatin1(kErrDenied);
    case EC::Internal:
        break;
    }
    return QString::fromLatin1(kErrInternal);
}

QJsonObject buildEnableRequest(quint64 id, CaptureMode::Mode mode,
                               const CaptureMode::Options &options,
                               const QJsonObject &xrayConfig)
{
    QJsonObject request;
    request.insert(QStringLiteral("v"), CaptureMode::kProtocolVersion);
    request.insert(QStringLiteral("id"), static_cast<qint64>(id));
    request.insert(QStringLiteral("op"), QString::fromLatin1(kOpEnable));
    request.insert(QStringLiteral("mode"), static_cast<int>(mode));
    request.insert(QStringLiteral("capturePort"),
                   mode == CaptureMode::Tun ? 0
                                            : CaptureMode::effectiveCapturePort(options));
    request.insert(QStringLiteral("socksPort"), options.socksPort);
    request.insert(QStringLiteral("httpPort"), options.httpPort);
    request.insert(QStringLiteral("apiPort"), options.apiPort);
    request.insert(QStringLiteral("mark"), options.mark);
    request.insert(QStringLiteral("tproxyMark"), options.tproxyMark);
    request.insert(QStringLiteral("routeTable"), options.routeTable);
    request.insert(QStringLiteral("tunDevice"), options.tunDevice);
    request.insert(QStringLiteral("tunMtu"), options.tunMtu);
    request.insert(QStringLiteral("tunGateway"), options.tunGateway);
    request.insert(QStringLiteral("tunAutoSystemRoutingTable"),
                   QJsonArray::fromStringList(options.tunAutoSystemRoutingTable));
    request.insert(QStringLiteral("tunOutboundsInterface"), options.tunOutboundsInterface);
    request.insert(QStringLiteral("tunSystemDnsToGateway"), options.tunSystemDnsToGateway);
    request.insert(QStringLiteral("excludeCidrs"),
                   QJsonArray::fromStringList(options.excludeCidrs));
    request.insert(QStringLiteral("redirectRejectQuic"), options.redirectRejectQuic);
    request.insert(QStringLiteral("redirectRejectAllUdp"), options.redirectRejectAllUdp);
    request.insert(QStringLiteral("xrayPath"), options.xrayPath);
    request.insert(QStringLiteral("backend"), CaptureMode::backendKey(options.backend));
    request.insert(QStringLiteral("clientPid"),
                   static_cast<qint64>(QCoreApplication::applicationPid()));
    request.insert(QStringLiteral("config"), xrayConfig);
    return request;
}

QJsonObject buildSimpleRequest(quint64 id, const QString &op)
{
    QJsonObject request;
    request.insert(QStringLiteral("v"), CaptureMode::kProtocolVersion);
    request.insert(QStringLiteral("id"), static_cast<qint64>(id));
    request.insert(QStringLiteral("op"), op);
    return request;
}

QJsonObject buildSuccessResponse(quint64 id, const QJsonObject &extra)
{
    QJsonObject response = extra;
    response.insert(QStringLiteral("id"), static_cast<qint64>(id));
    response.insert(QStringLiteral("ok"), true);
    return response;
}

QJsonObject buildErrorResponse(quint64 id, const QString &code, const QString &message,
                               const QString &detail)
{
    QJsonObject error;
    error.insert(QStringLiteral("code"), code);
    error.insert(QStringLiteral("message"), message);
    if (!detail.isEmpty())
        error.insert(QStringLiteral("detail"), detail.left(2048));

    QJsonObject response;
    response.insert(QStringLiteral("id"), static_cast<qint64>(id));
    response.insert(QStringLiteral("ok"), false);
    response.insert(QStringLiteral("error"), error);
    return response;
}

QJsonObject buildEvent(const QString &event, const QJsonObject &payload)
{
    QJsonObject message = payload;
    message.insert(QStringLiteral("id"), 0);
    message.insert(QStringLiteral("event"), event);
    return message;
}

QString truncateLogMessage(const QString &message, int maxBytes)
{
    if (maxBytes < 1)
        maxBytes = 1;
    const QByteArray utf8 = message.toUtf8();
    if (utf8.size() <= maxBytes)
        return message;

    const QByteArray marker = QByteArrayLiteral(" [truncated]");
    int limit = maxBytes - marker.size();
    if (limit < 0)
        limit = 0;
    int cut = limit;
    while (cut > 0 && (static_cast<unsigned char>(utf8.at(cut)) & 0xC0) == 0x80)
        --cut;
    QString result = QString::fromUtf8(utf8.constData(), cut);
    if (marker.size() <= maxBytes)
        result += QString::fromLatin1(marker);
    return result;
}

QString validateLogEvent(const QJsonObject &event, QString *message, QString *error)
{
    auto fail = [error](const QString &code, const QString &text) {
        if (error)
            *error = text;
        return code;
    };
    const QJsonValue eventValue = event.value(QStringLiteral("event"));
    if (!eventValue.isString() || eventValue.toString() != QLatin1String("log")) {
        return fail(QString::fromLatin1(kErrProto),
                    QStringLiteral("event must be \"log\""));
    }
    const QJsonValue messageValue = event.value(QStringLiteral("message"));
    if (!messageValue.isString()) {
        return fail(QString::fromLatin1(kErrParam),
                    QStringLiteral("log event message must be a string"));
    }
    const QString text = messageValue.toString();
    const int bytes = text.toUtf8().size();
    if (bytes > kMaxLogMessageBytes) {
        return fail(QString::fromLatin1(kErrParam),
                    QStringLiteral("log event message exceeds %1 bytes (got %2)")
                        .arg(kMaxLogMessageBytes)
                        .arg(bytes));
    }
    if (message)
        *message = text;
    return QString();
}

bool parseResponse(const QByteArray &line, QJsonObject *response, QString *error)
{
    if (!frameWithinLimit(line)) {
        if (error)
            *error = QStringLiteral("IPC frame exceeds %1 bytes").arg(CaptureMode::kMaxFrameBytes);
        return false;
    }
    QJsonParseError parseError{};
    const QJsonDocument document = QJsonDocument::fromJson(line, &parseError);
    if (parseError.error != QJsonParseError::NoError) {
        if (error)
            *error = QStringLiteral("IPC frame is not valid JSON: %1").arg(parseError.errorString());
        return false;
    }
    if (!document.isObject()) {
        if (error)
            *error = QStringLiteral("IPC frame must be a JSON object");
        return false;
    }
    if (response)
        *response = document.object();
    return true;
}

QByteArray encodeFrame(const QJsonObject &object)
{
    QByteArray line = QJsonDocument(object).toJson(QJsonDocument::Compact);
    line.append('\n');
    return line;
}

bool frameWithinLimit(const QByteArray &line)
{
    return line.size() <= CaptureMode::kMaxFrameBytes;
}

QString validateSimpleRequest(const QJsonObject &request, QString *op, quint64 *id,
                              QString *message)
{
    const QJsonValue version = request.value(QStringLiteral("v"));
    if (!isIntValue(version) || static_cast<int>(version.toDouble())
                                    != CaptureMode::kProtocolVersion) {
        return failWith(message, QString::fromLatin1(kErrProto),
                        QStringLiteral("Protocol version mismatch (expected v=%1)")
                            .arg(CaptureMode::kProtocolVersion));
    }
    const QJsonValue idValue = request.value(QStringLiteral("id"));
    qint64 numericId = -1;
    if (!isIntegralNumber(idValue, &numericId) || numericId < 0) {
        return failWith(message, QString::fromLatin1(kErrProto),
                        QStringLiteral("Missing valid id field"));
    }
    const QJsonValue opValue = request.value(QStringLiteral("op"));
    if (!opValue.isString())
        return failWith(message, QString::fromLatin1(kErrProto), QStringLiteral("Missing op field"));
    const QString operation = opValue.toString();
    const QStringList allowed = {
        QString::fromLatin1(kOpHello),   QString::fromLatin1(kOpEnable),
        QString::fromLatin1(kOpDisable), QString::fromLatin1(kOpCleanup),
        QString::fromLatin1(kOpStatus),  QString::fromLatin1(kOpPing),
        QString::fromLatin1(kOpBye),
    };
    if (!allowed.contains(operation)) {
        return failWith(message, QString::fromLatin1(kErrProto),
                        QStringLiteral("Unknown op: %1").arg(operation));
    }
    if (op)
        *op = operation;
    if (id)
        *id = static_cast<quint64>(numericId);
    return QString();
}

QString validateEnableRequest(const QJsonObject &request, CaptureMode::Mode *mode,
                              CaptureMode::Options *options, QJsonObject *xrayConfig,
                              QString *message)
{
    QString op;
    quint64 id = 0;
    const QString simpleError = validateSimpleRequest(request, &op, &id, message);
    if (!simpleError.isEmpty())
        return QString::fromLatin1(kErrProto);
    if (op != QLatin1String(kOpEnable))
        return failWith(message, QString::fromLatin1(kErrParam),
                        QStringLiteral("validateEnableRequest only accepts enable"));

    const QJsonValue modeValue = request.value(QStringLiteral("mode"));
    if (!isIntValue(modeValue))
        return failWith(message, QString::fromLatin1(kErrParam),
                        QStringLiteral("Missing mode field"));
    const int modeInt = static_cast<int>(modeValue.toDouble());
    if (modeInt != CaptureMode::Tun && modeInt != CaptureMode::Tproxy
        && modeInt != CaptureMode::Redirect) {
        // Modes 0/1 are handled locally by the GUI; receiving them in the helper
        // is E-PARAM (§2.6).
        return failWith(message, QString::fromLatin1(kErrParam),
                        QStringLiteral("mode only accepts 2=TUN / 3=TPROXY / 4=REDIRECT, got %1")
                                      .arg(modeInt));
    }
    CaptureMode::Options parsed;
    parsed.capturePort = 0;

    // Contract §2.6: these fields are all mandatory in enable requests. Never
    // silently fall back to defaults, or the caller would think it sent one set
    // of ports/marks while the helper used another.
    const bool tunMode = modeInt == CaptureMode::Tun;
    const QStringList requiredInts = {
        QStringLiteral("capturePort"), QStringLiteral("socksPort"),
        QStringLiteral("httpPort"),    QStringLiteral("apiPort"),
        QStringLiteral("mark"),        QStringLiteral("tproxyMark"),
        QStringLiteral("routeTable"),  QStringLiteral("clientPid"),
    };
    for (const QString &key : requiredInts) {
        if (!request.contains(key) || !isIntValue(request.value(key))) {
            return failWith(message, QString::fromLatin1(kErrParam),
                            QStringLiteral("%1 must be an integer").arg(key));
        }
    }
    if (tunMode) {
        if (!request.contains(QStringLiteral("tunMtu"))
            || !isIntValue(request.value(QStringLiteral("tunMtu")))) {
            return failWith(message, QString::fromLatin1(kErrParam),
                            QStringLiteral("tunMtu must be an integer"));
        }
        for (const QString &key :
             {QStringLiteral("tunDevice"), QStringLiteral("tunGateway"),
              QStringLiteral("tunOutboundsInterface")}) {
            if (!request.contains(key) || !request.value(key).isString()) {
                return failWith(message, QString::fromLatin1(kErrParam),
                                QStringLiteral("%1 must be a string").arg(key));
            }
        }
        if (!request.contains(QStringLiteral("tunSystemDnsToGateway"))
            || !request.value(QStringLiteral("tunSystemDnsToGateway")).isBool()) {
            return failWith(message, QString::fromLatin1(kErrParam),
                            QStringLiteral("tunSystemDnsToGateway must be a boolean"));
        }
        if (!request.contains(QStringLiteral("tunAutoSystemRoutingTable"))
            || !request.value(QStringLiteral("tunAutoSystemRoutingTable")).isArray()) {
            return failWith(message, QString::fromLatin1(kErrParam),
                            QStringLiteral("tunAutoSystemRoutingTable must be a string array"));
        }
    }

    int intValue = 0;
    if (!readInt(request, QStringLiteral("capturePort"), 0, &intValue)) {
        return failWith(message, QString::fromLatin1(kErrParam),
                        QStringLiteral("capturePort must be an integer"));
    }
    parsed.capturePort = intValue;
    if (!readInt(request, QStringLiteral("socksPort"), 10808, &parsed.socksPort)
        || !readInt(request, QStringLiteral("httpPort"), 10809, &parsed.httpPort)
        || !readInt(request, QStringLiteral("apiPort"), 10085, &parsed.apiPort)) {
        return failWith(message, QString::fromLatin1(kErrParam),
                        QStringLiteral("socksPort/httpPort/apiPort must be integers"));
    }
    if (!readInt(request, QStringLiteral("mark"), CaptureMode::kDefaultMark, &parsed.mark)
        || !readInt(request, QStringLiteral("tproxyMark"), CaptureMode::kDefaultTproxyMark,
                    &parsed.tproxyMark)
        || !readInt(request, QStringLiteral("routeTable"), CaptureMode::kDefaultRouteTable,
                    &parsed.routeTable)) {
        return failWith(message, QString::fromLatin1(kErrParam),
                        QStringLiteral("mark/tproxyMark/routeTable must be integers"));
    }
    if (!readInt(request, QStringLiteral("tunMtu"), CaptureMode::kTunMtu, &parsed.tunMtu))
        return failWith(message, QString::fromLatin1(kErrParam),
                        QStringLiteral("tunMtu must be an integer"));

    if (!readString(request, QStringLiteral("tunDevice"),
                    QString::fromLatin1(CaptureMode::kDefaultTunDevice), &parsed.tunDevice)
        || !readString(request, QStringLiteral("tunGateway"),
                       QStringLiteral("198.18.0.1/15"), &parsed.tunGateway)
        || !readString(request, QStringLiteral("tunOutboundsInterface"),
                       QStringLiteral("auto"), &parsed.tunOutboundsInterface)
        || !readString(request, QStringLiteral("xrayPath"), QString(), &parsed.xrayPath)) {
        return failWith(message, QString::fromLatin1(kErrParam),
                        QStringLiteral("tunDevice/tunGateway/tunOutboundsInterface/xrayPath "
                                       "must be strings"));
    }
    if (!readBool(request, QStringLiteral("tunSystemDnsToGateway"), true,
                  &parsed.tunSystemDnsToGateway)
        || !readBool(request, QStringLiteral("redirectRejectQuic"), true,
                     &parsed.redirectRejectQuic)
        || !readBool(request, QStringLiteral("redirectRejectAllUdp"), false,
                     &parsed.redirectRejectAllUdp)) {
        return failWith(message, QString::fromLatin1(kErrParam),
                        QStringLiteral("tunSystemDnsToGateway/redirectRejectQuic/"
                                       "redirectRejectAllUdp must be booleans"));
    }

    const QJsonValue autoTable = request.value(QStringLiteral("tunAutoSystemRoutingTable"));
    if (!autoTable.isUndefined()) {
        if (!autoTable.isArray())
            return failWith(message, QString::fromLatin1(kErrParam),
                            QStringLiteral("tunAutoSystemRoutingTable must be a string array"));
        QStringList table;
        for (const QJsonValue &element : autoTable.toArray()) {
            if (!element.isString())
                return failWith(message, QString::fromLatin1(kErrParam),
                                 QStringLiteral("tunAutoSystemRoutingTable must be a string array"));
            table << element.toString();
        }
        parsed.tunAutoSystemRoutingTable = table;
    }

    const QJsonValue cidrs = request.value(QStringLiteral("excludeCidrs"));
    if (!cidrs.isUndefined()) {
        if (!cidrs.isArray())
            return failWith(message, QString::fromLatin1(kErrParam),
                            QStringLiteral("excludeCidrs must be a string array"));
        QStringList list;
        for (const QJsonValue &element : cidrs.toArray()) {
            if (!element.isString())
                return failWith(message, QString::fromLatin1(kErrParam),
                                QStringLiteral("excludeCidrs must be a string array"));
            const QString cidr = element.toString().trimmed();
            if (!CaptureRules::cidrValid(cidr)) {
                return failWith(message, QString::fromLatin1(kErrParam),
                                QStringLiteral("excludeCidrs contains invalid CIDR: %1")
                                              .arg(cidr));
            }
            if (!list.contains(cidr))
                list << cidr;
        }
        parsed.excludeCidrs = list;
    }

    QString backendKey = QStringLiteral("auto");
    if (!readString(request, QStringLiteral("backend"), backendKey, &backendKey))
        return failWith(message, QString::fromLatin1(kErrParam),
                        QStringLiteral("backend must be a string"));
    if (backendKey == QLatin1String("nft"))
        parsed.backend = CaptureMode::Backend::Nftables;
    else if (backendKey == QLatin1String("iptables"))
        parsed.backend = CaptureMode::Backend::Iptables;
    else if (backendKey == QLatin1String("auto") || backendKey.isEmpty())
        parsed.backend = CaptureMode::Backend::Auto;
    else
        return failWith(message, QString::fromLatin1(kErrParam),
                        QStringLiteral("backend only accepts auto/nft/iptables"));

    // String-level xrayPath validation (filesystem checks are done by the helper).
    const QString pathError = validateXrayPathString(parsed.xrayPath, message);
    if (!pathError.isEmpty())
        return pathError;

    QString optionError;
    const CaptureMode::ErrorCode code =
        CaptureMode::validateOptions(static_cast<CaptureMode::Mode>(modeInt), parsed,
                                     &optionError);
    if (code != CaptureMode::ErrorCode::None) {
        failWith(message, QString::fromLatin1(kErrParam), optionError);
        return QString::fromLatin1(kErrParam);
    }
    // The helper only uses the project's dedicated routing table and marks:
    // allowing arbitrary valid table numbers would let policyRoutingUninstall()
    // flush a table that holds the user's own routes.
    if (parsed.routeTable != CaptureMode::kDefaultRouteTable) {
        return failWith(message, QString::fromLatin1(kErrParam),
                        QStringLiteral("routeTable is fixed to %1 (arbitrary tables are forbidden)")
                            .arg(CaptureMode::kDefaultRouteTable));
    }
    if (parsed.mark != CaptureMode::kDefaultMark) {
        return failWith(message, QString::fromLatin1(kErrParam),
                        QStringLiteral("mark is fixed to %1 (matches loop prevention and "
                                       "stateless cleanup)")
                            .arg(CaptureMode::kDefaultMark));
    }
    if (parsed.tproxyMark != CaptureMode::kDefaultTproxyMark) {
        return failWith(message, QString::fromLatin1(kErrParam),
                        QStringLiteral("tproxyMark is fixed to %1 (matches loop prevention rules)")
                            .arg(CaptureMode::kDefaultTproxyMark));
    }
    if (modeInt == CaptureMode::Tun && parsed.capturePort != 0) {
        return failWith(message, QString::fromLatin1(kErrParam),
                        QStringLiteral("TUN does not use a capture port; capturePort must be 0"));
    }

    const QJsonValue configValue = request.value(QStringLiteral("config"));
    if (!configValue.isObject() || configValue.toObject().isEmpty())
        return failWith(message, QString::fromLatin1(kErrParam),
                        QStringLiteral("Missing config object"));
    const QJsonObject config = configValue.toObject();

    QString configError;
    const QString configCode = validateXrayConfig(static_cast<CaptureMode::Mode>(modeInt),
                                                  parsed, config, &configError);
    if (!configCode.isEmpty()) {
        failWith(message, QString::fromLatin1(kErrParam), configError);
        return configCode;
    }

    if (mode)
        *mode = static_cast<CaptureMode::Mode>(modeInt);
    if (options)
        *options = parsed;
    if (xrayConfig)
        *xrayConfig = config;
    return QString();
}

QString validateXrayConfig(CaptureMode::Mode mode, const CaptureMode::Options &options,
                           const QJsonObject &config, QString *message)
{
    if (mode != CaptureMode::Tun && mode != CaptureMode::Tproxy
        && mode != CaptureMode::Redirect) {
        return failWith(message, QString::fromLatin1(kErrParam),
                        QStringLiteral("validateXrayConfig only accepts modes 2/3/4"));
    }
    if (mode == CaptureMode::Tun && options.capturePort != 0) {
        return failWith(message, QString::fromLatin1(kErrParam),
                        QStringLiteral("TUN does not use a capture port; capturePort must be 0"));
    }

    // 1. Recursively forbid settings.tproxy (most severe; xray -test would not catch it, §3.6).
    if (containsSettingsTproxy(config)) {
        return failWith(message, QString::fromLatin1(kErrParam),
                        QStringLiteral("Config contains settings.tproxy; tproxy must only "
                                       "appear under streamSettings.sockopt"));
    }

    const QJsonArray inbounds = config.value(QStringLiteral("inbounds")).toArray();
    if (inbounds.isEmpty())
        return failWith(message, QString::fromLatin1(kErrParam),
                        QStringLiteral("Config is missing inbounds"));

    // All three capture modes must keep socks/http inbounds (§1.1/§1.3 hard rule).
    for (const QString &tag : {QStringLiteral("socks"), QStringLiteral("http")}) {
        if (findInbound(inbounds, tag).isEmpty()) {
            return failWith(message, QString::fromLatin1(kErrParam),
                            QStringLiteral("Capture mode is missing the %1 inbound "
                                           "(a local entry point must remain if capture fails)")
                                .arg(tag));
        }
    }

    const QJsonArray outbounds = config.value(QStringLiteral("outbounds")).toArray();
    if (outbounds.isEmpty())
        return failWith(message, QString::fromLatin1(kErrParam),
                        QStringLiteral("Config is missing outbounds"));
    if (scanMalformedSockopt(QJsonValue(config))) {
        return failWith(message, QString::fromLatin1(kErrParam),
                        QStringLiteral("sockopt must be an object and its mark must be an integer"));
    }

    QList<QJsonValue> rawMarks;
    scanRawSockoptMarks(QJsonValue(config), &rawMarks);
    const int capturePort = CaptureMode::effectiveCapturePort(options);

    if (mode == CaptureMode::Tun) {
        // TUN: never inject any sockopt.mark; reject even non-numeric values.
        if (!rawMarks.isEmpty()) {
            return failWith(message, QString::fromLatin1(kErrParam),
                            QStringLiteral("TUN mode forbids injecting streamSettings.sockopt.mark "
                                           "(autoOutboundsInterface handles bypass)"));
        }
        const QJsonObject tun = findInbound(inbounds, QStringLiteral("tun-in"));
        if (tun.isEmpty())
            return failWith(message, QString::fromLatin1(kErrParam),
                            QStringLiteral("TUN config is missing the tag=tun-in inbound"));
        if (tun.value(QStringLiteral("protocol")).toString() != QLatin1String("tun")) {
            return failWith(message, QString::fromLatin1(kErrParam),
                            QStringLiteral("tun-in protocol must be tun"));
        }
        const QJsonObject settings = tun.value(QStringLiteral("settings")).toObject();
        const QJsonValue gateway = settings.value(QStringLiteral("gateway"));
        if (!gateway.isArray() || gateway.toArray().isEmpty()) {
            return failWith(message, QString::fromLatin1(kErrParam),
                            QStringLiteral("tun.settings.gateway must be a string array "
                                           "(xray rejects a plain string)"));
        }
        bool gatewayContainsRequested = false;
        for (const QJsonValue &element : gateway.toArray()) {
            if (!element.isString() || !CaptureRules::cidrValid(element.toString())) {
                return failWith(message, QString::fromLatin1(kErrParam),
                                QStringLiteral("tun.settings.gateway must be a string array"));
            }
            if (element.toString().trimmed() == options.tunGateway.trimmed())
                gatewayContainsRequested = true;
        }
        if (!gatewayContainsRequested) {
            return failWith(message, QString::fromLatin1(kErrParam),
                            QStringLiteral("tun.settings.gateway does not contain the requested %1")
                                .arg(options.tunGateway));
        }
        const QJsonValue autoTable = settings.value(QStringLiteral("autoSystemRoutingTable"));
        if (!autoTable.isArray() || autoTable.toArray().isEmpty()) {
            return failWith(message, QString::fromLatin1(kErrParam),
                            QStringLiteral("tun.settings.autoSystemRoutingTable must be a string array"));
        }
        for (const QJsonValue &element : autoTable.toArray()) {
            if (!element.isString() || !CaptureRules::cidrValid(element.toString())) {
                return failWith(message, QString::fromLatin1(kErrParam),
                                QStringLiteral("tun.settings.autoSystemRoutingTable contains an invalid element"));
            }
        }
        if (!settings.value(QStringLiteral("autoOutboundsInterface")).isString()) {
            return failWith(message, QString::fromLatin1(kErrParam),
                            QStringLiteral("tun.settings.autoOutboundsInterface must be a string"));
        }
        if (settings.value(QStringLiteral("autoOutboundsInterface")).toString()
            != options.tunOutboundsInterface) {
            return failWith(message, QString::fromLatin1(kErrParam),
                            QStringLiteral("tun.settings.autoOutboundsInterface does not match the request"));
        }
        if (!settings.value(QStringLiteral("autoSystemDnsToGateway")).isBool()) {
            return failWith(message, QString::fromLatin1(kErrParam),
                            QStringLiteral("tun.settings.autoSystemDnsToGateway must be a boolean"));
        }
        if (settings.value(QStringLiteral("autoSystemDnsToGateway")).toBool()
            != options.tunSystemDnsToGateway) {
            return failWith(message, QString::fromLatin1(kErrParam),
                            QStringLiteral("tun.settings.autoSystemDnsToGateway does not match the request"));
        }
        if (!settings.value(QStringLiteral("autoRoute")).isBool()
            || !settings.value(QStringLiteral("autoRoute")).toBool()) {
            return failWith(message, QString::fromLatin1(kErrParam),
                            QStringLiteral("tun.settings.autoRoute must be true"));
        }
        if (!isIntValue(settings.value(QStringLiteral("MTU")))
            || settings.value(QStringLiteral("MTU")).toInt() != options.tunMtu
            || options.tunMtu < 576 || options.tunMtu > 9000) {
            return failWith(message, QString::fromLatin1(kErrParam),
                            QStringLiteral("tun.settings.MTU must be 576..9000 and match the request"));
        }
        if (settings.value(QStringLiteral("name")).toString() != options.tunDevice) {
            return failWith(message, QString::fromLatin1(kErrParam),
                            QStringLiteral("tun.settings.name does not match the requested tunDevice"));
        }
        const QJsonValue dns = settings.value(QStringLiteral("dns"));
        if (!dns.isArray() || dns.toArray().isEmpty()) {
            return failWith(message, QString::fromLatin1(kErrParam),
                            QStringLiteral("tun.settings.dns must be a non-empty IP array"));
        }
        for (const QJsonValue &element : dns.toArray()) {
            if (!isIpLiteral(element)) {
                return failWith(message, QString::fromLatin1(kErrParam),
                                QStringLiteral("tun.settings.dns may only contain IP literals"));
            }
        }
        return QString();
    }

    // Transparent modes: every sockopt.mark (inbound and outbound) must be an
    // integer equal to the requested mark; every dialing outbound must carry it,
    // and blackhole must not.
    for (const QJsonValue &raw : rawMarks) {
        if (!isIntValue(raw) || static_cast<int>(raw.toDouble()) != options.mark) {
            return failWith(message, QString::fromLatin1(kErrParam),
                            QStringLiteral("sockopt.mark in config must be integer %1")
                                .arg(options.mark));
        }
    }
    for (const QJsonValue &value : outbounds) {
        const QJsonObject outbound = value.toObject();
        const QJsonObject sockopt =
            outbound.value(QStringLiteral("streamSettings")).toObject()
                .value(QStringLiteral("sockopt")).toObject();
        const bool blackhole =
            outbound.value(QStringLiteral("protocol")).toString()
            == QLatin1String("blackhole");
        if (blackhole) {
            if (sockopt.contains(QStringLiteral("mark"))) {
                return failWith(message, QString::fromLatin1(kErrParam),
                                QStringLiteral("blackhole outbound must not inject sockopt.mark"));
            }
            continue;
        }
        const QJsonValue mark = sockopt.value(QStringLiteral("mark"));
        if (!isIntValue(mark) || static_cast<int>(mark.toDouble()) != options.mark) {
            return failWith(message, QString::fromLatin1(kErrParam),
                            QStringLiteral("outbound \"%1\" is missing mark=%2 or has the wrong type")
                                .arg(outbound.value(QStringLiteral("tag")).toString())
                                .arg(options.mark));
        }
    }

    // TPROXY / REDIRECT
    const QString tag = mode == CaptureMode::Tproxy ? QStringLiteral("tproxy-in")
                                                    : QStringLiteral("redirect-in");
    const QJsonObject inbound = findInbound(inbounds, tag);
    if (inbound.isEmpty())
        return failWith(message, QString::fromLatin1(kErrParam),
                        QStringLiteral("Config is missing the tag=%1 transparent inbound").arg(tag));
    if (inbound.value(QStringLiteral("protocol")).toString()
        != QLatin1String("dokodemo-door")) {
        return failWith(message, QString::fromLatin1(kErrParam),
                        QStringLiteral("Transparent inbound protocol must be dokodemo-door"));
    }
    if (inbound.value(QStringLiteral("listen")).toString() != QLatin1String("0.0.0.0")) {
        return failWith(message, QString::fromLatin1(kErrParam),
                        QStringLiteral("Transparent inbound listen must be 0.0.0.0"));
    }
    if (!isIntValue(inbound.value(QStringLiteral("port")))
        || static_cast<int>(inbound.value(QStringLiteral("port")).toDouble()) != capturePort) {
        return failWith(message, QString::fromLatin1(kErrParam),
                        QStringLiteral("Transparent inbound port must be the effective port %1")
                                      .arg(capturePort));
    }
    const QJsonObject settings = inbound.value(QStringLiteral("settings")).toObject();
    if (settings.size() != 2 || !settings.contains(QStringLiteral("network"))
        || !settings.contains(QStringLiteral("followRedirect"))) {
        return failWith(message, QString::fromLatin1(kErrParam),
                        QStringLiteral("Transparent inbound settings must contain exactly "
                                       "network and followRedirect"));
    }
    const QString expectedNetwork = mode == CaptureMode::Tproxy ? QStringLiteral("tcp,udp")
                                                               : QStringLiteral("tcp");
    if (settings.value(QStringLiteral("network")).toString() != expectedNetwork) {
        return failWith(message, QString::fromLatin1(kErrParam),
                        QStringLiteral("Transparent inbound settings.network must be %1")
                                      .arg(expectedNetwork));
    }
    if (!settings.value(QStringLiteral("followRedirect")).isBool()
        || !settings.value(QStringLiteral("followRedirect")).toBool()) {
        return failWith(message, QString::fromLatin1(kErrParam),
                        QStringLiteral("Transparent inbound settings.followRedirect must be true"));
    }
    const QJsonObject sockopt =
        inbound.value(QStringLiteral("streamSettings")).toObject()
            .value(QStringLiteral("sockopt")).toObject();
    const QString expectedTproxy = mode == CaptureMode::Tproxy ? QStringLiteral("tproxy")
                                                              : QStringLiteral("redirect");
    if (sockopt.value(QStringLiteral("tproxy")).toString() != expectedTproxy) {
        return failWith(message, QString::fromLatin1(kErrParam),
                        QStringLiteral("Transparent inbound streamSettings.sockopt.tproxy must be %1")
                                      .arg(expectedTproxy));
    }
    return QString();
}

QString validateXrayPathString(const QString &path, QString *message)
{
    if (path.isEmpty())
        return failWith(message, QString::fromLatin1(kErrParam),
                        QStringLiteral("xrayPath must not be empty"));
    // Rule 1: absolute path, no NUL, no "~", no relative segments.
    if (!path.startsWith(QLatin1Char('/')))
        return failWith(message, QString::fromLatin1(kErrParam),
                        QStringLiteral("xrayPath must be an absolute path"));
    if (path.contains(QChar(0)) || path.contains(QLatin1Char('~')))
        return failWith(message, QString::fromLatin1(kErrParam),
                        QStringLiteral("xrayPath contains illegal characters"));
    const QStringList segments = path.split(QLatin1Char('/'), Qt::SkipEmptyParts);
    for (const QString &segment : segments) {
        if (segment == QLatin1String(".") || segment == QLatin1String(".."))
            return failWith(message, QString::fromLatin1(kErrParam),
                            QStringLiteral("xrayPath must not contain . or .. segments"));
    }
    // Rule 4: canonical parent directory whitelist (trailing '/' prevents /usr/bin-evil/).
    const QFileInfo info(path);
    QString parent = info.absolutePath();
    if (!parent.endsWith(QLatin1Char('/')))
        parent.append(QLatin1Char('/'));
    for (const QString &allowed : kXrayPathWhitelist) {
        if (parent == allowed)
            return QString();
    }
    return failWith(message, QString::fromLatin1(kErrParam),
                    QStringLiteral("xrayPath must be under a whitelisted directory "
                                   "(/usr/bin, /usr/libexec, /usr/local/bin, "
                                   "/usr/local/libexec, "
                                   "/opt/xraya/bin)"));
}

bool containsSettingsTproxy(const QJsonObject &config)
{
    return scanSettingsTproxy(config, false);
}

QList<int> collectSockoptMarks(const QJsonObject &config)
{
    QList<int> marks;
    scanSockoptMarks(config, &marks);
    return marks;
}

} // namespace CaptureIpc
