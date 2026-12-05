#include "RoutingRule.h"

#include "JsonStore.h"
#include "Paths.h"

#include <QAbstractSocket>
#include <QHostAddress>
#include <QJsonArray>
#include <QJsonDocument>
#include <QUuid>

#include <algorithm>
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
    if (!store.m_loaded)
        store.load();
    return store;
}

RoutingRuleStore::RoutingRuleStore(const QString &filePath)
    : m_filePath(filePath.isEmpty() ? defaultPath() : filePath)
{
}

QString RoutingRuleStore::filePath() const
{
    return m_filePath;
}

bool RoutingRuleStore::load()
{
    m_rules.clear();
    m_loaded = true;
    auto result = JsonStore::readObject(m_filePath);
    if (!result) {
        return false;
    }
    const QJsonArray array = result->value(QStringLiteral("rules")).toArray();
    for (const QJsonValue &value : array) {
        if (!value.isObject())
            continue;
        RoutingRule rule = RoutingRule::fromJson(value.toObject());
        if (rule.id.isEmpty())
            rule.id = QUuid::createUuid().toString(QUuid::WithoutBraces);
        if (validate(rule).isEmpty())
            m_rules.append(rule);
    }
    return true;
}

bool RoutingRuleStore::save()
{
    QJsonArray array;
    for (const RoutingRule &rule : std::as_const(m_rules))
        array.append(rule.toJson());
    QJsonObject root;
    root.insert(QStringLiteral("schemaVersion"), 1);
    root.insert(QStringLiteral("rules"), array);
    return static_cast<bool>(JsonStore::writeObject(m_filePath, root));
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
    m_rules.append(rule);
    if (!save()) {
        if (error)
            *error = QStringLiteral("规则保存失败。");
        return false;
    }
    return true;
}

bool RoutingRuleStore::update(const RoutingRule &rule, QString *error)
{
    const QString problem = validate(rule);
    if (!problem.isEmpty()) {
        if (error)
            *error = problem;
        return false;
    }
    for (RoutingRule &existing : m_rules) {
        if (existing.id != rule.id)
            continue;
        existing = rule;
        existing.value = existing.value.trimmed();
        if (!save()) {
            if (error)
                *error = QStringLiteral("规则保存失败。");
            return false;
        }
        return true;
    }
    if (error)
        *error = QStringLiteral("规则不存在。");
    return false;
}

bool RoutingRuleStore::remove(const QString &id)
{
    const auto before = m_rules.size();
    m_rules.erase(std::remove_if(m_rules.begin(), m_rules.end(),
                                 [&id](const RoutingRule &rule) { return rule.id == id; }),
                  m_rules.end());
    if (m_rules.size() == before)
        return false;
    save();
    return true;
}

bool RoutingRuleStore::move(const QString &id, int delta)
{
    if (delta == 0)
        return false;
    for (int i = 0; i < m_rules.size(); ++i) {
        if (m_rules.at(i).id != id)
            continue;
        const int target = i + delta;
        if (target < 0 || target >= m_rules.size())
            return false;
        m_rules.move(i, target);
        save();
        return true;
    }
    return false;
}

void RoutingRuleStore::clear()
{
    m_rules.clear();
    save();
}
