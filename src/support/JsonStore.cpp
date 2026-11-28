#include "JsonStore.h"

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonParseError>
#include <QSaveFile>

namespace {

// 文件权限：只给 owner 读写。订阅 URL 与节点密码都在里面。
void lockDown(const QString &path)
{
    if (QFileInfo::exists(path)) {
        QFile::setPermissions(path, QFileDevice::ReadOwner | QFileDevice::WriteOwner);
    }
}

// 统一的中文错误文案。带上路径便于用户自己去救文件。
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
        // 首次启动的正常情况：不是错误，返回 null 文档让调用方用默认值。
        return QJsonDocument();
    }

    if (!file.open(QIODevice::ReadOnly)) {
        return std::unexpected(QStringLiteral("无法读取 %1：%2").arg(path, file.errorString()));
    }

    const QByteArray raw = file.readAll();
    file.close();

    // 空文件（0 字节）：mkpath 之后被意外创建、或上电时写了一半。
    // 按"损坏"处理并保留证据文件，而不是静默当成空数据 —— 后者会让用户在
    // 毫不知情的情况下丢掉下一次保存前的全部数据。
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
        // 保留证据：改名而不是删除。用户/qa 能拿它去 jq 看看到底坏在哪。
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
    // 父目录可能还不存在（首次保存 profiles.json 时 dataDir 已建，但
    // config/ 之类的子目录未必）。QSaveFile 不会替我们建父目录。
    const QFileInfo info(path);
    const QString parent = info.absolutePath();
    if (!parent.isEmpty() && !QDir().mkpath(parent)) {
        return std::unexpected(errOpen(path));
    }

    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly)) {
        return std::unexpected(QStringLiteral("%1：%2").arg(errOpen(path), file.errorString()));
    }

    // 项目里的数据文件是给人看的（用户要能 jq 一眼看清），所以用 Indented；
    // 换行用 Qt 默认（'\n'），保证跨平台 diff 干净。
    const QByteArray bytes = doc.toJson(QJsonDocument::Indented);
    if (file.write(bytes) != bytes.size()) {
        file.cancelWriting();
        return std::unexpected(QStringLiteral("%1：写入不完整").arg(errOpen(path)));
    }

    // commit() = flush + fsync + rename。返回 false 时临时文件会被自动删除，
    // 原文件保持旧内容不变 —— 这正是我们要的"要么全新、要么全旧"。
    if (!file.commit()) {
        return std::unexpected(QStringLiteral("%1：%2").arg(errOpen(path), file.errorString()));
    }

    // QSaveFile 会把临时文件的权限带过来（Qt 内部以 0600 建临时文件），
    // 但仍显式设一次：不同 Qt 版本/文件系统上的继承行为不完全一致。
    lockDown(path);
    return {};
}

void backup(const QString &path)
{
    if (!QFileInfo::exists(path)) {
        return;
    }
    const QString bak = path + QStringLiteral(".bak");
    // 只保 1 份：先删旧的再复制，避免 QFile::copy 因目标已存在而失败。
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
        return QJsonObject();  // 不存在 → 空对象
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
