
#include "RoutingRule.h"

#include "test_registry.h"

#include <QFile>
#include <QTemporaryDir>
#include <QtTest>

class RoutingRuleStoreTest : public QObject
{
    Q_OBJECT

private slots:
    void addPersistsAndReloads();
    void moveChangesOrder();
    void validationRejectsBadValues();
    void toggleAndRemove();
    void geoKindsRoundTrip();
};

void RoutingRuleStoreTest::addPersistsAndReloads()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString path = dir.path() + QStringLiteral("/rules.json");

    RoutingRuleStore store(path);
    QVERIFY(store.load());
    QVERIFY(store.rules().isEmpty());

    RoutingRule domain;
    domain.kind = RoutingRuleKind::DomainSuffix;
    domain.value = QStringLiteral("example.com");
    domain.target = RoutingRuleTarget::Block;
    QString error;
    QVERIFY2(store.add(domain, &error), qPrintable(error));

    RoutingRule cidr;
    cidr.kind = RoutingRuleKind::IpCidr;
    cidr.value = QStringLiteral("10.0.0.0/8");
    cidr.target = RoutingRuleTarget::Direct;
    QVERIFY2(store.add(cidr, &error), qPrintable(error));

    RoutingRuleStore reloaded(path);
    QVERIFY(reloaded.load());
    QCOMPARE(reloaded.rules().size(), 2);
    QCOMPARE(reloaded.rules().at(0).value, QStringLiteral("example.com"));
    QCOMPARE(reloaded.rules().at(0).target, RoutingRuleTarget::Block);
    QCOMPARE(reloaded.rules().at(1).kind, RoutingRuleKind::IpCidr);
    QCOMPARE(reloaded.rules().at(1).target, RoutingRuleTarget::Direct);
    QVERIFY(!reloaded.rules().at(0).id.isEmpty());
}

void RoutingRuleStoreTest::moveChangesOrder()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    RoutingRuleStore store(dir.path() + QStringLiteral("/rules.json"));
    QVERIFY(store.load());

    RoutingRule a;
    a.value = QStringLiteral("a.example.com");
    RoutingRule b;
    b.value = QStringLiteral("b.example.com");
    store.add(a);
    store.add(b);
    const QString id = store.rules().at(1).id;
    QVERIFY(store.move(id, -1));
    QCOMPARE(store.rules().at(0).value, QStringLiteral("b.example.com"));
    QVERIFY(!store.move(id, -1));

    RoutingRuleStore reloaded(dir.path() + QStringLiteral("/rules.json"));
    QVERIFY(reloaded.load());
    QCOMPARE(reloaded.rules().at(0).value, QStringLiteral("b.example.com"));
}

void RoutingRuleStoreTest::validationRejectsBadValues()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    RoutingRuleStore store(dir.path() + QStringLiteral("/rules.json"));
    QVERIFY(store.load());

    RoutingRule empty;
    empty.value = QStringLiteral("  ");
    QVERIFY(!RoutingRuleStore::validate(empty).isEmpty());

    RoutingRule port;
    port.kind = RoutingRuleKind::Port;
    port.value = QStringLiteral("70000");
    QVERIFY(!RoutingRuleStore::validate(port).isEmpty());
    port.value = QStringLiteral("443");
    QVERIFY(RoutingRuleStore::validate(port).isEmpty());
    port.value = QStringLiteral("1000-2000");
    QVERIFY(RoutingRuleStore::validate(port).isEmpty());

    RoutingRule ip;
    ip.kind = RoutingRuleKind::IpCidr;
    ip.value = QStringLiteral("999.1.1.1");
    QVERIFY(!RoutingRuleStore::validate(ip).isEmpty());
    ip.value = QStringLiteral("192.168.0.0/16");
    QVERIFY(RoutingRuleStore::validate(ip).isEmpty());

    RoutingRule domain;
    domain.kind = RoutingRuleKind::DomainSuffix;
    domain.value = QStringLiteral("bad domain");
    QVERIFY(!RoutingRuleStore::validate(domain).isEmpty());

    QString error;
    QVERIFY(!store.add(empty, &error));
    QVERIFY(!error.isEmpty());
    QVERIFY(store.rules().isEmpty());
}

void RoutingRuleStoreTest::toggleAndRemove()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    RoutingRuleStore store(dir.path() + QStringLiteral("/rules.json"));
    QVERIFY(store.load());

    RoutingRule rule;
    rule.value = QStringLiteral("example.com");
    QVERIFY(store.add(rule));
    RoutingRule saved = store.rules().first();
    saved.enabled = false;
    QVERIFY(store.update(saved));
    QVERIFY(!store.rules().first().enabled);

    QVERIFY(store.remove(saved.id));
    QVERIFY(store.rules().isEmpty());
    QVERIFY(!store.remove(saved.id));
}

void RoutingRuleStoreTest::geoKindsRoundTrip()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    RoutingRuleStore store(dir.path() + QStringLiteral("/rules.json"));
    QVERIFY(store.load());

    RoutingRule site;
    site.kind = RoutingRuleKind::GeoSite;
    site.value = QStringLiteral("category-ads-all");
    site.target = RoutingRuleTarget::Block;
    QVERIFY(RoutingRuleStore::validate(site).isEmpty());

    RoutingRule duplicated = site;
    duplicated.value = QStringLiteral("geosite:cn");
    QVERIFY(!RoutingRuleStore::validate(duplicated).isEmpty());

    RoutingRule ip;
    ip.kind = RoutingRuleKind::GeoIp;
    ip.value = QStringLiteral("private");
    ip.target = RoutingRuleTarget::Direct;
    QVERIFY(RoutingRuleStore::validate(ip).isEmpty());

    QVERIFY(store.add(site));
    QVERIFY(store.add(ip));

    RoutingRuleStore reloaded(dir.path() + QStringLiteral("/rules.json"));
    QVERIFY(reloaded.load());
    QCOMPARE(reloaded.rules().size(), 2);
    QCOMPARE(reloaded.rules().at(0).kind, RoutingRuleKind::GeoSite);
    QCOMPARE(reloaded.rules().at(1).kind, RoutingRuleKind::GeoIp);
}

XRAYA_REGISTER_TEST(RoutingRuleStoreTest)
#include "test_routing_rules.moc"
