#pragma once

#include <QByteArray>
#include <QFile>
#include <QJsonArray>
#include <QJsonObject>
#include <QJsonValue>
#include <QString>
#include <QStringList>

namespace XrayaTestSupport {

inline QString sourceDir()
{
#ifdef XRAYA_TEST_SOURCE_DIR
    return QString::fromUtf8(XRAYA_TEST_SOURCE_DIR);
#else
    return QString();
#endif
}

inline QString dataFile(const QString &fileName)
{
    return sourceDir() + QStringLiteral("/tests/data/") + fileName;
}

inline QByteArray readAll(const QString &absPath)
{
    QFile f(absPath);
    if (!f.open(QIODevice::ReadOnly)) {
        return QByteArray();
    }
    return f.readAll();
}

inline QString readText(const QString &absPath)
{
    return QString::fromUtf8(readAll(absPath));
}

inline QString xrayBinary()
{
    return QStringLiteral("/usr/bin/xray");
}

inline bool jsonContainsKey(const QJsonValue &value, const QString &key)
{
    if (value.isObject()) {
        const QJsonObject obj = value.toObject();
        for (auto it = obj.constBegin(); it != obj.constEnd(); ++it) {
            if (it.key() == key) {
                return true;
            }
            if (jsonContainsKey(it.value(), key)) {
                return true;
            }
        }
        return false;
    }
    if (value.isArray()) {
        const QJsonArray arr = value.toArray();
        for (const QJsonValue &item : arr) {
            if (jsonContainsKey(item, key)) {
                return true;
            }
        }
    }
    return false;
}

inline void collectJsonValues(const QJsonValue &value, const QString &key, QJsonValue::Type type,
                              QList<QJsonValue> *out)
{
    if (value.isObject()) {
        const QJsonObject obj = value.toObject();
        for (auto it = obj.constBegin(); it != obj.constEnd(); ++it) {
            if (it.key() == key && it.value().type() == type) {
                out->append(it.value());
            }
            collectJsonValues(it.value(), key, type, out);
        }
        return;
    }
    if (value.isArray()) {
        const QJsonArray arr = value.toArray();
        for (const QJsonValue &item : arr) {
            collectJsonValues(item, key, type, out);
        }
    }
}

inline QStringList allStringValues(const QJsonValue &value)
{
    QStringList out;
    if (value.isString()) {
        out << value.toString();
        return out;
    }
    if (value.isObject()) {
        const QJsonObject obj = value.toObject();
        for (auto it = obj.constBegin(); it != obj.constEnd(); ++it) {
            out << allStringValues(it.value());
        }
        return out;
    }
    if (value.isArray()) {
        const QJsonArray arr = value.toArray();
        for (const QJsonValue &item : arr) {
            out << allStringValues(item);
        }
    }
    return out;
}

} // namespace XrayaTestSupport
