#include "RoutingRule.h"

#include "JsonStore.h"
#include "Paths.h"

#include <QAbstractSocket>
#include <QFileInfo>
#include <QHostAddress>
#include <QJsonArray>
#include <QSet>
#include <QUuid>

#include <utility>

namespace {

QString defaultPath()
{
    return Paths::dataDir() + QStringLiteral("/routing-rules.json");
}

bool portValueValid(const QString &value)
{
    const QStringList parts = value.split(QLatin1Char('-'));
    if (parts.size() > 2)
        return false;
    for (const QString &part : parts) {
        bool ok = false;
        const int port = part.trimmed().toInt(&ok);
        if (!ok || port < 1 || port > 65535)
            return false;
    }
    if (parts.size() == 2 && parts.at(0).trimmed().toInt() > parts.at(1).trimmed().toInt())
        return false;
    return true;
}

bool ipValueValid(const QString &value)
{
    if (value.contains(QLatin1Char('/'))) {
        const QStringList parts = value.split(QLatin1Char('/'));
        if (parts.size() != 2)
            return false;
        QHostAddress address(parts.at(0));
        if (address.isNull())
            return false;
        bool ok = false;
        const int prefix = parts.at(1).toInt(&ok);
        const int maxPrefix =
            address.protocol() == QAbstractSocket::IPv4Protocol ? 32 : 128;
        return ok && prefix >= 0 && prefix <= maxPrefix;
    }
    return !QHostAddress(value).isNull();
}

QJsonObject rulesToJson(const QVector<RoutingRule> &rules)
{
    QJsonArray array;
    for (const RoutingRule &rule : rules)
        array.append(rule.toJson());
    QJsonObject root;
    root.insert(QStringLiteral("schemaVersion"), 1);
    root.insert(QStringLiteral("rules"), array);
    return root;
}

bool writeRulesFile(const QString &path, const QVector<RoutingRule> &rules,
                    bool backupExisting, QString *error)
{
    const QJsonDocument document(rulesToJson(rules));
    const auto result = backupExisting ? JsonStore::saveWithBackup(path, document)
                                       : JsonStore::save(path, document);
    if (!result) {
        if (error)
            *error = result.error();
        return false;
    }
    if (error)
        error->clear();
    return true;
}

} // namespace

QString RoutingRule::kindKey(RoutingRuleKind kind)
{
    switch (kind) {
    case RoutingRuleKind::DomainSuffix: return QStringLiteral("domain-suffix");
    case RoutingRuleKind::DomainKeyword: return QStringLiteral("domain-keyword");
    case RoutingRuleKind::IpCidr: return QStringLiteral("ip-cidr");
    case RoutingRuleKind::Port: return QStringLiteral("port");
    case RoutingRuleKind::GeoSite: return QStringLiteral("geosite");
    case RoutingRuleKind::GeoIp: return QStringLiteral("geoip");
    }
    return QStringLiteral("domain-suffix");
}

RoutingRuleKind RoutingRule::kindFromKey(const QString &key)
{
    if (key == QLatin1String("domain-keyword"))
        return RoutingRuleKind::DomainKeyword;
    if (key == QLatin1String("ip-cidr"))
        return RoutingRuleKind::IpCidr;
    if (key == QLatin1String("port"))
        return RoutingRuleKind::Port;
    if (key == QLatin1String("geosite"))
        return RoutingRuleKind::GeoSite;
    if (key == QLatin1String("geoip"))
        return RoutingRuleKind::GeoIp;
    return RoutingRuleKind::DomainSuffix;
}

QString RoutingRule::targetKey(RoutingRuleTarget target)
{
    switch (target) {
    case RoutingRuleTarget::Proxy: return QStringLiteral("proxy");
    case RoutingRuleTarget::Direct: return QStringLiteral("direct");
    case RoutingRuleTarget::Block: return QStringLiteral("block");
    }
    return QStringLiteral("proxy");
}

RoutingRuleTarget RoutingRule::targetFromKey(const QString &key)
{
    if (key == QLatin1String("direct"))
        return RoutingRuleTarget::Direct;
    if (key == QLatin1String("block"))
        return RoutingRuleTarget::Block;
    return RoutingRuleTarget::Proxy;
}

QString RoutingRule::kindLabel(RoutingRuleKind kind)
{
    switch (kind) {
    case RoutingRuleKind::DomainSuffix: return QStringLiteral("域名后缀");
    case RoutingRuleKind::DomainKeyword: return QStringLiteral("域名关键字");
    case RoutingRuleKind::IpCidr: return QStringLiteral("IP / CIDR");
    case RoutingRuleKind::Port: return QStringLiteral("端口");
    case RoutingRuleKind::GeoSite: return QStringLiteral("GeoSite");
    case RoutingRuleKind::GeoIp: return QStringLiteral("GeoIP");
    }
    return QStringLiteral("域名后缀");
}

QString RoutingRule::targetLabel(RoutingRuleTarget target)
{
    switch (target) {
    case RoutingRuleTarget::Proxy: return QStringLiteral("代理");
    case RoutingRuleTarget::Direct: return QStringLiteral("直连");
    case RoutingRuleTarget::Block: return QStringLiteral("拦截");
    }
    return QStringLiteral("代理");
}

QString RoutingRule::summary() const
{
    return QStringLiteral("%1 %2 → %3")
        .arg(kindLabel(kind), value, targetLabel(target));
}

QJsonObject RoutingRule::toJson() const
{
    QJsonObject object;
    object.insert(QStringLiteral("id"), id);
    object.insert(QStringLiteral("kind"), kindKey(kind));
    object.insert(QStringLiteral("value"), value);
    object.insert(QStringLiteral("target"), targetKey(target));
    object.insert(QStringLiteral("enabled"), enabled);
    return object;
}

RoutingRule RoutingRule::fromJson(const QJsonObject &object)
{
    RoutingRule rule;
    rule.id = object.value(QStringLiteral("id")).toString();
    rule.kind = kindFromKey(object.value(QStringLiteral("kind")).toString());
    rule.value = object.value(QStringLiteral("value")).toString();
    rule.target = targetFromKey(object.value(QStringLiteral("target")).toString());
    rule.enabled = object.value(QStringLiteral("enabled")).toBool(true);
    return rule;
}

RoutingRuleStore &RoutingRuleStore::shared()
{
    static RoutingRuleStore store;
    if (!store.m_loadAttempted)
        store.load();
    return store;
}

RoutingRuleStore::RoutingRuleStore(const QString &filePath, QObject *parent)
    : QObject(parent)
    , m_filePath(filePath.isEmpty() ? defaultPath() : filePath)
{
}

QString RoutingRuleStore::filePath() const
{
    return m_filePath;
}

bool RoutingRuleStore::load()
{
    m_loadAttempted = true;
    m_lastError.clear();
    auto result = JsonStore::readObject(m_filePath);
    if (!result) {
        const QString primaryError = result.error();
        const QString backupPath = m_filePath + QStringLiteral(".bak");
        if (QFileInfo::exists(backupPath)) {
            auto backup = JsonStore::readObject(backupPath);
            if (backup) {
                const QVector<RoutingRule> recovered = parseRules(*backup);
                QString writeError;
                if (writeRulesFile(m_filePath, recovered, false, &writeError)) {
                    m_rules = recovered;
                    m_loaded = true;
                    m_lastError.clear();
                    emit changed();
                    return true;
                }
                m_lastError =
                    QStringLiteral("%1; backup recovery failed: %2").arg(primaryError, writeError);
            } else {
                m_lastError =
                    QStringLiteral("%1; backup read failed: %2").arg(primaryError, backup.error());
            }
        } else {
            m_lastError = QStringLiteral("%1; backup file does not exist").arg(primaryError);
        }
        m_loaded = false;
        return false;
    }
    m_rules = parseRules(*result);
    m_loaded = true;
    m_lastError.clear();
    emit changed();
    return true;
}

QVector<RoutingRule> RoutingRuleStore::parseRules(const QJsonObject &root) const
{
    QVector<RoutingRule> rules;
    const QJsonArray array = root.value(QStringLiteral("rules")).toArray();
    rules.reserve(array.size());
    for (const QJsonValue &value : array) {
        if (!value.isObject())
            continue;
        RoutingRule rule = RoutingRule::fromJson(value.toObject());
        if (rule.id.isEmpty())
            rule.id = QUuid::createUuid().toString(QUuid::WithoutBraces);
        if (validate(rule).isEmpty())
            rules.append(rule);
    }
    return rules;
}

bool RoutingRuleStore::save()
{
    QString error;
    if (!writeRulesFile(m_filePath, m_rules, true, &error)) {
        m_lastError = error;
        return false;
    }
    m_loaded = true;
    m_loadAttempted = true;
    m_lastError.clear();
    return true;
}

bool RoutingRuleStore::commitRules(QVector<RoutingRule> next, QString *error)
{
    QString writeError;
    if (!writeRulesFile(m_filePath, next, true, &writeError)) {
        m_lastError = writeError;
        if (error)
            *error = QStringLiteral("规则保存失败。");
        return false;
    }
    m_rules = std::move(next);
    m_loaded = true;
    m_loadAttempted = true;
    m_lastError.clear();
    emit changed();
    if (error)
        error->clear();
    return true;
}

QString RoutingRuleStore::validate(const RoutingRule &rule)
{
    const QString value = rule.value.trimmed();
    if (value.isEmpty())
        return QStringLiteral("规则内容不能为空。");
    switch (rule.kind) {
    case RoutingRuleKind::DomainSuffix:
    case RoutingRuleKind::DomainKeyword:
        if (value.contains(QLatin1Char(' ')) || value.contains(QLatin1Char('/')))
            return QStringLiteral("域名规则不能包含空格或斜杠。");
        return {};
    case RoutingRuleKind::IpCidr:
        if (!ipValueValid(value))
            return QStringLiteral("IP 规则必须是合法 IP 或 CIDR（如 10.0.0.0/8）。");
        return {};
    case RoutingRuleKind::Port:
        if (!portValueValid(value))
            return QStringLiteral("端口规则必须是 1..65535 的端口或范围（如 443 / 1000-2000）。");
        return {};
    case RoutingRuleKind::GeoSite:
    case RoutingRuleKind::GeoIp:
        if (value.contains(QLatin1Char(' ')) || value.contains(QLatin1Char('/'))
            || value.contains(QLatin1Char(':'))) {
            return QStringLiteral("Geo 规则只填分类名，例如 cn、private、category-ads-all。");
        }
        return {};
    }
    return {};
}

bool RoutingRuleStore::add(RoutingRule rule, QString *error)
{
    const QString problem = validate(rule);
    if (!problem.isEmpty()) {
        if (error)
            *error = problem;
        return false;
    }
    rule.value = rule.value.trimmed();
    if (rule.id.isEmpty())
        rule.id = QUuid::createUuid().toString(QUuid::WithoutBraces);
    QVector<RoutingRule> next = m_rules;
    next.append(rule);
    return commitRules(std::move(next), error);
}

bool RoutingRuleStore::update(const RoutingRule &rule, QString *error)
{
    const QString problem = validate(rule);
    if (!problem.isEmpty()) {
        if (error)
            *error = problem;
        return false;
    }
    for (int i = 0; i < m_rules.size(); ++i) {
        if (m_rules.at(i).id != rule.id)
            continue;
        QVector<RoutingRule> next = m_rules;
        next[i] = rule;
        next[i].value = next[i].value.trimmed();
        return commitRules(std::move(next), error);
    }
    if (error)
        *error = QStringLiteral("规则不存在。");
    return false;
}

bool RoutingRuleStore::remove(const QString &id, QString *error)
{
    for (int i = 0; i < m_rules.size(); ++i) {
        if (m_rules.at(i).id != id)
            continue;
        QVector<RoutingRule> next = m_rules;
        next.removeAt(i);
        return commitRules(std::move(next), error);
    }
    return false;
}

bool RoutingRuleStore::move(const QString &id, int delta, QString *error)
{
    if (delta == 0)
        return false;
    for (int i = 0; i < m_rules.size(); ++i) {
        if (m_rules.at(i).id != id)
            continue;
        const int target = i + delta;
        if (target < 0 || target >= m_rules.size())
            return false;
        QVector<RoutingRule> next = m_rules;
        next.move(i, target);
        return commitRules(std::move(next), error);
    }
    return false;
}

bool RoutingRuleStore::clear(QString *error)
{
    return commitRules(QVector<RoutingRule>{}, error);
}

bool RoutingRuleStore::replaceAll(const QVector<RoutingRule> &rules, QString *error)
{
    QVector<RoutingRule> next;
    next.reserve(rules.size());
    QSet<QString> ids;
    for (RoutingRule rule : rules) {
        const QString problem = validate(rule);
        if (!problem.isEmpty()) {
            if (error)
                *error = problem;
            return false;
        }
        rule.value = rule.value.trimmed();
        if (rule.id.isEmpty())
            rule.id = QUuid::createUuid().toString(QUuid::WithoutBraces);
        if (ids.contains(rule.id)) {
            if (error)
                *error = QStringLiteral("规则 ID 重复。");
            return false;
        }
        ids.insert(rule.id);
        next.append(rule);
    }
    return commitRules(std::move(next), error);
}
