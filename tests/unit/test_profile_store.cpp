
#include "ProfileStore.h"
#include "AppLog.h"
#include "JsonStore.h"
#include "Paths.h"

#include "test_registry.h"

#include <QtTest>

#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTemporaryDir>

#include <algorithm>

namespace {

class ScopedDataRoot
{
public:
    ScopedDataRoot() { Paths::setOverrideRoot(m_dir.path()); }
    ~ScopedDataRoot() { Paths::setOverrideRoot(QString()); }

    ScopedDataRoot(const ScopedDataRoot &) = delete;
    ScopedDataRoot &operator=(const ScopedDataRoot &) = delete;

    bool isValid() const { return m_dir.isValid(); }

private:
    QTemporaryDir m_dir;
};

Profile makeProfile(const QString &name, const QString &server, int port,
                    Protocol protocol = Protocol::Vmess)
{
    Profile p;
    p.name = name;
    p.server = server;
    p.port = port;
    p.protocol = protocol;
    p.transport = Transport::Tcp;
    p.security = Security::None;
    p.credentialId = QStringLiteral("11111111-2222-3333-4444-555555555555");
    return p;
}

Subscription makeSubscription(const QString &id, const QString &name, const QString &url)
{
    Subscription s;
    s.id = id;
    s.name = name;
    s.url = url;
    return s;
}

bool writeRaw(const QString &path, const QJsonObject &root)
{
    return JsonStore::save(path, QJsonDocument(root)).has_value();
}

} // namespace

// ProfileStore
class ProfileStoreTest : public QObject
{
    Q_OBJECT

private slots:
    void saveThenLoadRoundTrips()
    {
        ScopedDataRoot scoped;
        QVERIFY(scoped.isValid());

        ProfileStore store;
        QVERIFY(store.upsertSubscription(makeSubscription(
            QStringLiteral("sub-a"), QStringLiteral("机场 A"), QStringLiteral("https://a.example.com/sub?token=x"))));
        store.replaceSubscription(QStringLiteral("sub-a"),
                                  { makeProfile(QStringLiteral("东京 01"), QStringLiteral("jp1.example.com"), 443),
                                    makeProfile(QStringLiteral("新加坡 01"), QStringLiteral("sg1.example.com"), 8443) });
        QVERIFY2(store.save(), "save 必须成功");

        ProfileStore reloaded;
        QVERIFY2(reloaded.load(), "load 必须成功");
        QCOMPARE(reloaded.count(), 2);
        QCOMPARE(reloaded.subscriptions().size(), 1);
        QCOMPARE(reloaded.subscriptions().first().nodeCount, 2);
        QCOMPARE(reloaded.profiles().at(0).name, QStringLiteral("东京 01"));
        QCOMPARE(reloaded.profiles().at(1).server, QStringLiteral("sg1.example.com"));
        QCOMPARE(reloaded.profiles().at(1).port, 8443);

        QCOMPARE(reloaded.profiles().at(0).id, store.profiles().at(0).id);
        QCOMPARE(reloaded.profiles().at(0).createdAt.toSecsSinceEpoch(),
                 store.profiles().at(0).createdAt.toSecsSinceEpoch());
        QVERIFY(reloaded.find(store.profiles().at(1).id) != nullptr);
    }

    void savedFileUsesVersion2Shape()
    {
        ScopedDataRoot scoped;
        ProfileStore store;
        store.upsertSubscription(makeSubscription(
            QStringLiteral("sub-a"), QStringLiteral("机场 A"), QStringLiteral("https://a.example.com/sub")));
        QVERIFY(store.save());

        auto doc = JsonStore::load(Paths::profilesFile());
        QVERIFY(doc.has_value());
        QVERIFY(doc->isObject());
        const QJsonObject root = doc->object();
        QCOMPARE(root.value(QStringLiteral("version")).toInt(), 2);
        QVERIFY(root.value(QStringLiteral("profiles")).isArray());
        QVERIFY(root.value(QStringLiteral("subscriptions")).isArray());
    }

    void replaceSubscriptionIsIdempotent()
    {
        ScopedDataRoot scoped;
        ProfileStore store;
        store.upsertSubscription(makeSubscription(
            QStringLiteral("sub-a"), QStringLiteral("机场 A"), QStringLiteral("https://a.example.com/sub")));

        const QVector<Profile> batch{
            makeProfile(QStringLiteral("东京 01"), QStringLiteral("jp1.example.com"), 443),
            makeProfile(QStringLiteral("首尔 01"), QStringLiteral("kr1.example.com"), 443),
        };
        store.replaceSubscription(QStringLiteral("sub-a"), batch);
        const QStringList idsAfterFirst = [&store] {
            QStringList out;
            for (const Profile &p : store.profilesOf(QStringLiteral("sub-a")))
                out << p.id;
            return out;
        }();
        const QDateTime firstUpdated = store.profilesOf(QStringLiteral("sub-a")).first().updatedAt;

        store.replaceSubscription(QStringLiteral("sub-a"), batch);

        QCOMPARE(store.count(), 2);
        QStringList idsAfterSecond;
        for (const Profile &p : store.profilesOf(QStringLiteral("sub-a")))
            idsAfterSecond << p.id;
        QCOMPARE(idsAfterSecond, idsAfterFirst);
        QCOMPARE(store.profilesOf(QStringLiteral("sub-a")).first().updatedAt, firstUpdated);
        QVERIFY(!idsAfterSecond.isEmpty());
        QCOMPARE(idsAfterSecond.first().size(), 36);
    }

    void replaceSubscriptionLeavesOtherSubscriptionsUntouched()
    {
        ScopedDataRoot scoped;
        ProfileStore store;
        store.upsertSubscription(makeSubscription(
            QStringLiteral("sub-a"), QStringLiteral("机场 A"), QStringLiteral("https://a.example.com/sub")));
        store.upsertSubscription(makeSubscription(
            QStringLiteral("sub-b"), QStringLiteral("机场 B"), QStringLiteral("https://b.example.com/sub")));

        store.replaceSubscription(QStringLiteral("sub-a"),
                                  { makeProfile(QStringLiteral("A1"), QStringLiteral("a1.example.com"), 443),
                                    makeProfile(QStringLiteral("A2"), QStringLiteral("a2.example.com"), 443),
                                    makeProfile(QStringLiteral("A3"), QStringLiteral("a3.example.com"), 443) });
        store.replaceSubscription(QStringLiteral("sub-b"),
                                  { makeProfile(QStringLiteral("B1"), QStringLiteral("b1.example.com"), 443),
                                    makeProfile(QStringLiteral("B2"), QStringLiteral("b2.example.com"), 443),
                                    makeProfile(QStringLiteral("B3"), QStringLiteral("b3.example.com"), 443) });

        const QVector<Profile> bBefore = store.profilesOf(QStringLiteral("sub-b"));
        QCOMPARE(bBefore.size(), 3);

        store.replaceSubscription(QStringLiteral("sub-a"),
                                  { makeProfile(QStringLiteral("A1"), QStringLiteral("a1.example.com"), 8443) });

        const QVector<Profile> bAfter = store.profilesOf(QStringLiteral("sub-b"));
        QCOMPARE(bAfter.size(), 3);
        for (int i = 0; i < bAfter.size(); ++i) {
            QCOMPARE(bAfter.at(i).id, bBefore.at(i).id);
            QCOMPARE(bAfter.at(i).updatedAt, bBefore.at(i).updatedAt);
            QCOMPARE(bAfter.at(i).name, bBefore.at(i).name);
        }
        QCOMPARE(store.count(), 4);   // 1 (A) + 3 (B)
    }

    void removeSubscriptionCascadesNodes()
    {
        ScopedDataRoot scoped;
        ProfileStore store;
        store.upsertSubscription(makeSubscription(
            QStringLiteral("sub-a"), QStringLiteral("机场 A"), QStringLiteral("https://a.example.com/sub")));
        store.upsertSubscription(makeSubscription(
            QStringLiteral("sub-b"), QStringLiteral("机场 B"), QStringLiteral("https://b.example.com/sub")));
        store.replaceSubscription(QStringLiteral("sub-a"),
                                  { makeProfile(QStringLiteral("A1"), QStringLiteral("a1.example.com"), 443),
                                    makeProfile(QStringLiteral("A2"), QStringLiteral("a2.example.com"), 443) });
        store.replaceSubscription(QStringLiteral("sub-b"),
                                  { makeProfile(QStringLiteral("B1"), QStringLiteral("b1.example.com"), 443) });

        const QString bId = store.profilesOf(QStringLiteral("sub-b")).first().id;

        QVERIFY2(store.removeSubscription(QStringLiteral("sub-a")), "删除存在的订阅必须成功");

        QCOMPARE(store.subscriptions().size(), 1);
        QCOMPARE(store.subscriptions().first().id, QStringLiteral("sub-b"));
        QCOMPARE(store.profilesOf(QStringLiteral("sub-a")).size(), 0);
        QCOMPARE(store.count(), 1);
        QVERIFY(store.find(bId) != nullptr);

        QVERIFY(store.save());
        ProfileStore reloaded;
        QVERIFY(reloaded.load());
        QCOMPARE(reloaded.count(), 1);
        QCOMPARE(reloaded.subscriptions().size(), 1);
    }

    void loadPurgesOrphans()
    {
        ScopedDataRoot scoped;

        QJsonObject root;
        root.insert(QStringLiteral("version"), 2);
        QJsonArray profiles;
        QJsonObject orphan =
            makeProfile(QStringLiteral("孤儿节点"), QStringLiteral("ghost.example.com"), 443).toJson();
        orphan.insert(QStringLiteral("subscriptionId"), QStringLiteral("ghost-sub-gone"));
        profiles.append(orphan);
        root.insert(QStringLiteral("profiles"), profiles);
        QJsonArray subs;
        subs.append(makeSubscription(QStringLiteral("sub-alive"), QStringLiteral("活的订阅"),
                                     QStringLiteral("https://alive.example.com/sub")).toJson());
        root.insert(QStringLiteral("subscriptions"), subs);
        QVERIFY(writeRaw(Paths::profilesFile(), root));

        ProfileStore store;
        QVERIFY(store.load());
        QCOMPARE(store.count(), 0);
        QCOMPARE(store.purgeOrphans(), 0);

        ProfileStore store2;
        store2.addProfile(makeProfile(QStringLiteral("手工节点"), QStringLiteral("manual.example.com"), 443));
        QVERIFY(store2.save());
        ProfileStore store3;
        QVERIFY(store3.load());
        QCOMPARE(store3.count(), 1);
        QCOMPARE(store3.profiles().first().subscriptionId, ProfileStore::manualSubscriptionId());
    }

    void purgeOrphansRemovesDanglingSubscriptionIds()
    {
        ScopedDataRoot scoped;
        ProfileStore store;
        store.upsertSubscription(makeSubscription(
            QStringLiteral("sub-a"), QStringLiteral("机场 A"), QStringLiteral("https://a.example.com/sub")));
        store.replaceSubscription(QStringLiteral("sub-a"),
                                  { makeProfile(QStringLiteral("A1"), QStringLiteral("a1.example.com"), 443) });

        QVERIFY(store.save());
        auto doc = JsonStore::load(Paths::profilesFile());
        QVERIFY(doc.has_value());
        QJsonObject root = doc->object();
        root.insert(QStringLiteral("subscriptions"), QJsonArray());
        QVERIFY(writeRaw(Paths::profilesFile(), root));

        ProfileStore fresh;
        QVERIFY(fresh.load());
        QCOMPARE(fresh.count(), 0);
        QCOMPARE(fresh.subscriptions().size(), 0);
    }

    void deduplicateRemovesSameServerPortProtocol()
    {
        ScopedDataRoot scoped;
        ProfileStore store;
        store.upsertSubscription(makeSubscription(
            QStringLiteral("sub-a"), QStringLiteral("机场 A"), QStringLiteral("https://a.example.com/sub")));

        Profile p1 = makeProfile(QStringLiteral("东京 01"), QStringLiteral("dup.example.com"), 443);
        Profile p2 = makeProfile(QStringLiteral("东京 01 副本"), QStringLiteral("dup.example.com"), 443);
        Profile p3 = makeProfile(QStringLiteral("东京 01 换端口"), QStringLiteral("dup.example.com"), 8443);
        Profile p4 = makeProfile(QStringLiteral("东京 01 大写域"), QStringLiteral("DUP.example.com"), 443);
        store.replaceSubscription(QStringLiteral("sub-a"), { p1, p2, p3, p4 });

        QCOMPARE(store.count(), 2);

        QCOMPARE(store.deduplicate(QStringLiteral("sub-a")), 0);

        store.upsertSubscription(makeSubscription(
            QStringLiteral("sub-b"), QStringLiteral("机场 B"), QStringLiteral("https://b.example.com/sub")));
        store.replaceSubscription(QStringLiteral("sub-b"),
                                  { makeProfile(QStringLiteral("B 侧同机器"), QStringLiteral("dup.example.com"), 443) });
        QCOMPARE(store.count(), 3);
        QCOMPARE(store.deduplicate(QStringLiteral("sub-b")), 0);
        QCOMPARE(store.count(), 3);
    }

    void loadsVersionOneLegacyFormat()
    {
        ScopedDataRoot scoped;

        QJsonObject root;
        root.insert(QStringLiteral("version"), 1);
        root.insert(QStringLiteral("subscription"), QStringLiteral("airport.example.com"));
        QJsonArray profiles;
        QJsonObject legacyNode = makeProfile(QStringLiteral("旧节点"), QStringLiteral("old.example.com"), 443)
                                     .toJson();
        legacyNode.remove(QStringLiteral("id"));
        legacyNode.remove(QStringLiteral("subscriptionId"));
        legacyNode.remove(QStringLiteral("createdAt"));
        legacyNode.remove(QStringLiteral("updatedAt"));
        profiles.append(legacyNode);
        root.insert(QStringLiteral("profiles"), profiles);
        QVERIFY(writeRaw(Paths::profilesFile(), root));

        ProfileStore store;
        QVERIFY2(store.load(), "version 1 旧格式必须能读进来（兼容不能断）");
        QVERIFY2(store.legacyMigrated(), "迁移标志要置位，界面才能据此补一次落盘");
        QCOMPARE(store.count(), 1);
        QCOMPARE(store.subscriptions().size(), 1);
        const Subscription migrated = store.subscriptions().first();
        QCOMPARE(migrated.id, ProfileStore::legacySubscriptionId());
        QCOMPARE(migrated.name, QStringLiteral("airport.example.com"));
        QCOMPARE(store.profiles().first().subscriptionId, ProfileStore::legacySubscriptionId());
        QCOMPARE(store.profiles().first().id.size(), 36);
        QVERIFY(store.profiles().first().createdAt.isValid());

        QVERIFY(store.save());
        ProfileStore reloaded;
        QVERIFY(reloaded.load());
        QCOMPARE(reloaded.count(), 1);
    }

    void loadsContractSchemaVersionShape()
    {
        ScopedDataRoot scoped;
        QJsonObject root;
        root.insert(QStringLiteral("schemaVersion"), 1);
        QJsonArray nodes;
        nodes.append(makeProfile(QStringLiteral("契约节点"), QStringLiteral("contract.example.com"), 443)
                         .toJson());
        root.insert(QStringLiteral("nodes"), nodes);
        QVERIFY(writeRaw(Paths::profilesFile(), root));

        ProfileStore store;
        QVERIFY(store.load());
        QCOMPARE(store.count(), 1);
        QCOMPARE(store.profiles().first().subscriptionId, ProfileStore::manualSubscriptionId());
    }

    void truncatesBeyondProfileLimit()
    {
        ScopedDataRoot scoped;

        QJsonObject root;
        root.insert(QStringLiteral("version"), 2);
        QJsonArray profiles;
        for (int i = 0; i < 2500; ++i) {
            profiles.append(makeProfile(QStringLiteral("节点 %1").arg(i),
                                        QStringLiteral("h%1.example.com").arg(i), 443)
                                .toJson());
        }
        root.insert(QStringLiteral("profiles"), profiles);
        QJsonArray subs;
        for (int i = 0; i < ProfileStore::kMaxSubscriptions; ++i) {
            subs.append(makeSubscription(QStringLiteral("sub-%1").arg(i),
                                         QStringLiteral("机场 %1").arg(i),
                                         QStringLiteral("https://s%1.example.com/sub").arg(i))
                            .toJson());
        }
        root.insert(QStringLiteral("subscriptions"), subs);
        QVERIFY(writeRaw(Paths::profilesFile(), root));

        ProfileStore store;
        QVERIFY(store.load());
        QCOMPARE(store.count(), ProfileStore::kMaxProfiles);
        QVERIFY2(store.truncated(), "超过 2000 条必须置 truncated（导入提示要据此追加「已截断至 2000 条」）");
    }

    void replaceSubscriptionTruncatesAtLimit()
    {
        ScopedDataRoot scoped;
        ProfileStore store;
        store.upsertSubscription(makeSubscription(
            QStringLiteral("sub-a"), QStringLiteral("机场 A"), QStringLiteral("https://a.example.com/sub")));

        QVector<Profile> batch;
        batch.reserve(ProfileStore::kMaxProfiles + 100);
        for (int i = 0; i < ProfileStore::kMaxProfiles + 100; ++i) {
            batch.append(makeProfile(QStringLiteral("节点 %1").arg(i),
                                     QStringLiteral("h%1.example.com").arg(i), 443));
        }
        store.replaceSubscription(QStringLiteral("sub-a"), batch);
        QCOMPARE(store.count(), ProfileStore::kMaxProfiles);
        QVERIFY(store.truncated());
    }

    void orphanPurgeIsLoggedAsWarning()
    {
        ScopedDataRoot scoped;

        AppLog::instance().setFileLoggingEnabled(false);
        AppLog::instance().clear();

        QJsonObject root;
        root.insert(QStringLiteral("version"), 2);
        QJsonArray profiles;
        QJsonObject orphan =
            makeProfile(QStringLiteral("孤儿节点"), QStringLiteral("ghost.example.com"), 443).toJson();
        orphan.insert(QStringLiteral("subscriptionId"), QStringLiteral("ghost-sub-gone"));
        profiles.append(orphan);
        root.insert(QStringLiteral("profiles"), profiles);
        QVERIFY(writeRaw(Paths::profilesFile(), root));

        ProfileStore store;
        QVERIFY(store.load());
        QCOMPARE(store.count(), 0);

        const QStringList lines = AppLog::instance().recentLines();
        const bool found = std::any_of(lines.cbegin(), lines.cend(), [](const QString &line) {
            return line.contains(QLatin1String("WARN"))
                   && line.contains(QStringLiteral("孤儿"));
        });
        QVERIFY2(found, qPrintable(QStringLiteral("孤儿清理必须留 WARN 日志，实际日志：\n%1")
                                       .arg(lines.join(QLatin1Char('\n')))));
    }

    void urlNormalizationKeepsQueryButIgnoresCaseAndTrailingSlash()
    {
        const QString a = ProfileStore::normalizeUrl(QStringLiteral("HTTPS://A.com/sub/?token=x"));
        const QString b = ProfileStore::normalizeUrl(QStringLiteral("https://a.com/sub?token=x"));
        QCOMPARE(a, b);

        QCOMPARE(ProfileStore::normalizeUrl(QStringLiteral("https://a.com/sub")),
                 ProfileStore::normalizeUrl(QStringLiteral("https://a.com/sub/")));

        const QString c = ProfileStore::normalizeUrl(QStringLiteral("https://a.com/sub?token=y"));
        QVERIFY2(a != c, "query 不同必须判为不同订阅，否则会拉错机场");

        ScopedDataRoot scoped;
        ProfileStore store;
        QVERIFY(store.upsertSubscription(makeSubscription(
            QString(), QStringLiteral("机场 A"), QStringLiteral("HTTPS://A.com/sub/?token=x"))));
        QVERIFY(store.upsertSubscription(makeSubscription(
            QString(), QStringLiteral("机场 A 再次导入"), QStringLiteral("https://a.com/sub?token=x"))));
        QCOMPARE(store.subscriptions().size(), 1);

        QVERIFY(store.upsertSubscription(makeSubscription(
            QString(), QStringLiteral("机场 A 另一个 token"), QStringLiteral("https://a.com/sub?token=y"))));
        QCOMPARE(store.subscriptions().size(), 2);
    }

    void reimportingSameSubscriptionDoesNotDuplicate()
    {
        ScopedDataRoot scoped;
        const QString url = QStringLiteral("https://airport.example.com/api/v1/client?token=abc");

        QString firstId;
        bool upsertOk = false;
        auto importOnce = [&url, &firstId, &upsertOk](ProfileStore &store) {
            Subscription sub;
            sub.url = url;
            sub.name = QStringLiteral("机场 A");
            upsertOk = store.upsertSubscription(sub);
            const QString normalized = ProfileStore::normalizeUrl(url);
            for (const Subscription &s : store.subscriptions()) {
                if (ProfileStore::normalizeUrl(s.url) == normalized) {
                    firstId = s.id;
                    break;
                }
            }
            store.replaceSubscription(
                firstId, { makeProfile(QStringLiteral("东京 01"), QStringLiteral("jp1.example.com"), 443),
                           makeProfile(QStringLiteral("首尔 01"), QStringLiteral("kr1.example.com"), 443) });
        };

        ProfileStore store;
        importOnce(store);
        QVERIFY(upsertOk);
        QVERIFY(!firstId.isEmpty());
        QCOMPARE(store.count(), 2);
        QCOMPARE(store.subscriptions().size(), 1);
        QStringList idsBefore;
        for (const Profile &p : store.profiles())
            idsBefore << p.id;

        Subscription again;
        again.url = QStringLiteral("HTTPS://AIrport.example.com/api/v1/client/?token=abc");
        again.name = QStringLiteral("机场 A 第二次");
        QVERIFY(store.upsertSubscription(again));
        const QString secondId = store.subscriptions().value(0).id;
        store.replaceSubscription(
            secondId, { makeProfile(QStringLiteral("东京 01"), QStringLiteral("jp1.example.com"), 443),
                        makeProfile(QStringLiteral("首尔 01"), QStringLiteral("kr1.example.com"), 443) });

        QCOMPARE(store.subscriptions().size(), 1);
        QCOMPARE(store.count(), 2);
        QCOMPARE(secondId, firstId);
        QStringList idsAfter;
        for (const Profile &p : store.profiles())
            idsAfter << p.id;
        QCOMPARE(idsAfter, idsBefore);
    }

    void upsertRejectsBeyondSubscriptionLimit()
    {
        ScopedDataRoot scoped;
        ProfileStore store;
        for (int i = 0; i < ProfileStore::kMaxSubscriptions; ++i) {
            QVERIFY(store.upsertSubscription(makeSubscription(
                QString(), QStringLiteral("机场 %1").arg(i),
                QStringLiteral("https://s%1.example.com/sub").arg(i))));
        }
        QVERIFY2(!store.upsertSubscription(makeSubscription(
                     QString(), QStringLiteral("第 51 条"), QStringLiteral("https://too-many.example.com/sub"))),
                 "超过 50 条订阅必须被拒绝");
        QCOMPARE(store.subscriptions().size(), ProfileStore::kMaxSubscriptions);
    }

    void loadWithCorruptFileContinuesEmpty()
    {
        ScopedDataRoot scoped;
        QFile f(Paths::profilesFile());
        QVERIFY(f.open(QIODevice::WriteOnly));
        f.write("{ 这不是 JSON");
        f.close();

        ProfileStore store;
        QVERIFY(!store.load());
        QCOMPARE(store.count(), 0);
        QCOMPARE(store.subscriptions().size(), 0);

        QVERIFY(store.upsertSubscription(makeSubscription(
            QStringLiteral("sub-new"), QStringLiteral("新订阅"), QStringLiteral("https://new.example.com/sub"))));
        store.replaceSubscription(QStringLiteral("sub-new"),
                                  { makeProfile(QStringLiteral("新节点"), QStringLiteral("n.example.com"), 443) });
        QVERIFY(store.save());
        QCOMPARE(store.count(), 1);
    }

    void changedSignalFiresOnRealMutations()
    {
        ScopedDataRoot scoped;
        ProfileStore store;
        QSignalSpy changedSpy(&store, &ProfileStore::changed);
        QSignalSpy loadedSpy(&store, &ProfileStore::loaded);

        QVERIFY(store.load());
        QCOMPARE(loadedSpy.count(), 1);

        store.upsertSubscription(makeSubscription(
            QStringLiteral("sub-a"), QStringLiteral("机场 A"), QStringLiteral("https://a.example.com/sub")));
        QCOMPARE(changedSpy.count(), 1);

        store.replaceSubscription(QStringLiteral("sub-a"),
                                  { makeProfile(QStringLiteral("A1"), QStringLiteral("a1.example.com"), 443) });
        QCOMPARE(changedSpy.count(), 2);

        QVERIFY(!store.removeProfile(QStringLiteral("no-such-id")));
        QCOMPARE(changedSpy.count(), 2);

        QVERIFY(store.removeSubscription(QStringLiteral("sub-a")));
        QCOMPARE(changedSpy.count(), 3);
    }
};

class SubscriptionRecordRemovalTest : public QObject
{
    Q_OBJECT

private slots:
    void keepsNodesWhenOnlyRecordRemoved()
    {
        ScopedDataRoot scoped;
        QVERIFY(scoped.isValid());

        ProfileStore store;
        QVERIFY(store.upsertSubscription(makeSubscription(
            QStringLiteral("sub-a"), QStringLiteral("机场 A"),
            QStringLiteral("https://a.example.com/sub"))));
        store.replaceSubscription(
            QStringLiteral("sub-a"),
            {makeProfile(QStringLiteral("A1"), QStringLiteral("a1.example.com"), 443),
             makeProfile(QStringLiteral("A2"), QStringLiteral("a2.example.com"), 443)});
        QCOMPARE(store.profilesOf(QStringLiteral("sub-a")).size(), 2);

        for (const Profile &profile : store.profilesOf(QStringLiteral("sub-a"))) {
            Profile moved = profile;
            moved.subscriptionId = ProfileStore::manualSubscriptionId();
            store.addProfile(moved);
        }
        QVERIFY(store.removeSubscriptionRecord(QStringLiteral("sub-a")));
        QCOMPARE(store.subscriptions().size(), 0);
        QCOMPARE(store.count(), 2);
        QCOMPARE(store.profilesOf(ProfileStore::manualSubscriptionId()).size(), 2);

        store.purgeOrphans();
        QCOMPARE(store.count(), 2);

        QVERIFY(!store.removeSubscriptionRecord(QStringLiteral("sub-a")));
    }
};

XRAYA_REGISTER_TEST(ProfileStoreTest)
XRAYA_REGISTER_TEST(SubscriptionRecordRemovalTest)

#include "test_profile_store.moc"
