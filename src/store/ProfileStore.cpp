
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
constexpr char kKeyNodes[] = "nodes";
constexpr char kKeySubscriptions[] = "subscriptions";
constexpr char kKeySubscription[] = "subscription";

constexpr int kCurrentVersion = 2;

QString newUuid()
{
    return QUuid::createUuid().toString(QUuid::WithoutBraces);
}

int intOrZero(const QJsonObject &o, const char *key)
{
    const QJsonValue v = o.value(QLatin1String(key));
    return v.isDouble() ? v.toInt() : 0;
}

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

QString ProfileStore::manualSubscriptionId()
{
    return QStringLiteral("manual");
}

QString ProfileStore::legacySubscriptionId()
{
    return QStringLiteral("legacy-v1");
}

ProfileStore::ProfileStore(QObject *parent)
    : QObject(parent)
{
}

ProfileStore::~ProfileStore() = default;

// load / save

bool ProfileStore::load()
{
    m_profiles.clear();
    m_subscriptions.clear();
    m_truncated = false;
    m_legacyMigrated = false;

    const QString path = Paths::profilesFile();
    auto doc = JsonStore::load(path);

    if (!doc) {
        AppLog::instance().warn(
            QStringLiteral("profiles.json 读取失败，按空数据继续：%1").arg(doc.error()));
        m_loaded = true;
        emit loaded();
        return false;
    }

    if (doc->isNull()) {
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

    const int version = intOrZero(root, kKeyVersion);
    const bool isLegacyV1 = (version <= 1) && !root.contains(QLatin1String(kKeySubscriptions))
                            && root.contains(QLatin1String(kKeySubscription));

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

    const QJsonArray subs = root.value(QLatin1String(kKeySubscriptions)).toArray();
    m_subscriptions.reserve(subs.size());
    for (const QJsonValue &v : subs) {
        if (!v.isObject())
            continue;
        m_subscriptions.append(Subscription::fromJson(v.toObject()));
    }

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

    if (isLegacyV1) {
        Subscription legacy;
        legacy.id = legacySubscriptionId();
        legacy.name = root.value(QLatin1String(kKeySubscription)).toString().trimmed();
        if (legacy.name.isEmpty())
            legacy.name = QStringLiteral("历史订阅");
        legacy.url = QString();
        if (legacy.name.size() > kMaxSubscriptionNameLength)
            legacy.name.truncate(kMaxSubscriptionNameLength);
        m_subscriptions.append(legacy);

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
        p.supported = isKernelSupported(p.protocol);
    }
    if (filled > 0) {
        AppLog::instance().info(
            QStringLiteral("载入时补齐了 %1 个缺失的身份字段（id / subscriptionId）").arg(filled));
    }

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
    return QStringLiteral("%1|%2|%3")
        .arg(p.server.trimmed().toLower())
        .arg(p.port)
        .arg(static_cast<int>(p.protocol));
}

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
        if (p.id.isEmpty())
            p.id = seed->id;
        p.createdAt = seed->createdAt.isValid() ? seed->createdAt : now;
        p.updatedAt = sameContent(input, *seed) ? (seed->updatedAt.isValid() ? seed->updatedAt : now)
                                                : now;
    } else {
        if (p.id.isEmpty())
            p.id = newUuid();
        if (!p.createdAt.isValid())
            p.createdAt = now;
        p.updatedAt = now;
    }

    p.supported = isKernelSupported(p.protocol);
    return p;
}

void ProfileStore::replaceSubscription(const QString &subscriptionId,
                                       const QVector<Profile> &profiles)
{
    if (subscriptionId.isEmpty())
        return;

    m_truncated = false;

    QHash<QString, const Profile *> seeds;
    for (const Profile &old : m_profiles) {
        if (old.subscriptionId == subscriptionId)
            seeds.insert(dedupKey(old), &old);
    }

    QVector<Profile> next;
    next.reserve(m_profiles.size());
    for (const Profile &old : m_profiles) {
        if (old.subscriptionId != subscriptionId)
            next.append(old);
    }

    QSet<QString> seen;
    for (const Profile &draft : profiles) {
        const QString key = dedupKey(draft);
        if (seen.contains(key))
            continue;
        seen.insert(key);

        if (next.size() >= static_cast<qsizetype>(kMaxProfiles)) {
            m_truncated = true;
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

QVector<Subscription> ProfileStore::subscriptions() const
{
    QVector<Subscription> out = m_subscriptions;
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
    for (int i = 0; i < m_subscriptions.size(); ++i) {
        if (!s.id.isEmpty() && m_subscriptions.at(i).id == s.id) {
            Subscription copy = s;
            if (copy.name.size() > kMaxSubscriptionNameLength)
                copy.name.truncate(kMaxSubscriptionNameLength);
            m_subscriptions[i] = copy;
            emit changed();
            return true;
        }
    }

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

bool ProfileStore::removeSubscriptionRecord(const QString &subscriptionId)
{
    if (subscriptionId.isEmpty())
        return false;
    const auto before = m_subscriptions.size();
    m_subscriptions.erase(std::remove_if(m_subscriptions.begin(), m_subscriptions.end(),
                                         [&subscriptionId](const Subscription &s) {
                                             return s.id == subscriptionId;
                                         }),
                          m_subscriptions.end());
    if (m_subscriptions.size() == before)
        return false;
    emit changed();
    return true;
}

int ProfileStore::purgeOrphansImpl()
{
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
                                            return false;
                                        const QString key = dedupKey(p);
                                        if (seen.contains(key))
                                            return true;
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

QString ProfileStore::normalizeUrl(const QString &url)
{
    const QString trimmed = url.trimmed();
    if (trimmed.isEmpty())
        return QString();

    QUrl parsed(trimmed, QUrl::StrictMode);
    if (!parsed.isValid() || parsed.scheme().isEmpty() || parsed.host().isEmpty()) {
        return trimmed;
    }

    parsed.setScheme(parsed.scheme().toLower());
    parsed.setHost(parsed.host().toLower());

    QString path = parsed.path();
    while (path.endsWith(QLatin1Char('/')))
        path.chop(1);
    parsed.setPath(path);

    return parsed.toString(QUrl::FullyEncoded);
}
