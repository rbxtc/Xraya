#pragma once
//
// Routing rule model and persistent rule list used to generate Xray routing sections.

#include <QJsonObject>
#include <QObject>
#include <QString>
#include <QVector>

enum class RoutingRuleKind { DomainSuffix, DomainKeyword, IpCidr, Port, GeoSite, GeoIp };
enum class RoutingRuleTarget { Proxy, Direct, Block };

struct RoutingRule
{
    QString id;
    RoutingRuleKind kind = RoutingRuleKind::DomainSuffix;
    QString value;
    RoutingRuleTarget target = RoutingRuleTarget::Proxy;
    bool enabled = true;

    QJsonObject toJson() const;
    static RoutingRule fromJson(const QJsonObject &object);

    static QString kindKey(RoutingRuleKind kind);
    static RoutingRuleKind kindFromKey(const QString &key);
    static QString targetKey(RoutingRuleTarget target);
    static RoutingRuleTarget targetFromKey(const QString &key);
    static QString kindLabel(RoutingRuleKind kind);
    static QString targetLabel(RoutingRuleTarget target);

    QString summary() const;
};

class RoutingRuleStore : public QObject
{
    Q_OBJECT

public:
    static RoutingRuleStore &shared();

    explicit RoutingRuleStore(const QString &filePath = QString(), QObject *parent = nullptr);

    bool load();
    bool save();
    bool loaded() const { return m_loaded; }
    QString lastError() const { return m_lastError; }
    QString filePath() const;

    QVector<RoutingRule> rules() const { return m_rules; }

    bool add(RoutingRule rule, QString *error = nullptr);
    bool update(const RoutingRule &rule, QString *error = nullptr);
    bool remove(const QString &id, QString *error = nullptr);
    bool move(const QString &id, int delta, QString *error = nullptr);
    bool clear(QString *error = nullptr);
    // Atomically replaces the full rule list while preserving input order.
    bool replaceAll(const QVector<RoutingRule> &rules, QString *error = nullptr);

    static QString validate(const RoutingRule &rule);

signals:
    void changed();

private:
    QVector<RoutingRule> parseRules(const QJsonObject &root) const;
    bool commitRules(QVector<RoutingRule> next, QString *error = nullptr);

    QString m_filePath;
    QVector<RoutingRule> m_rules;
    bool m_loaded = false;
    bool m_loadAttempted = false;
    QString m_lastError;
};
