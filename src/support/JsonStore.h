#pragma once
//
// JsonStore —— 全部 JSON 持久化的唯一落盘通道（CONTRACT §9、T03）
//
// 三条硬要求，任何一条漏掉都会变成"用户的节点列表突然全没了"：
//
//   ① **原子写**：用 QSaveFile（Qt 内部 = 写临时文件 → fsync → rename）。
//      自己写 tmp+rename 的话，漏掉 fsync 会在断电后留下 0 字节文件；
//      QSaveFile 已经把「写完才 commit」和「commit 失败自动删临时文件」做对了。
//   ② **权限 0600**：profiles.json / subscriptions.json / settings.json 里
//      含订阅 URL（带 token）与节点密码，绝不能被同机其它用户读到。
//   ③ **损坏不崩溃**：读到坏 JSON 时把原文件改名成 <name>.corrupt-<ts> 保留证据，
//      然后返回错误 —— 调用方按"空数据继续"，用户还能手动救回旧文件。
//
// 为什么用 std::expected 而不是 bool + 出参：项目是 C++23，调用方最常写的是
//   `if (auto r = JsonStore::load(p); !r) { log(r.error()); }`
// 比传两个出参（doc + errMsg）更难写错。
//

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QString>

#include <expected>

namespace JsonStore {

// —— 主接口 ——

// 读取并解析。文件不存在 → 返回 QJsonDocument()（null）且**不算错误**
// （首次启动的正常路径，调用方据此用默认值）。
// 文件存在但 JSON 非法 → 改名 .corrupt-<ts> 后返回 unexpected。
std::expected<QJsonDocument, QString> load(const QString &path);

// 原子保存。自动建父目录，落盘后 chmod 0600。
// doc 为 null 时写 "null" —— 调用方应避免这种用法，这里不额外拦。
std::expected<void, QString> save(const QString &path, const QJsonDocument &doc);

// 把 path 复制成 <path>.bak（覆盖旧备份，只保 1 份）。文件不存在时静默返回。
void backup(const QString &path);

// —— 便捷封装（直接拿到对象/数组，省掉调用方的 isObject 判断）——

std::expected<QJsonObject, QString> readObject(const QString &path);
std::expected<QJsonArray, QString> readArray(const QString &path);

std::expected<void, QString> writeObject(const QString &path, const QJsonObject &object);
std::expected<void, QString> writeArray(const QString &path, const QJsonArray &array);

} // namespace JsonStore
