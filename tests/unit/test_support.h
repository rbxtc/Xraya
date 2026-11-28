#pragma once
//
// 测试公共辅助（无业务依赖，永远可以编译）
//
// 提供：
//   · 测试数据文件的绝对路径（不依赖进程当前目录，因此 ctest 从任何地方跑都对）
//   · xray 二进制探测（用于 config 的 -test 校验）
//   · 递归查找 JSON 键（用于断言"某个字段在整份配置里压根不存在"）
//

#include <QByteArray>
#include <QFile>
#include <QJsonArray>
#include <QJsonObject>
#include <QJsonValue>
#include <QString>
#include <QStringList>

namespace XrayaTestSupport {

// 由 CMake 通过 target_compile_definitions 注入，值为仓库根目录。
inline QString sourceDir()
{
#ifdef XRAYA_TEST_SOURCE_DIR
    return QString::fromUtf8(XRAYA_TEST_SOURCE_DIR);
#else
    return QString();
#endif
}

// tests/data/<fileName> 的绝对路径
inline QString dataFile(const QString &fileName)
{
    return sourceDir() + QStringLiteral("/tests/data/") + fileName;
}

// 读取整份文件（失败返回空 QByteArray，调用方可据此 QSKIP 而不是假通过）
inline QByteArray readAll(const QString &absPath)
{
    QFile f(absPath);
    if (!f.open(QIODevice::ReadOnly)) {
        return QByteArray();
    }
    return f.readAll();
}

// 读取 UTF-8 文本并保留原始字节语义（fixture 里含 emoji，绝不能走 latin1）
inline QString readText(const QString &absPath)
{
    return QString::fromUtf8(readAll(absPath));
}

// xray 二进制路径。本轮先硬编码；不存在时由用例 QSKIP。
inline QString xrayBinary()
{
    return QStringLiteral("/usr/bin/xray");
}

// 在任意 JSON 值里递归查找某个键（大小写敏感）。
// 用途：断言"配置里绝对不出现 allowInsecure 这类字段" —— 必须递归，
//      只看 outbounds[0] 顶层会漏掉 tlsSettings / realitySettings / hysteriaSettings 里的写法。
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

// 收集某个键在整份 JSON 里出现的所有值（用于断言 allowInsecure 不是"写了 false"而是"根本没写"）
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

// 遍历 JSON 里所有字符串值，找是否含有某个子串（用于"凭据不得出现在某处"这类断言）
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
