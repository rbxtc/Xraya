
#include "RoutingRule.h"

#include "test_registry.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QSignalSpy>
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
    void failedSavePreservesRules();
    void corruptPrimaryRecoversFromBackup();
    void loadFailureKeepsExistingRules();
    void replaceAllIsAtomic();
    void changedSignalOnlyOnCommit();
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

void RoutingRuleStoreTest::failedSavePreservesRules()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString path = dir.path() + QStringLiteral("/rules.json");
    RoutingRuleStore store(path);
    QVERIFY(store.load());

    RoutingRule first;
    first.value = QStringLiteral("a.example.com");
    RoutingRule second;
    second.value = QStringLiteral("b.example.com");
    QVERIFY(store.add(first));
    QVERIFY(store.add(second));
    const QVector<RoutingRule> before = store.rules();
    QCOMPARE(before.size(), 2);

    QVERIFY(QFile::remove(path));
    QVERIFY(QDir().mkpath(path));
    QSignalSpy changedSpy(&store, &RoutingRuleStore::changed);
    QString error;

    RoutingRule third;
    third.value = QStringLiteral("c.example.com");
    QVERIFY(!store.add(third, &error));
    QVERIFY(!error.isEmpty());

    RoutingRule updated = before.first();
    updated.value = QStringLiteral("changed.example.com");
    error.clear();
    QVERIFY(!store.update(updated, &error));
    QVERIFY(!error.isEmpty());

    QVERIFY(!store.move(before.at(1).id, -1, &error));
    QVERIFY(!store.remove(before.first().id, &error));
    QVERIFY(!store.clear(&error));

    QCOMPARE(store.rules().size(), before.size());
    for (int i = 0; i < before.size(); ++i) {
        QCOMPARE(store.rules().at(i).id, before.at(i).id);
        QCOMPARE(store.rules().at(i).value, before.at(i).value);
    }
    QCOMPARE(changedSpy.count(), 0);
    QVERIFY(!store.lastError().isEmpty());

    QVERIFY(QDir().rmdir(path));
    QVERIFY(store.save());
    QVERIFY(store.lastError().isEmpty());
}

void RoutingRuleStoreTest::corruptPrimaryRecoversFromBackup()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString path = dir.path() + QStringLiteral("/rules.json");
    RoutingRuleStore store(path);
    QVERIFY(store.load());

    RoutingRule rule;
    rule.value = QStringLiteral("backup.example.com");
    rule.target = RoutingRuleTarget::Block;
    QVERIFY(store.add(rule));
    QVERIFY(store.save());
    QVERIFY(QFileInfo::exists(path + QStringLiteral(".bak")));

    {
        QFile file(path);
        QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Truncate));
        file.write("{ broken json");
        file.close();
    }

    RoutingRuleStore recovered(path);
    QVERIFY(recovered.load());
    QVERIFY(recovered.loaded());
    QVERIFY(recovered.lastError().isEmpty());
    QCOMPARE(recovered.rules().size(), 1);
    QCOMPARE(recovered.rules().first().value, QStringLiteral("backup.example.com"));
    QVERIFY(QFileInfo::exists(path));
}

void RoutingRuleStoreTest::loadFailureKeepsExistingRules()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString path = dir.path() + QStringLiteral("/rules.json");
    RoutingRuleStore store(path);
    QVERIFY(store.load());

    RoutingRule rule;
    rule.value = QStringLiteral("kept.example.com");
    QVERIFY(store.add(rule));
    QVERIFY(!QFileInfo::exists(path + QStringLiteral(".bak")));

    {
        QFile file(path);
        QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Truncate));
        file.write("{ broken json");
        file.close();
    }

    QVERIFY(!store.load());
    QVERIFY(!store.loaded());
    QVERIFY(!store.lastError().isEmpty());
    QCOMPARE(store.rules().size(), 1);
    QCOMPARE(store.rules().first().value, QStringLiteral("kept.example.com"));
}

void RoutingRuleStoreTest::replaceAllIsAtomic()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString path = dir.path() + QStringLiteral("/rules.json");
    RoutingRuleStore store(path);
    QVERIFY(store.load());

    RoutingRule existing;
    existing.value = QStringLiteral("existing.example.com");
    QVERIFY(store.add(existing));
    const QString originalId = store.rules().first().id;

    RoutingRule invalid;
    QString error;
    QVERIFY(!store.replaceAll({invalid}, &error));
    QVERIFY(!error.isEmpty());
    QCOMPARE(store.rules().size(), 1);
    QCOMPARE(store.rules().first().id, originalId);

    RoutingRule first;
    first.value = QStringLiteral("first.example.com");
    first.target = RoutingRuleTarget::Block;
    RoutingRule second;
    second.value = QStringLiteral("second.example.com");
    second.target = RoutingRuleTarget::Direct;
    QVERIFY(store.replaceAll({first, second}, &error));
    QCOMPARE(store.rules().size(), 2);
    QCOMPARE(store.rules().at(0).value, QStringLiteral("first.example.com"));
    QCOMPARE(store.rules().at(1).value, QStringLiteral("second.example.com"));
    QVERIFY(!store.rules().at(0).id.isEmpty());
    QVERIFY(!store.rules().at(1).id.isEmpty());

    RoutingRuleStore reloaded(path);
    QVERIFY(reloaded.load());
    QCOMPARE(reloaded.rules().size(), 2);
    QCOMPARE(reloaded.rules().at(0).target, RoutingRuleTarget::Block);
    QCOMPARE(reloaded.rules().at(1).target, RoutingRuleTarget::Direct);
}

void RoutingRuleStoreTest::changedSignalOnlyOnCommit()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    RoutingRuleStore store(dir.path() + QStringLiteral("/rules.json"));
    QVERIFY(store.load());
    QSignalSpy changedSpy(&store, &RoutingRuleStore::changed);

    RoutingRule rule;
    rule.value = QStringLiteral("signal.example.com");
    QVERIFY(store.add(rule));
    QCOMPARE(changedSpy.count(), 1);

    RoutingRule invalid;
    invalid.value = QStringLiteral("bad domain");
    QVERIFY(!store.add(invalid));
    QCOMPARE(changedSpy.count(), 1);

    RoutingRule updated = store.rules().first();
    updated.enabled = false;
    QVERIFY(store.update(updated));
    QCOMPARE(changedSpy.count(), 2);
    QVERIFY(!store.move(updated.id, -1));
    QCOMPARE(changedSpy.count(), 2);

    QVERIFY(store.remove(updated.id));
    QCOMPARE(changedSpy.count(), 3);
    QVERIFY(store.clear());
    QCOMPARE(changedSpy.count(), 4);
}

XRAYA_REGISTER_TEST(RoutingRuleStoreTest)
#include "test_routing_rules.moc"
