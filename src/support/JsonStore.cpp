#include "JsonStore.h"

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonParseError>
#include <QSaveFile>

namespace {

void lockDown(const QString &path)
{
    if (QFileInfo::exists(path)) {
        QFile::setPermissions(path, QFileDevice::ReadOwner | QFileDevice::WriteOwner);
    }
}

QString errOpen(const QString &path)
{
    return QStringLiteral("无法写入 %1").arg(path);
}

QString errRename(const QString &path)
{
    return QStringLiteral("文件损坏且无法改名备份：%1").arg(path);
}

} // namespace

namespace JsonStore {

std::expected<QJsonDocument, QString> load(const QString &path)
{
    QFile file(path);
    if (!file.exists()) {
        return QJsonDocument();
    }

    if (!file.open(QIODevice::ReadOnly)) {
        return std::unexpected(QStringLiteral("无法读取 %1：%2").arg(path, file.errorString()));
    }

    const QByteArray raw = file.readAll();
    file.close();

    if (raw.trimmed().isEmpty()) {
        const QString corrupt = path + QStringLiteral(".corrupt-")
            + QString::number(QDateTime::currentSecsSinceEpoch());
        if (!QFile::rename(path, corrupt)) {
            return std::unexpected(errRename(path));
        }
        return std::unexpected(QStringLiteral("%1 是空文件，已改名备份为 .corrupt").arg(path));
    }

    QJsonParseError parseError{};
    const QJsonDocument doc = QJsonDocument::fromJson(raw, &parseError);
    if (parseError.error != QJsonParseError::NoError) {
        const QString corrupt = path + QStringLiteral(".corrupt-")
            + QString::number(QDateTime::currentSecsSinceEpoch());
        if (!QFile::rename(path, corrupt)) {
            return std::unexpected(errRename(path));
        }
        return std::unexpected(
            QStringLiteral("%1 解析失败（偏移 %2：%3），已改名备份为 .corrupt")
                .arg(path)
                .arg(parseError.offset)
                .arg(parseError.errorString()));
    }

    return doc;
}

std::expected<void, QString> save(const QString &path, const QJsonDocument &doc)
{
    const QFileInfo info(path);
    const QString parent = info.absolutePath();
    if (!parent.isEmpty() && !QDir().mkpath(parent)) {
        return std::unexpected(errOpen(path));
    }

    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly)) {
        return std::unexpected(QStringLiteral("%1：%2").arg(errOpen(path), file.errorString()));
    }

    const QByteArray bytes = doc.toJson(QJsonDocument::Indented);
    if (file.write(bytes) != bytes.size()) {
        file.cancelWriting();
        return std::unexpected(QStringLiteral("%1：写入不完整").arg(errOpen(path)));
    }

    if (!file.commit()) {
        return std::unexpected(QStringLiteral("%1：%2").arg(errOpen(path), file.errorString()));
    }

    lockDown(path);
    return {};
}

void backup(const QString &path)
{
    if (!QFileInfo::exists(path)) {
        return;
    }
    const QString bak = path + QStringLiteral(".bak");
    QFile::remove(bak);
    if (QFile::copy(path, bak)) {
        lockDown(bak);
    }
}

std::expected<QJsonObject, QString> readObject(const QString &path)
{
    auto doc = load(path);
    if (!doc) {
        return std::unexpected(doc.error());
    }
    if (doc->isNull()) {
        return QJsonObject();
    }
    if (!doc->isObject()) {
        return std::unexpected(QStringLiteral("%1 的顶层不是 JSON 对象").arg(path));
    }
    return doc->object();
}

std::expected<QJsonArray, QString> readArray(const QString &path)
{
    auto doc = load(path);
    if (!doc) {
        return std::unexpected(doc.error());
    }
    if (doc->isNull()) {
        return QJsonArray();
    }
    if (!doc->isArray()) {
        return std::unexpected(QStringLiteral("%1 的顶层不是 JSON 数组").arg(path));
    }
    return doc->array();
}

std::expected<void, QString> writeObject(const QString &path, const QJsonObject &object)
{
    return save(path, QJsonDocument(object));
}

std::expected<void, QString> writeArray(const QString &path, const QJsonArray &array)
{
    return save(path, QJsonDocument(array));
}

} // namespace JsonStore
