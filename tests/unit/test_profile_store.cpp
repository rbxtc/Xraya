//
// test_profile_store.cpp —— ProfileStore 的契约测试（T10）
//
// 断言对象都是"会让用户丢节点 / 出现幽灵行"的行为，不是实现细节：
//   ① 往返：save → load 后数据一致（含订阅、节点、时间字段）
//   ② 幂等：同一份订阅连刷两次，节点数与 id 都不变
//   ③ 隔离：replaceSubscription 只替换目标订阅，别的订阅一个字节都不动
//   ④ 级联：removeSubscription 连带删掉它名下的全部节点
//   ⑤ 孤儿：profiles.json 里出现不存在的 subscriptionId → load() 后被清掉
//   ⑥ 去重：同订阅内 server+port+protocol 相同只留一条
//   ⑦ 兼容：version 1 旧格式（MainWindow 老代码写的）能读进来，节点不丢
//   ⑧ 上限：塞 2500 条 → 内存里 2000 条且 truncated()==true
//   ⑨ URL 归一化：仅大小写/尾斜杠不同算同一订阅；query 不同算不同订阅
//
// 所有用例都走 Paths::setOverrideRoot(QTemporaryDir)，绝不碰真实 ~/.local/share/Xraya。
//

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

// 每个用例独立的临时数据根；析构解除重定向，用例之间互不污染。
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

// 造一条结构合法的节点（vmess + tcp，凭据齐全，过得了 Profile::validate）。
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

// 直接往磁盘塞一个 JSON（模拟"用户手改文件"/"旧版本留下的数据"）。
bool writeRaw(const QString &path, const QJsonObject &root)
{
    return JsonStore::save(path, QJsonDocument(root)).has_value();
}

} // namespace

// ============================================================================
// ProfileStore
// ============================================================================
class ProfileStoreTest : public QObject
{
    Q_OBJECT

private slots:
    // ① 往返：save 后重新 load，节点与订阅都一致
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

        // id 与时间戳必须原样往返：否则"重启后正在连接的节点"会找不到
        QCOMPARE(reloaded.profiles().at(0).id, store.profiles().at(0).id);
        QCOMPARE(reloaded.profiles().at(0).createdAt.toSecsSinceEpoch(),
                 store.profiles().at(0).createdAt.toSecsSinceEpoch());
        QVERIFY(reloaded.find(store.profiles().at(1).id) != nullptr);
    }

    // ①b 落盘格式：version==2，且 profiles / subscriptions 两个键都在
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

    // ② 幂等：同一份数据连刷两次 → 数量不变、id 不变、updatedAt 不变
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
        // 幂等的前提：id 必须是 36 位 UUID（Profile::validate 的硬要求）
        QVERIFY(!idsAfterSecond.isEmpty());
        QCOMPARE(idsAfterSecond.first().size(), 36);
    }

    // ③ 隔离：替换 A 的节点不能动 B 的节点（id 与 updatedAt 逐条比对）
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

        // 刷新 A：内容变了（端口变化），B 必须纹丝不动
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

    // ④ 级联：删订阅 → 它的节点全没了，别的订阅还在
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

        // 真正落盘后重读，级联结果不能"复活"
        QVERIFY(store.save());
        ProfileStore reloaded;
        QVERIFY(reloaded.load());
        QCOMPARE(reloaded.count(), 1);
        QCOMPARE(reloaded.subscriptions().size(), 1);
    }

    // ⑤ 孤儿清理：磁盘上有指向不存在订阅的节点 → load() 后消失
    void loadPurgesOrphans()
    {
        ScopedDataRoot scoped;

        // 手工造一份"订阅已没了但节点还在"的文件
        QJsonObject root;
        root.insert(QStringLiteral("version"), 2);
        QJsonArray profiles;
        QJsonObject orphan =
            makeProfile(QStringLiteral("孤儿节点"), QStringLiteral("ghost.example.com"), 443).toJson();
        // subscriptionId 指向一个**不存在**的订阅（模拟手改文件 / 旧版本留下的脏数据）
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
        QCOMPARE(store.purgeOrphans(), 0);   // 已经是干净的

        // 反向断言：手工节点（manual）**不是**孤儿，不能被清掉
        ProfileStore store2;
        store2.addProfile(makeProfile(QStringLiteral("手工节点"), QStringLiteral("manual.example.com"), 443));
        QVERIFY(store2.save());
        ProfileStore store3;
        QVERIFY(store3.load());
        QCOMPARE(store3.count(), 1);
        QCOMPARE(store3.profiles().first().subscriptionId, ProfileStore::manualSubscriptionId());
    }

    // ⑤b purgeOrphans：删订阅时若有人绕过级联（手改文件/旧版本），显式扫一遍能兜住
    void purgeOrphansRemovesDanglingSubscriptionIds()
    {
        ScopedDataRoot scoped;
        ProfileStore store;
        store.upsertSubscription(makeSubscription(
            QStringLiteral("sub-a"), QStringLiteral("机场 A"), QStringLiteral("https://a.example.com/sub")));
        store.replaceSubscription(QStringLiteral("sub-a"),
                                  { makeProfile(QStringLiteral("A1"), QStringLiteral("a1.example.com"), 443) });

        // 模拟"订阅记录被外部删掉"：先落盘，再手改文件去掉 subscriptions
        QVERIFY(store.save());
        auto doc = JsonStore::load(Paths::profilesFile());
        QVERIFY(doc.has_value());
        QJsonObject root = doc->object();
        root.insert(QStringLiteral("subscriptions"), QJsonArray());
        QVERIFY(writeRaw(Paths::profilesFile(), root));

        ProfileStore fresh;
        QVERIFY(fresh.load());          // load 内部就会扫一次孤儿
        QCOMPARE(fresh.count(), 0);
        QCOMPARE(fresh.subscriptions().size(), 0);
    }

    // ⑥ 去重：同订阅内 server+port+protocol 相同的只留一条
    void deduplicateRemovesSameServerPortProtocol()
    {
        ScopedDataRoot scoped;
        ProfileStore store;
        store.upsertSubscription(makeSubscription(
            QStringLiteral("sub-a"), QStringLiteral("机场 A"), QStringLiteral("https://a.example.com/sub")));

        Profile p1 = makeProfile(QStringLiteral("东京 01"), QStringLiteral("dup.example.com"), 443);
        Profile p2 = makeProfile(QStringLiteral("东京 01 副本"), QStringLiteral("dup.example.com"), 443);
        Profile p3 = makeProfile(QStringLiteral("东京 01 换端口"), QStringLiteral("dup.example.com"), 8443);
        // 服务端写的域名大小写不同，必须仍算重复
        Profile p4 = makeProfile(QStringLiteral("东京 01 大写域"), QStringLiteral("DUP.example.com"), 443);
        store.replaceSubscription(QStringLiteral("sub-a"), { p1, p2, p3, p4 });

        // replaceSubscription 已做批内去重 → 2 条（443 与 8443）
        QCOMPARE(store.count(), 2);

        // 再显式调一次 deduplicate：已经干净，应返回 0
        QCOMPARE(store.deduplicate(QStringLiteral("sub-a")), 0);

        // 另一组：同 server+port+protocol 但**不同订阅** → 不算重复，各留一条
        store.upsertSubscription(makeSubscription(
            QStringLiteral("sub-b"), QStringLiteral("机场 B"), QStringLiteral("https://b.example.com/sub")));
        store.replaceSubscription(QStringLiteral("sub-b"),
                                  { makeProfile(QStringLiteral("B 侧同机器"), QStringLiteral("dup.example.com"), 443) });
        QCOMPARE(store.count(), 3);   // A 的 2 条 + B 的 1 条
        QCOMPARE(store.deduplicate(QStringLiteral("sub-b")), 0);
        QCOMPARE(store.count(), 3);
    }

    // ⑦ 兼容 version 1 旧格式（MainWindow 老代码写的）
    void loadsVersionOneLegacyFormat()
    {
        ScopedDataRoot scoped;

        QJsonObject root;
        root.insert(QStringLiteral("version"), 1);
        root.insert(QStringLiteral("subscription"), QStringLiteral("airport.example.com"));
        QJsonArray profiles;
        // 旧代码落盘的节点**没有** subscriptionId / id / createdAt（解析器只产出 draft）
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
        // 节点必须归到迁移出来的订阅名下，否则下次 load 会被当孤儿清掉
        QCOMPARE(store.profiles().first().subscriptionId, ProfileStore::legacySubscriptionId());
        QCOMPARE(store.profiles().first().id.size(), 36);
        QVERIFY(store.profiles().first().createdAt.isValid());

        // 迁移后落盘 → 再读一次，节点不能丢（这是"升级一次就清空"的守门断言）
        QVERIFY(store.save());
        ProfileStore reloaded;
        QVERIFY(reloaded.load());
        QCOMPARE(reloaded.count(), 1);
    }

    // ⑦b 兼容 CONTRACT §3.3 的 schemaVersion/nodes 键名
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
        // 没有订阅记录，节点归 manual（不是孤儿）
        QCOMPARE(store.count(), 1);
        QCOMPARE(store.profiles().first().subscriptionId, ProfileStore::manualSubscriptionId());
    }

    // ⑧ 上限：塞 2500 条 → 内存 2000 条且 truncated 为真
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
        // 2500 条塞 50 条订阅：每条 50 个节点，避免全部落到 manual 也便于观察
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

    // ⑧b 上限：replaceSubscription 超限时截断并置 flags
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

    // ⑤c 孤儿清理必须留 warn 日志（T10 验收：warning，不弹窗）
    void orphanPurgeIsLoggedAsWarning()
    {
        ScopedDataRoot scoped;

        // 日志重定向到内存即可：本用例断言的是"有没有这条记录"，不是文件内容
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

        // 必须能在内存环形缓冲里找到这条 WARN：孤儿清理是静默操作，
        // 若连日志都没有，用户永远不知道为什么节点少了。
        const QStringList lines = AppLog::instance().recentLines();
        const bool found = std::any_of(lines.cbegin(), lines.cend(), [](const QString &line) {
            return line.contains(QLatin1String("WARN"))
                   && line.contains(QStringLiteral("孤儿"));
        });
        QVERIFY2(found, qPrintable(QStringLiteral("孤儿清理必须留 WARN 日志，实际日志：\n%1")
                                       .arg(lines.join(QLatin1Char('\n')))));
    }

    // ⑨ URL 归一化：大小写/尾斜杠等价，query 差异不等价
    void urlNormalizationKeepsQueryButIgnoresCaseAndTrailingSlash()
    {
        const QString a = ProfileStore::normalizeUrl(QStringLiteral("HTTPS://A.com/sub/?token=x"));
        const QString b = ProfileStore::normalizeUrl(QStringLiteral("https://a.com/sub?token=x"));
        QCOMPARE(a, b);

        // 尾斜杠不同也算同一个订阅（同一机场入口的两种写法）
        QCOMPARE(ProfileStore::normalizeUrl(QStringLiteral("https://a.com/sub")),
                 ProfileStore::normalizeUrl(QStringLiteral("https://a.com/sub/")));

        // query 不同 → 不同订阅（机场 token 在 query 里，绝不能合并）
        const QString c = ProfileStore::normalizeUrl(QStringLiteral("https://a.com/sub?token=y"));
        QVERIFY2(a != c, "query 不同必须判为不同订阅，否则会拉错机场");

        // upsert 层验证：同一 URL 大小写不同 → 只有一条订阅
        ScopedDataRoot scoped;
        ProfileStore store;
        QVERIFY(store.upsertSubscription(makeSubscription(
            QString(), QStringLiteral("机场 A"), QStringLiteral("HTTPS://A.com/sub/?token=x"))));
        QVERIFY(store.upsertSubscription(makeSubscription(
            QString(), QStringLiteral("机场 A 再次导入"), QStringLiteral("https://a.com/sub?token=x"))));
        QCOMPARE(store.subscriptions().size(), 1);

        // query 不同 → 真的新增一条
        QVERIFY(store.upsertSubscription(makeSubscription(
            QString(), QStringLiteral("机场 A 另一个 token"), QStringLiteral("https://a.com/sub?token=y"))));
        QCOMPARE(store.subscriptions().size(), 2);
    }

    // ⑨b 重复导入同一订阅：订阅数不变、节点数不变、id 不变
    //     —— 这是本任务"去重"价值的最终验收口径（旧临时代码做不到）
    void reimportingSameSubscriptionDoesNotDuplicate()
    {
        ScopedDataRoot scoped;
        const QString url = QStringLiteral("https://airport.example.com/api/v1/client?token=abc");

        // 注意：lambda 里不能用 QVERIFY（它在失败时直接 return，非 void lambda
        // 里编译不过），所以这里把 upsert 的结果带出来在外面断言。
        QString firstId;
        bool upsertOk = false;
        auto importOnce = [&url, &firstId, &upsertOk](ProfileStore &store) {
            Subscription sub;
            sub.url = url;
            sub.name = QStringLiteral("机场 A");
            upsertOk = store.upsertSubscription(sub);
            // upsert 可能复用已有 id：重新查一次拿到真正生效的 id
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

        // 再导一次（URL 大小写与尾斜杠都不同，仍必须认成同一个订阅）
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

    // ⑩ 订阅上限 50：第 51 条被拒绝（XE-SUB-LIMIT-007 的判定点）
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

    // ⑪ 损坏文件：不改名崩溃，按空数据继续（JsonStore 已留 .corrupt 证据）
    void loadWithCorruptFileContinuesEmpty()
    {
        ScopedDataRoot scoped;
        QFile f(Paths::profilesFile());
        QVERIFY(f.open(QIODevice::WriteOnly));
        f.write("{ 这不是 JSON");
        f.close();

        ProfileStore store;
        // 返回 false（本次读取失败），但内存必须是干净的空状态，不能半残
        QVERIFY(!store.load());
        QCOMPARE(store.count(), 0);
        QCOMPARE(store.subscriptions().size(), 0);

        // 能继续工作：重新建数据 + 落盘
        QVERIFY(store.upsertSubscription(makeSubscription(
            QStringLiteral("sub-new"), QStringLiteral("新订阅"), QStringLiteral("https://new.example.com/sub"))));
        store.replaceSubscription(QStringLiteral("sub-new"),
                                  { makeProfile(QStringLiteral("新节点"), QStringLiteral("n.example.com"), 443) });
        QVERIFY(store.save());
        QCOMPARE(store.count(), 1);
    }

    // ⑫ 信号：changed() 只在真正改动时发（UI 靠它决定要不要重建列表）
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

        // 删不存在的东西：不该发 changed（否则 UI 会无意义地重建列表）
        QVERIFY(!store.removeProfile(QStringLiteral("no-such-id")));
        QCOMPARE(changedSpy.count(), 2);

        QVERIFY(store.removeSubscription(QStringLiteral("sub-a")));
        QCOMPARE(changedSpy.count(), 3);
    }
};

XRAYA_REGISTER_TEST(ProfileStoreTest)

#include "test_profile_store.moc"
