#include "OfflineGeoDb.h"

#include <QAbstractSocket>
#include <QFile>
#include <QHash>
#include <QTextStream>

#include <algorithm>
#include <utility>

namespace {

QString unquote(QString value)
{
    value = value.trimmed();
    if (value.size() >= 2 && value.startsWith(QLatin1Char('"')) && value.endsWith(QLatin1Char('"')))
        value = value.mid(1, value.size() - 2);
    return value.trimmed();
}

bool parseIpv4(const QString &text, quint32 *out)
{
    QHostAddress address(text);
    if (address.protocol() != QAbstractSocket::IPv4Protocol)
        return false;
    *out = address.toIPv4Address();
    return true;
}

bool readVarint(const QByteArray &data, int *pos, quint64 *value)
{
    quint64 result = 0;
    int shift = 0;
    while (*pos < data.size() && shift <= 63) {
        const quint8 byte = static_cast<quint8>(data.at(*pos));
        ++(*pos);
        result |= static_cast<quint64>(byte & 0x7F) << shift;
        if ((byte & 0x80) == 0) {
            *value = result;
            return true;
        }
        shift += 7;
    }
    return false;
}

bool skipField(const QByteArray &data, int *pos, int wireType)
{
    switch (wireType) {
    case 0: {
        quint64 ignored = 0;
        return readVarint(data, pos, &ignored);
    }
    case 1:
        *pos += 8;
        return *pos <= data.size();
    case 2: {
        quint64 length = 0;
        if (!readVarint(data, pos, &length))
            return false;
        *pos += static_cast<int>(length);
        return *pos <= data.size();
    }
    case 5:
        *pos += 4;
        return *pos <= data.size();
    default:
        return false;
    }
}

QString countryDisplayName(const QString &code)
{
    static const QHash<QString, QString> names = {
        {QStringLiteral("CN"), QStringLiteral("中国")},
        {QStringLiteral("HK"), QStringLiteral("中国香港")},
        {QStringLiteral("TW"), QStringLiteral("中国台湾")},
        {QStringLiteral("JP"), QStringLiteral("日本")},
        {QStringLiteral("KR"), QStringLiteral("韩国")},
        {QStringLiteral("SG"), QStringLiteral("新加坡")},
        {QStringLiteral("US"), QStringLiteral("美国")},
        {QStringLiteral("GB"), QStringLiteral("英国")},
        {QStringLiteral("DE"), QStringLiteral("德国")},
        {QStringLiteral("FR"), QStringLiteral("法国")},
        {QStringLiteral("NL"), QStringLiteral("荷兰")},
        {QStringLiteral("RU"), QStringLiteral("俄罗斯")},
        {QStringLiteral("AU"), QStringLiteral("澳大利亚")},
        {QStringLiteral("CA"), QStringLiteral("加拿大")},
        {QStringLiteral("IN"), QStringLiteral("印度")},
        {QStringLiteral("TR"), QStringLiteral("土耳其")},
    };
    const QString upper = code.toUpper();
    return names.value(upper, upper);
}

struct ParsedCidr
{
    QByteArray ip;
    quint32 prefix = 0;
};

QVector<ParsedCidr> parseCidrs(const QByteArray &data)
{
    QVector<ParsedCidr> out;
    int pos = 0;
    while (pos < data.size()) {
        quint64 tag = 0;
        if (!readVarint(data, &pos, &tag))
            break;
        const int field = static_cast<int>(tag >> 3);
        const int wire = static_cast<int>(tag & 7);
        if (field == 1 && wire == 2) {
            quint64 length = 0;
            if (!readVarint(data, &pos, &length) || length > static_cast<quint64>(data.size() - pos))
                break;
            ParsedCidr cidr;
            cidr.ip = data.mid(pos, static_cast<int>(length));
            pos += static_cast<int>(length);
            out.append(cidr);
        } else if (field == 2 && wire == 0) {
            quint64 prefix = 0;
            if (!readVarint(data, &pos, &prefix))
                break;
            if (!out.isEmpty())
                out.last().prefix = static_cast<quint32>(prefix);
        } else if (!skipField(data, &pos, wire)) {
            break;
        }
    }
    return out;
}

} // namespace

bool OfflineGeoDb::load(const QString &csvPath, QString *error)
{
    if (csvPath.trimmed().isEmpty()) {
        if (error)
            *error = QStringLiteral("未配置离线 GeoIP 库路径");
        return false;
    }
    if (m_loaded && m_path == csvPath)
        return true;

    QFile file(csvPath);
    if (!file.open(QIODevice::ReadOnly | QIODevice::Text)) {
        if (error)
            *error = QStringLiteral("无法打开 %1").arg(csvPath);
        return false;
    }

    QVector<Range> ranges;
    QTextStream stream(&file);
    stream.setEncoding(QStringConverter::Utf8);
    while (!stream.atEnd()) {
        const QString line = stream.readLine().trimmed();
        if (line.isEmpty() || line.startsWith(QLatin1Char('#')))
            continue;
        const QStringList parts = line.split(QLatin1Char(','));
        if (parts.size() < 4)
            continue;
        Range range;
        if (!parseIpv4(unquote(parts.at(0)), &range.start)
            || !parseIpv4(unquote(parts.at(1)), &range.end))
            continue;
        range.code = unquote(parts.at(2)).toUpper();
        range.name = unquote(parts.mid(3).join(QLatin1Char(',')));
        if (range.code.isEmpty() && range.name.isEmpty())
            continue;
        ranges.append(range);
    }
    if (ranges.isEmpty()) {
        if (error)
            *error = QStringLiteral("离线 GeoIP 库为空或格式不兼容：%1").arg(csvPath);
        return false;
    }

    std::sort(ranges.begin(), ranges.end(),
              [](const Range &a, const Range &b) { return a.start < b.start; });
    m_ranges = std::move(ranges);
    m_path = csvPath;
    m_loaded = true;
    return true;
}

bool OfflineGeoDb::loadGeoipDat(const QString &datPath, QString *error)
{
    if (datPath.trimmed().isEmpty()) {
        if (error)
            *error = QStringLiteral("未配置 geoip.dat 路径");
        return false;
    }
    QFile file(datPath);
    if (!file.open(QIODevice::ReadOnly)) {
        if (error)
            *error = QStringLiteral("无法打开 %1").arg(datPath);
        return false;
    }
    const QByteArray data = file.readAll();
    if (data.size() < 8) {
        if (error)
            *error = QStringLiteral("geoip.dat 内容异常（%1 字节）").arg(data.size());
        return false;
    }

    QVector<Range> ranges;
    int pos = 0;
    while (pos < data.size()) {
        quint64 tag = 0;
        if (!readVarint(data, &pos, &tag))
            break;
        const int field = static_cast<int>(tag >> 3);
        const int wire = static_cast<int>(tag & 7);
        if (field != 1 || wire != 2) {
            if (!skipField(data, &pos, wire))
                break;
            continue;
        }
        quint64 entryLength = 0;
        if (!readVarint(data, &pos, &entryLength)
            || entryLength > static_cast<quint64>(data.size() - pos))
            break;
        const QByteArray entry = data.mid(pos, static_cast<int>(entryLength));
        pos += static_cast<int>(entryLength);

        QString code;
        QVector<ParsedCidr> cidrs;
        int entryPos = 0;
        while (entryPos < entry.size()) {
            quint64 entryTag = 0;
            if (!readVarint(entry, &entryPos, &entryTag))
                break;
            const int entryField = static_cast<int>(entryTag >> 3);
            const int entryWire = static_cast<int>(entryTag & 7);
            if (entryField == 1 && entryWire == 2) {
                quint64 length = 0;
                if (!readVarint(entry, &entryPos, &length)
                    || length > static_cast<quint64>(entry.size() - entryPos))
                    break;
                code = QString::fromLatin1(entry.mid(entryPos, static_cast<int>(length)));
                entryPos += static_cast<int>(length);
            } else if (entryField == 2 && entryWire == 2) {
                quint64 length = 0;
                if (!readVarint(entry, &entryPos, &length)
                    || length > static_cast<quint64>(entry.size() - entryPos))
                    break;
                cidrs.append(parseCidrs(entry.mid(entryPos, static_cast<int>(length))));
                entryPos += static_cast<int>(length);
            } else if (!skipField(entry, &entryPos, entryWire)) {
                break;
            }
        }
        if (code.isEmpty())
            continue;
        const QString display = countryDisplayName(code);
        for (const ParsedCidr &cidr : std::as_const(cidrs)) {
            if (cidr.ip.size() != 4 || cidr.prefix > 32)
                continue;
            const quint32 start =
                (static_cast<quint32>(static_cast<quint8>(cidr.ip.at(0))) << 24)
                | (static_cast<quint32>(static_cast<quint8>(cidr.ip.at(1))) << 16)
                | (static_cast<quint32>(static_cast<quint8>(cidr.ip.at(2))) << 8)
                | static_cast<quint32>(static_cast<quint8>(cidr.ip.at(3)));
            const quint32 hostBits = 32 - cidr.prefix;
            const quint32 end = hostBits == 32 ? 0xFFFFFFFFu : (start | ((1u << hostBits) - 1u));
            Range range;
            range.start = start;
            range.end = end;
            range.code = code.toUpper();
            range.name = display;
            ranges.append(range);
        }
    }
    if (ranges.isEmpty()) {
        if (error)
            *error = QStringLiteral("geoip.dat 中没有可用的 IPv4 段：%1").arg(datPath);
        return false;
    }

    std::sort(ranges.begin(), ranges.end(),
              [](const Range &a, const Range &b) { return a.start < b.start; });
    m_ranges = std::move(ranges);
    m_path = datPath;
    m_loaded = true;
    return true;
}

OfflineGeoDb::Lookup OfflineGeoDb::lookup(const QHostAddress &address) const
{
    Lookup result;
    if (!m_loaded || address.protocol() != QAbstractSocket::IPv4Protocol)
        return result;
    const quint32 ip = address.toIPv4Address();

    int low = 0;
    int high = m_ranges.size() - 1;
    int candidate = -1;
    while (low <= high) {
        const int mid = low + (high - low) / 2;
        if (m_ranges.at(mid).start <= ip) {
            candidate = mid;
            low = mid + 1;
        } else {
            high = mid - 1;
        }
    }
    if (candidate < 0)
        return result;
    const Range &range = m_ranges.at(candidate);
    if (ip > range.end)
        return result;
    result.ok = true;
    result.regionCode = range.code;
    result.countryName = range.name;
    return result;
}
