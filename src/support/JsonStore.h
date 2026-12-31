#pragma once
//
// Atomic JSON read/write helpers with corruption quarantine.

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QString>

#include <expected>

namespace JsonStore {

std::expected<QJsonDocument, QString> load(const QString &path);

std::expected<void, QString> save(const QString &path, const QJsonDocument &doc);

std::expected<void, QString> backup(const QString &path);
std::expected<void, QString> saveWithBackup(const QString &path, const QJsonDocument &doc);

std::expected<QJsonObject, QString> readObject(const QString &path);
std::expected<QJsonArray, QString> readArray(const QString &path);

std::expected<void, QString> writeObject(const QString &path, const QJsonObject &object);
std::expected<void, QString> writeArray(const QString &path, const QJsonArray &array);

} // namespace JsonStore
