//
// ProfileStore.cpp —— 实现见头文件的设计说明。
//
// 本文件里所有"为什么这么写"的注释都指向三类真实故障：
//   ① 幂等性丢失 → 用户刷新订阅后"正在连接的节点"从列表里消失；
//   ② 外键不一致 → 订阅删了节点还在（孤儿），或者节点在订阅不在（点不动）；
//   ③ 兼容断裂 → 老用户升级后节点列表清空。
//

#include "store/ProfileStore.h"

#include "AppLog.h"
#include "JsonStore.h"
#include "Paths.h"

#include <QDateTime>
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonValue>
#include <QSet>
#include <QUrl>
#include <QUuid>

#include <algorithm>

namespace {

constexpr char kKeyVersion[] = "version";
constexpr char kKeyProfiles[] = "profiles";
constexpr char kKeyNodes[] = "nodes";           // CONTRACT §3.3 的键名
constexpr char kKeySubscriptions[] = "subscriptions";
constexpr char kKeySubscription[] = "subscription";  // version 1 的"订阅名"字段

constexpr int kCurrentVersion = 2;

// 新节点 id。UUID 去花括号并强制 36 位 —— Profile::validate() 对 id 长度有硬要求。
QString newUuid()
{
    return QUuid::createUuid().toString(QUuid::WithoutBraces);
}

int intOrZero(const QJsonObject &o, const char *key)
{
    const QJsonValue v = o.value(QLatin1String(key));
    return v.isDouble() ? v.toInt() : 0;
}

// 内容比对：忽略 id / subscriptionId / createdAt / updatedAt 这四项"记账字段"，
// 用于判断"这次刷新到底有没有变化"。
// 为什么需要它：refresh 一次订阅时绝大多数节点其实一字未改，若把 updatedAt
// 无条件刷成 now，UI 按"更新时间"排序就会把整个列表打乱，用户会以为全变了。
bool sameContent(const Profile &a, const Profile &b)
{
    QJsonObject ja = a.toJson();
    QJsonObject jb = b.toJson();
    const char *ignored[] = { "id", "subscriptionId", "createdAt", "updatedAt" };
    for (const char *k : ignored) {
        ja.remove(QLatin1String(k));
        jb.remove(QLatin1String(k));
    }
    return ja == jb;
}

} // namespace

// ============================================================================
// 常量与身份
// ============================================================================

QString ProfileStore::manualSubscriptionId()
{
    // 与 CONTRACT §3.1 对 subscriptionId 的约定逐字一致（"手工节点 = manual"）。
    return QStringLiteral("manual");
}

QString ProfileStore::legacySubscriptionId()
{
    // 固定 id：见头文件说明（随机生成会让每次启动都清一遍老数据）。
    return QStringLiteral("legacy-v1");
}

ProfileStore::ProfileStore(QObject *parent)
    : QObject(parent)
{
}

ProfileStore::~ProfileStore() = default;

// ============================================================================
// load / save
// ============================================================================

bool ProfileStore::load()
{
    m_profiles.clear();
    m_subscriptions.clear();
    m_truncated = false;
    m_legacyMigrated = false;

    const QString path = Paths::profilesFile();
    auto doc = JsonStore::load(path);

    if (!doc) {
        // 文件损坏：JsonStore 已经把原文件改名成 .corrupt-<ts> 留证。
        // 这里按"空数据 + 可以继续启动"处理 —— 启动失败比丢数据更糟，
        // 用户至少还能手动把 .corrupt 文件找回来。
        AppLog::instance().warn(
            QStringLiteral("profiles.json 读取失败，按空数据继续：%1").arg(doc.error()));
        m_loaded = true;
        emit loaded();
        return false;
    }

    if (doc->isNull()) {
        // 文件不存在 = 首次启动，属于正常路径，不算失败。
        m_loaded = true;
        emit loaded();
        return true;
    }

    if (!doc->isObject()) {
        AppLog::instance().warn(
            QStringLiteral("profiles.json 顶层不是对象，按空数据继续（文件：%1）").arg(path));
        m_loaded = true;
        emit loaded();
        return false;
    }

    const QJsonObject root = doc->object();

    // —— 版本识别 ——
    // 三种形态都要认（见头文件"两条关键取舍 ②"）：
    //   · version 2（本类自己写的）          → subscriptions + profiles
    //   · version 1（MainWindow 旧代码写的） → subscription(名字) + profiles
    //   · schemaVersion 1（CONTRACT §3.3）   → nodes
    const int version = intOrZero(root, kKeyVersion);
    const bool isLegacyV1 = (version <= 1) && !root.contains(QLatin1String(kKeySubscriptions))
                            && root.contains(QLatin1String(kKeySubscription));

    // —— 节点 ——
    const QJsonArray nodes = root.contains(QLatin1String(kKeyProfiles))
                                 ? root.value(QLatin1String(kKeyProfiles)).toArray()
                                 : root.value(QLatin1String(kKeyNodes)).toArray();

    m_profiles.reserve(nodes.size());
    for (const QJsonValue &v : nodes) {
        if (!v.isObject())
            continue;
        Profile p = Profile::fromJson(v.toObject());
        m_profiles.append(p);
    }

    // —— 订阅 ——
    const QJsonArray subs = root.value(QLatin1String(kKeySubscriptions)).toArray();
    m_subscriptions.reserve(subs.size());
    for (const QJsonValue &v : subs) {
        if (!v.isObject())
            continue;
        m_subscriptions.append(Subscription::fromJson(v.toObject()));
    }

    // 独立 subscriptions.json 的兼容：CONTRACT §3.4 把订阅单独存一份，
    // 只有当 profiles.json 里**没有** subscriptions 键时才去读它做补充，
    // 否则两份同时存在时会互相覆盖，无法判断谁是权威。
    if (m_subscriptions.isEmpty() && !isLegacyV1) {
        auto subsDoc = JsonStore::load(Paths::subsFile());
        if (subsDoc && subsDoc->isObject()) {
            const QJsonArray arr =
                subsDoc->object().value(QLatin1String(kKeySubscriptions)).toArray();
            for (const QJsonValue &v : arr) {
                if (v.isObject())
                    m_subscriptions.append(Subscription::fromJson(v.toObject()));
            }
        }
    }

    // —— version 1 → 默认订阅 ——
    if (isLegacyV1) {
        Subscription legacy;
        legacy.id = legacySubscriptionId();
        legacy.name = root.value(QLatin1String(kKeySubscription)).toString().trimmed();
        if (legacy.name.isEmpty())
            legacy.name = QStringLiteral("历史订阅");
        // 旧格式只存了订阅**名字**（旧代码写的是 QUrl(url).host()），
        // 原始 URL 已经丢失。这里不编造 URL —— 空 url 表示"不可再刷新"，
        // 用户下次粘贴完整订阅链接时会作为新订阅导入（R7 归一化查重）。
        legacy.url = QString();
        if (legacy.name.size() > kMaxSubscriptionNameLength)
            legacy.name.truncate(kMaxSubscriptionNameLength);
        m_subscriptions.append(legacy);

        // 旧代码落盘时**从不**给节点填 subscriptionId（解析器只产出 draft），
        // 所以老数据的 subscriptionId 全是空串。这里统一归到 legacy 名下，
        // 否则 purgeOrphans() 会把用户攒了半年的节点当成孤儿全删掉。
        for (Profile &p : m_profiles) {
            if (p.subscriptionId.isEmpty())
                p.subscriptionId = legacy.id;
            if (p.id.isEmpty())
                p.id = newUuid();
            if (!p.createdAt.isValid())
                p.createdAt = QDateTime::currentDateTimeUtc();
            if (!p.updatedAt.isValid())
                p.updatedAt = p.createdAt;
        }
        m_legacyMigrated = true;
        AppLog::instance().info(
            QStringLiteral("已把 version 1 旧数据迁移为订阅「%1」（%2 个节点）")
                .arg(legacy.name)
                .arg(m_profiles.size()));
    }

    // —— 兜底补齐身份字段 ——
    // 任何格式里 subscriptionId 为空的节点都当成手工节点（手工粘贴确实没有订阅记录）。
    // 放在这里而不是 purgeOrphans 里，是因为"删数据"绝不该是补数据的副产品。
    int filled = 0;
    for (Profile &p : m_profiles) {
        if (p.subscriptionId.isEmpty()) {
            p.subscriptionId = manualSubscriptionId();
            ++filled;
        }
        if (p.id.isEmpty()) {
            p.id = newUuid();
            ++filled;
        }
        if (!p.createdAt.isValid())
            p.createdAt = QDateTime::currentDateTimeUtc();
        if (!p.updatedAt.isValid())
            p.updatedAt = p.createdAt;
        // 派生属性永远由 protocol 反推，不信磁盘上可能被手改的结果
        p.supported = isKernelSupported(p.protocol);
    }
    if (filled > 0) {
        AppLog::instance().info(
            QStringLiteral("载入时补齐了 %1 个缺失的身份字段（id / subscriptionId）").arg(filled));
    }

    // —— 总量上限 ——
    // 上限挡在**读**这一侧而不只是写侧：用户手改文件塞 5000 条时，
    // 内存里也只该有 2000 条，否则 UI 渲染会直接卡住。
    if (m_profiles.size() > kMaxProfiles) {
        AppLog::instance().warn(QStringLiteral("profiles.json 超过 %1 条，已截断（原 %2 条）")
                                    .arg(kMaxProfiles)
                                    .arg(m_profiles.size()));
        m_profiles.resize(kMaxProfiles);
        m_truncated = true;
    }
    if (m_subscriptions.size() > kMaxSubscriptions) {
        AppLog::instance().warn(QStringLiteral("subscriptions 超过 %1 条，已截断（原 %2 条）")
                                    .arg(kMaxSubscriptions)
                                    .arg(m_subscriptions.size()));
        m_subscriptions.resize(kMaxSubscriptions);
    }

    // 启动时扫一次孤儿（SPEC：warning，不弹窗）。**不写盘** ——
    // 读一次文件就写一次盘，会让"只读浏览"也改动用户的文件时间戳，
    // 也让 .bak 备份被无意义地刷掉。
    const int orphans = purgeOrphansImpl();
    if (orphans > 0) {
        AppLog::instance().warn(
            QStringLiteral("清理了 %1 个孤儿节点（所属订阅已不存在）").arg(orphans));
    }

    m_loaded = true;
    emit loaded();
    return true;
}

QJsonObject ProfileStore::toJsonObject() const
{
    QJsonArray profileArray;
    for (const Profile &p : m_profiles)
        profileArray.append(p.toJson());

    // nodeCount 落盘时按实时值写，但读回来仍会重算（见 subscriptions() 的注释）。
    // 写它是为了让用户 `jq` 一眼能看到条数，不是为了让程序信任它。
    QJsonArray subArray;
    for (const Subscription &s : m_subscriptions) {
        Subscription copy = s;
        copy.nodeCount = 0;
        for (const Profile &p : m_profiles) {
            if (p.subscriptionId == s.id)
                ++copy.nodeCount;
        }
        subArray.append(copy.toJson());
    }

    QJsonObject root;
    root.insert(QLatin1String(kKeyVersion), kCurrentVersion);
    root.insert(QLatin1String(kKeyProfiles), profileArray);
    root.insert(QLatin1String(kKeySubscriptions), subArray);
    return root;
}

bool ProfileStore::save()
{
    const QString path = Paths::profilesFile();

    // 落盘前先留一份 .bak：JSON 再原子写也挡不住"逻辑写坏了"，
    // 而 nodeCount/级联删除这类批量操作一旦写错就是整份列表没了。
    JsonStore::backup(path);

    auto saved = JsonStore::save(path, QJsonDocument(toJsonObject()));
    if (!saved) {
        const QString msg =
            QStringLiteral("节点保存失败（%1）：%2").arg(path, saved.error());
        AppLog::instance().error(msg);
        emit saveFailed(saved.error());
        return false;
    }
    return true;
}

// ============================================================================
// 节点读取
// ============================================================================

QVector<Profile> ProfileStore::profiles() const
{
    return m_profiles;
}

QVector<Profile> ProfileStore::profilesOf(const QString &subscriptionId) const
{
    QVector<Profile> out;
    for (const Profile &p : m_profiles) {
        if (p.subscriptionId == subscriptionId)
            out.append(p);
    }
    return out;
}

const Profile *ProfileStore::find(const QString &profileId) const
{
    if (profileId.isEmpty())
        return nullptr;
    for (const Profile &p : m_profiles) {
        if (p.id == profileId)
            return &p;
    }
    return nullptr;
}

int ProfileStore::count() const
{
    return static_cast<int>(m_profiles.size());
}

QString ProfileStore::dedupKey(const Profile &p)
{
    // server 小写：域名大小写不敏感，同一台机器的 "US1.Example.COM" 与
    // "us1.example.com" 必须算重复，否则刷新一次订阅就会多出一份。
    // 协议用枚举序号而非显示名：显示名可能将来改文案，序号稳定。
    return QStringLiteral("%1|%2|%3")
        .arg(p.server.trimmed().toLower())
        .arg(p.port)
        .arg(static_cast<int>(p.protocol));
}

// ============================================================================
// 节点写入
// ============================================================================

Profile ProfileStore::materialize(const Profile &input, const QString &subscriptionId,
                                  const Profile *seed) const
{
    Profile p = input;
    const QDateTime now = QDateTime::currentDateTimeUtc();

    if (p.subscriptionId.isEmpty())
        p.subscriptionId = subscriptionId;
    if (p.subscriptionId.isEmpty())
        p.subscriptionId = manualSubscriptionId();

    if (seed != nullptr) {
        // 幂等核心：同一条节点（server+port+protocol 相同）复用旧 id 与 createdAt。
        // 不复用的话，用户"刷新订阅"后正在连接的节点 id 变了，
        // ConnectionController 记的 profileId 就成了野指针，UI 会显示"未连接"
        // 而内核其实还在跑 —— 这类错位极难排查。
        if (p.id.isEmpty())
            p.id = seed->id;
        p.createdAt = seed->createdAt.isValid() ? seed->createdAt : now;
        // 内容没变就不动 updatedAt（见 sameContent 的理由）。
        p.updatedAt = sameContent(input, *seed) ? (seed->updatedAt.isValid() ? seed->updatedAt : now)
                                                : now;
    } else {
        if (p.id.isEmpty())
            p.id = newUuid();
        if (!p.createdAt.isValid())
            p.createdAt = now;
        p.updatedAt = now;
    }

    // 派生属性：不信任入参里的 supported（可能来自旧文件或手改）
    p.supported = isKernelSupported(p.protocol);
    return p;
}

void ProfileStore::replaceSubscription(const QString &subscriptionId,
                                       const QVector<Profile> &profiles)
{
    if (subscriptionId.isEmpty())
        return;

    m_truncated = false;

    // ① 旧数据留作 seed 表：key → 旧节点（同订阅内按 key 唯一）
    QHash<QString, const Profile *> seeds;
    for (const Profile &old : m_profiles) {
        if (old.subscriptionId == subscriptionId)
            seeds.insert(dedupKey(old), &old);
    }

    // ② 其他订阅的节点原样保留 —— 这是"只替换目标订阅"的语义保证。
    //    注意：这里刻意不做任何 re-materialize，所以别的订阅的 id / updatedAt
    //    一个字节都不会变（T10 验收项明确要求）。
    QVector<Profile> next;
    next.reserve(m_profiles.size());
    for (const Profile &old : m_profiles) {
        if (old.subscriptionId != subscriptionId)
            next.append(old);
    }

    // ③ 批内去重 + 幂等继承 + 总量截断
    QSet<QString> seen;
    for (const Profile &draft : profiles) {
        const QString key = dedupKey(draft);
        if (seen.contains(key))
            continue;  // 批内重复：同一份订阅里重复出现同一台机器，只留第一条
        seen.insert(key);

        if (next.size() >= static_cast<qsizetype>(kMaxProfiles)) {
            m_truncated = true;   // 超限：截断并置标志，UI 提示"已截断至 2000 条"
            continue;
        }
        const Profile *seed = seeds.value(key, nullptr);
        next.append(materialize(draft, subscriptionId, seed));
    }
    m_profiles = std::move(next);
    emit changed();
}

void ProfileStore::addProfile(const Profile &p)
{
    const Profile *seed = nullptr;
    // 同一条（同 id 或同 key）已存在则视为替换，避免手工导入出重复行
    for (const Profile &old : m_profiles) {
        if ((!p.id.isEmpty() && old.id == p.id)
            || (old.subscriptionId == p.subscriptionId && dedupKey(old) == dedupKey(p))) {
            seed = &old;
            break;
        }
    }

    if (seed != nullptr) {
        const auto index = static_cast<qsizetype>(seed - m_profiles.constData());
        m_profiles[index] = materialize(p, p.subscriptionId, seed);
        emit changed();
        return;
    }

    if (m_profiles.size() >= static_cast<qsizetype>(kMaxProfiles)) {
        m_truncated = true;
        AppLog::instance().warn(
            QStringLiteral("节点数已达上限 %1，新节点未写入").arg(kMaxProfiles));
        return;
    }

    m_profiles.append(materialize(p, p.subscriptionId, nullptr));
    emit changed();
}

bool ProfileStore::removeProfile(const QString &profileId)
{
    return removeProfiles(QStringList{ profileId });
}

bool ProfileStore::removeProfiles(const QStringList &ids)
{
    if (ids.isEmpty())
        return false;
    const QSet<QString> wanted(ids.cbegin(), ids.cend());
    const auto before = m_profiles.size();
    m_profiles.erase(std::remove_if(m_profiles.begin(), m_profiles.end(),
                                    [&wanted](const Profile &p) { return wanted.contains(p.id); }),
                     m_profiles.end());
    const bool removed = m_profiles.size() != before;
    if (removed)
        emit changed();
    return removed;
}

// ============================================================================
// 订阅
// ============================================================================

QVector<Subscription> ProfileStore::subscriptions() const
{
    QVector<Subscription> out = m_subscriptions;
    // nodeCount 实时重算，**不信任**落盘值也不缓存：
    // 缓存过一次就会出现"删了节点但分组标题还是 12 个"，而且这种错位会
    // 一直持续到下次重启，用户完全无法理解。
    for (Subscription &s : out) {
        s.nodeCount = 0;
        for (const Profile &p : m_profiles) {
            if (p.subscriptionId == s.id)
                ++s.nodeCount;
        }
    }
    return out;
}

const Subscription *ProfileStore::findSubscription(const QString &subscriptionId) const
{
    for (const Subscription &s : m_subscriptions) {
        if (s.id == subscriptionId)
            return &s;
    }
    return nullptr;
}

bool ProfileStore::upsertSubscription(const Subscription &s)
{
    // ① 按 id 命中 → 更新（保留 id）
    for (int i = 0; i < m_subscriptions.size(); ++i) {
        if (!s.id.isEmpty() && m_subscriptions.at(i).id == s.id) {
            Subscription copy = s;
            // 名称上限在 Subscription 侧已定义；这里做兜底截断，
            // 保证落盘值永远满足 Schema（maxLength: 40）。
            if (copy.name.size() > kMaxSubscriptionNameLength)
                copy.name.truncate(kMaxSubscriptionNameLength);
            m_subscriptions[i] = copy;
            emit changed();
            return true;
        }
    }

    // ② 按归一化 URL 命中 → 视为"同一订阅再次导入"（SPEC R7）：
    //    保留原 id（否则该订阅的节点会瞬间变成孤儿），更新其余字段。
    //    这就是旧临时代码做不到的"重复导入不产生重复节点"的前提。
    const QString normalized = normalizeUrl(s.url);
    if (!normalized.isEmpty()) {
        for (int i = 0; i < m_subscriptions.size(); ++i) {
            if (normalizeUrl(m_subscriptions.at(i).url) == normalized) {
                Subscription copy = s;
                copy.id = m_subscriptions.at(i).id;
                if (copy.name.size() > kMaxSubscriptionNameLength)
                    copy.name.truncate(kMaxSubscriptionNameLength);
                m_subscriptions[i] = copy;
                emit changed();
                return true;
            }
        }
    }

    // ③ 新增：受 50 条上限约束（SPEC R10 → XE-SUB-LIMIT-007）
    if (m_subscriptions.size() >= static_cast<qsizetype>(kMaxSubscriptions)) {
        AppLog::instance().warn(QStringLiteral("订阅数已达上限 %1，拒绝新增").arg(kMaxSubscriptions));
        return false;
    }

    Subscription copy = s;
    if (copy.id.isEmpty())
        copy.id = newUuid();
    if (copy.name.size() > kMaxSubscriptionNameLength)
        copy.name.truncate(kMaxSubscriptionNameLength);
    m_subscriptions.append(copy);
    emit changed();
    return true;
}

bool ProfileStore::removeSubscription(const QString &subscriptionId)
{
    if (subscriptionId.isEmpty())
        return false;

    const auto subBefore = m_subscriptions.size();
    m_subscriptions.erase(std::remove_if(m_subscriptions.begin(), m_subscriptions.end(),
                                         [&subscriptionId](const Subscription &s) {
                                             return s.id == subscriptionId;
                                         }),
                          m_subscriptions.end());
    const bool subRemoved = m_subscriptions.size() != subBefore;

    // —— 级联 ——
    // 这是本模块存在的第一号理由：删订阅必须连带删节点。
    // 少了这一步，subscriptions.json 少一条、profiles.json 里那一批节点却还在，
    // 于是节点页出现"没有分组、点了也没反应"的幽灵行（孤儿）。
    const auto profBefore = m_profiles.size();
    m_profiles.erase(std::remove_if(m_profiles.begin(), m_profiles.end(),
                                    [&subscriptionId](const Profile &p) {
                                        return p.subscriptionId == subscriptionId;
                                    }),
                     m_profiles.end());
    const bool nodesRemoved = m_profiles.size() != profBefore;

    if (subRemoved || nodesRemoved)
        emit changed();
    return subRemoved || nodesRemoved;
}

int ProfileStore::purgeOrphansImpl()
{
    // 合法归属：已登记的订阅 id + 手工节点伪订阅。
    // 注意 "manual" 必须放行：粘贴导入的节点本来就没有 Subscription 记录，
    // 若把它当孤儿清掉，用户每次启动都会丢一次手工节点。
    QSet<QString> known;
    known.insert(manualSubscriptionId());
    for (const Subscription &s : m_subscriptions)
        known.insert(s.id);

    const auto before = m_profiles.size();
    m_profiles.erase(std::remove_if(m_profiles.begin(), m_profiles.end(),
                                    [&known](const Profile &p) {
                                        return !known.contains(p.subscriptionId);
                                    }),
                     m_profiles.end());
    return static_cast<int>(before - m_profiles.size());
}

int ProfileStore::purgeOrphans()
{
    const int removed = purgeOrphansImpl();
    if (removed > 0) {
        AppLog::instance().warn(
            QStringLiteral("清理了 %1 个孤儿节点（所属订阅已不存在）").arg(removed));
        emit changed();
    }
    return removed;
}

int ProfileStore::deduplicateImpl(const QString &subscriptionId)
{
    QSet<QString> seen;
    const auto before = m_profiles.size();
    m_profiles.erase(std::remove_if(m_profiles.begin(), m_profiles.end(),
                                    [&](const Profile &p) {
                                        if (p.subscriptionId != subscriptionId)
                                            return false;   // 别的订阅不参与
                                        const QString key = dedupKey(p);
                                        if (seen.contains(key))
                                            return true;    // 重复：删掉后出现的那条
                                        seen.insert(key);
                                        return false;
                                    }),
                     m_profiles.end());
    return static_cast<int>(before - m_profiles.size());
}

int ProfileStore::deduplicate(const QString &subscriptionId)
{
    const int removed = deduplicateImpl(subscriptionId);
    if (removed > 0) {
        AppLog::instance().info(QStringLiteral("订阅 %1 内去重，删除 %2 条重复节点")
                                    .arg(subscriptionId)
                                    .arg(removed));
        emit changed();
    }
    return removed;
}

void ProfileStore::clear()
{
    m_profiles.clear();
    m_subscriptions.clear();
    m_truncated = false;
    m_legacyMigrated = false;
    m_loaded = false;
    emit changed();
}

// ============================================================================
// URL 归一化（SPEC R7）
// ============================================================================

QString ProfileStore::normalizeUrl(const QString &url)
{
    const QString trimmed = url.trimmed();
    if (trimmed.isEmpty())
        return QString();

    QUrl parsed(trimmed, QUrl::StrictMode);
    if (!parsed.isValid() || parsed.scheme().isEmpty() || parsed.host().isEmpty()) {
        // 不是可解析的 URL（例如被手工写坏的行）：只做 trim，保持"能比就比"，
        // 绝不因为一条脏数据让整次导入失败。
        return trimmed;
    }

    parsed.setScheme(parsed.scheme().toLower());
    parsed.setHost(parsed.host().toLower());

    // 去掉结尾的 '/'（但保留根路径为空，避免 "https://a.com/" 与
    // "https://a.com" 被当成两个不同订阅 —— 它们指向同一个机场入口）。
    QString path = parsed.path();
    while (path.endsWith(QLatin1Char('/')))
        path.chop(1);
    parsed.setPath(path);

    // query **保留原样**：机场 token 几乎都在 query 里（?token=xxx），
    // 丢掉 query 会把两个不同订阅判成同一个，用户点"重新拉取"就拉错了机场。
    // 用 FullyEncoded 而不是 FullyDecoded：入参本来就是"已编码的 URL 文本"，
    // FullyEncoded 能逐字往返；选 FullyDecoded 时 Qt 会直接拒绝序列化
    // （QUrl::FullyDecoded is not permitted when reconstructing the full URL）。
    return parsed.toString(QUrl::FullyEncoded);
}
