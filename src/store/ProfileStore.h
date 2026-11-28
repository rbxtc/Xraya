#pragma once
//
// ProfileStore.h —— 节点 + 订阅的唯一内存模型与持久化通道（T10，技术债偿还）
//
// ============================================================================
// 为什么要有这个类（把临时逻辑抽出来的理由）
//
// 改造前，`MainWindow::onSubscriptionFetched()` 里手写了一段：
//     for (p : m_profiles) arr.append(p.toJson());
//     root = { "version":1, "subscription": host, "profiles": arr };
//     JsonStore::save(Paths::profilesFile(), root);
// 这段代码本身没错，但它把「持久化格式」焊死在界面层，于是四件本该有的能力
// 一件都做不了：
//   · 级联删除：删订阅要连带删节点，界面层不知道"哪些节点属于它"之外的一切；
//   · 孤儿清理：订阅没了、节点还在 → 界面上凭空多出一堆点不动的行；
//   · 去重：同一订阅刷新两次就多一份重复节点，用户以为是自己导错了；
//   · 计数：`subscriptions.json` 的 nodeCount 会长期与真实节点数不符。
// 这些都是**数据层语义**，不该由 1300 行的 MainWindow 承担。
//
// ============================================================================
// 两条关键取舍（写在最前面，避免后来者"顺手改回去"）
//
// ① **显式 save()，修改方法内部不自动落盘。**
//    理由：刷新一个 500 节点的订阅时，若 addProfile 每调一次就写一次盘，
//    就是 500 次「tmp 写完 fsync 再 rename」——磁盘同步在 SSD 上也要毫秒级，
//    500 次 ≈ 秒级卡死；更糟的是中途崩溃会留下"只导入了一半"的文件。
//    所以：修改只动内存 + emit changed()，由调用方在**一批操作结束后**调一次
//    save()。全量重写 2000 条 JSON 也就毫秒级，一次足够。
//    例外：load() 内部会自己调 purgeOrphans()（见下），但 load 本身不写盘 ——
//    孤儿清理要等调用方 save() 才真正落到磁盘，避免"读一次文件就写一次盘"。
//
// ② **version 2 单文件，同时兼容三种旧形态。**
//    写：profiles.json = { "version":2, "profiles":[...], "subscriptions":[...] }
//        （订阅和节点放同一个文件，是因为二者有外键关系：分两个文件写就
//        必然存在"一个成功一个失败"的中间态，孤儿节点正是这么来的）
//    读：还认
//        · version 1 老格式 { "version":1, "subscription":"host", "profiles":[...] }
//          → "subscription" 是订阅**名字**（不是 id），映射成一条稳定 id 的
//            "legacy" 订阅，节点归到它名下，这样老用户升级后节点不会消失；
//        · CONTRACT §3.3 的 { "schemaVersion":1, "nodes":[...] } 键名；
//        · CONTRACT §3.4 的独立 subscriptions.json（profiles.json 里没有
//          subscriptions 键时才读它做补充）。
//    兼容读取的代价只是一段 30 行的分支，而读错的代价是"用户的节点列表没了"。
//
// ============================================================================
// 指针稳定性
//   find() / currentProfile 这类返回 `const Profile *` 的接口，指针指向内部
//   QVector 的元素。任何会改变节点集合的操作（replaceSubscription / addProfile /
//   removeProfile / load）之后指针即失效。UI 侧的正确用法是：改完立刻
//   rebuild 列表，再按行号重新取指针 —— 不要跨修改持有它。
//

#include "Profile.h"
#include "Subscription.h"

#include <QJsonObject>
#include <QObject>
#include <QString>
#include <QStringList>
#include <QVector>

class ProfileStore : public QObject
{
    Q_OBJECT

public:
    // 基数上限（SPEC R10 / CONTRACT §3.3 maxItems）
    static constexpr int kMaxProfiles = 2000;
    static constexpr int kMaxSubscriptions = 50;

    // 手工节点（粘贴导入）的归属 id。它不是一条 Subscription 记录，
    // 因此 purgeOrphans() 必须**放行**它 —— 否则用户手工导入的节点会被当成孤儿清掉。
    static QString manualSubscriptionId();

    // version 1 老格式映射出来的订阅 id。**固定值**而不是每次 load 随机生成：
    // 若每次随机，用户升级后每重启一次节点就会换一个 subscriptionId，
    // 上一轮存的 id 全成孤儿，等于每次启动都清一次数据。
    static QString legacySubscriptionId();

    explicit ProfileStore(QObject *parent = nullptr);
    ~ProfileStore() override;

    // —— 载入 / 保存 ——
    //
    // load() 语义（幂等，可重复调用，每次都是"磁盘状态覆盖内存状态"）：
    //   true  = 载入成功；**文件不存在也算成功**（首次启动的正常路径，得到空 store）
    //   false = 文件损坏或顶层不是对象（JsonStore 已把坏文件改名 .corrupt-<ts>
    //           留证；这里按空数据继续，绝不因为一个坏文件拦死程序启动）
    // 读完会自动跑一次 purgeOrphans()（含 warn 日志，不弹窗），但**不写盘**。
    bool load();
    // 显式落盘。失败时 emit saveFailed(msg) 并返回 false。
    // 刻意不是 const：失败要发 saveFailed 信号，而 Qt 的 signal 在 const 成员里
    // 无法直接 emit（会逼出 const_cast 这种掩盖意图的写法）。
    bool save();

    // —— 节点 ——
    QVector<Profile> profiles() const;
    QVector<Profile> profilesOf(const QString &subscriptionId) const;
    // 返回内部元素指针（失效规则见文件头）。找不到返回 nullptr。
    const Profile *find(const QString &profileId) const;
    int count() const;

    // 整批替换某个订阅的节点（刷新订阅 / 重新导入用）。
    // 语义：**保留**其他订阅的节点，只替换 subscriptionId 匹配的那批。
    // 三件附带保证：
    //   · 幂等：同一份数据连调两次，节点数与 id 都不变（按 server+port+protocol
    //     匹配旧节点并继承其 id / createdAt）—— 否则用户刷新一次订阅，
    //     "正在连接的节点"的 id 就变了，连接状态与列表对不上；
    //   · 批内去重：同批里 server+port+protocol 相同的只留第一条；
    //   · 总量截断：总节点数超过 kMaxProfiles 时截断并置 truncated() 为真。
    void replaceSubscription(const QString &subscriptionId, const QVector<Profile> &profiles);
    // 契约 §11 数据流里的名字（T11 会这么调）。两者完全等价，保留别名只为
    // 让调用点与文档逐字对应，避免有人以为这是两个不同语义。
    void replaceBySubscription(const QString &subscriptionId, const QVector<Profile> &profiles)
    {
        replaceSubscription(subscriptionId, profiles);
    }

    // 手动添加一条。id 为空则生成；id 已存在则整条替换（upsert）。
    void addProfile(const Profile &p);
    bool removeProfile(const QString &profileId);
    bool removeProfiles(const QStringList &ids);

    // 本次会话内是否发生过截断（>2000 条）。导入提示要据此追加"已截断至 2000 条"。
    bool truncated() const { return m_truncated; }

    // 当前内存状态是否已从磁盘载入过（首次启动 load() 成功也会置真）。
    // 界面用它区分"还没载入"与"载入了但是空的"，避免提示文案出错。
    bool isLoaded() const { return m_loaded; }

    // load() 是否把 version 1 旧数据迁移成了本版本格式。
    // load() 自身**不写盘**（理由见文件头"显式 save"），所以"迁移要不要落盘"
    // 由调用方用这个标志决定 —— 界面在启动时看到 true 就补一次 save()，
    // 否则老用户的数据会永远停在旧格式里、每次启动都重迁一遍。
    bool legacyMigrated() const { return m_legacyMigrated; }

    // —— 订阅 ——
    // 返回副本，且 nodeCount 按**当前节点实时重算**（不缓存真相：
    // 缓存会出现"删了节点但分组标题还是 12 个"这种持久性错位）。
    QVector<Subscription> subscriptions() const;
    const Subscription *findSubscription(const QString &subscriptionId) const;

    // 新增或按 id 更新。id 为空时按归一化 URL 查重，避免同一订阅存成两条。
    // 返回 false = 被 50 条上限拒绝（调用方据此生成 XE-SUB-LIMIT-007）。
    bool upsertSubscription(const Subscription &s);

    // 级联删除：删订阅的同时删掉它名下的**全部节点**（本任务的核心价值）。
    // 返回 false = 该 id 既不是订阅也没有节点，什么都没删。
    bool removeSubscription(const QString &subscriptionId);

    // 清理孤儿（subscriptionId 指向已不存在的订阅）。返回清理条数。
    // "manual" 永远放行（手工节点没有订阅记录）。
    int purgeOrphans();

    // 去重：同一订阅内 server+port+protocol 相同的视为重复，保留最先出现的一条。
    // 返回删除条数。
    int deduplicate(const QString &subscriptionId);

    // 清空内存状态（不写盘）。测试与"恢复出厂"用。
    void clear();

    // —— 工具（static，供 T11 导入层复用同一套口径）——

    // URL 归一化（SPEC R7）：trim + scheme/host 小写 + 去尾斜杠 + **保留 query**
    // （机场 token 常在 query 里，丢掉 query 会把不同订阅误判成同一个）。
    static QString normalizeUrl(const QString &url);

    // 去重键：server（小写）| port | protocol。
    static QString dedupKey(const Profile &p);

signals:
    void changed();                 // 任何**实际发生**的修改之后
    void loaded();                  // load() 结束时（无论有无数据）
    void saveFailed(const QString &error);

private:
    // 内部版本：不 emit changed()，供 load() 静默使用。
    int purgeOrphansImpl();
    int deduplicateImpl(const QString &subscriptionId);

    // 新节点落库前补齐身份字段（id / subscriptionId / 时间）。
    // keepSeed = 已有的旧节点（用于幂等继承 id 与 createdAt），可空。
    Profile materialize(const Profile &input, const QString &subscriptionId,
                        const Profile *seed) const;

    // 把内存状态拍成磁盘格式（save() 与测试共用同一套，避免两处手写格式）
    QJsonObject toJsonObject() const;

    QVector<Profile> m_profiles;
    QVector<Subscription> m_subscriptions;
    bool m_loaded = false;
    bool m_truncated = false;
    bool m_legacyMigrated = false;
};
