
#include "store/ProfileStore.h"

#include "AppLog.h"
#include "JsonStore.h"
#include "Paths.h"

#include <QDateTime>
#include <QFile>
#include <QFileInfo>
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
    m_lastSaveError.clear();

    const QString path = Paths::profilesFile();
    auto doc = JsonStore::load(path);

    QString primaryError;
    if (!doc) {
        primaryError = doc.error();
    } else if (!doc->isNull() && !doc->isObject()) {
        primaryError = QStringLiteral("%1 root is not a JSON object").arg(path);
    }

    if (!primaryError.isEmpty()) {
        const QString backupPath = path + QStringLiteral(".bak");
        auto backup = JsonStore::load(backupPath);
        QString backupError;
        if (!backup) {
            backupError = backup.error();
        } else if (backup->isNull()) {
            backupError = QStringLiteral("backup file does not exist");
        } else if (!backup->isObject()) {
            backupError = QStringLiteral("backup root is not a JSON object");
        }

        if (backup && backup->isObject()) {
            doc = backup;
            AppLog::instance().warn(
                QStringLiteral("Failed to load profiles.json (%1); recovered from profiles.json.bak")
                    .arg(primaryError));

            if (QFileInfo::exists(path)) {
                const QString quarantine = path + QStringLiteral(".corrupt-")
                    + QString::number(QDateTime::currentMSecsSinceEpoch());
                if (!QFile::rename(path, quarantine)) {
                    AppLog::instance().warn(
                        QStringLiteral("Failed to quarantine invalid profiles.json before restore"));
                }
            }
            if (!QFileInfo::exists(path)) {
                if (auto restored = JsonStore::save(path, *doc); !restored) {
                    AppLog::instance().warn(
                        QStringLiteral("Failed to write recovered profiles.json: %1")
                            .arg(restored.error()));
                }
            }
        } else {
            AppLog::instance().warn(
                QStringLiteral("Failed to load profiles.json (%1); backup unavailable (%2); "
                               "continuing with empty data")
                    .arg(primaryError, backupError));
            m_loaded = true;
            rememberSavedState();
            emit loaded();
            return false;
        }
    }

    if (doc->isNull()) {
        m_loaded = true;
        rememberSavedState();
        emit loaded();
        return true;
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
        const QJsonObject node = v.toObject();
        Profile p = Profile::fromJson(node);
        if (node.contains(QLatin1String("supported"))
            && !node.value(QLatin1String("supported")).toBool(true)) {
            p.supported = false;
        }
        m_profiles.append(p);
    }

    const QJsonArray subs = root.value(QLatin1String(kKeySubscriptions)).toArray();
    m_subscriptions.reserve(subs.size());
    for (const QJsonValue &v : subs) {
        if (!v.isObject())
            continue;
        m_subscriptions.append(Subscription::fromJson(v.toObject()));
    }

    if (!root.contains(QLatin1String(kKeySubscriptions)) && !isLegacyV1) {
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
            QStringLiteral("Migrated version 1 data to subscription \"%1\" (%2 profiles)")
                .arg(legacy.name)
                .arg(m_profiles.size()));
    }

    QSet<QString> profileIds;
    int filled = 0;
    for (Profile &p : m_profiles) {
        if (p.subscriptionId.isEmpty()) {
            p.subscriptionId = manualSubscriptionId();
            ++filled;
        }
        if (p.id.isEmpty() || profileIds.contains(p.id)) {
            p.id = newUuid();
            ++filled;
        }
        profileIds.insert(p.id);
        if (!p.createdAt.isValid())
            p.createdAt = QDateTime::currentDateTimeUtc();
        if (!p.updatedAt.isValid())
            p.updatedAt = p.createdAt;
        p.supported = p.supported && isKernelSupported(p.protocol);
    }
    if (filled > 0) {
        AppLog::instance().info(
            QStringLiteral("Repaired %1 missing or duplicate identity fields during load (id / subscriptionId)")
                .arg(filled));
    }

    if (m_profiles.size() > kMaxProfiles) {
        AppLog::instance().warn(
            QStringLiteral("profiles.json exceeded %1 profiles; truncated from %2")
                .arg(kMaxProfiles)
                .arg(m_profiles.size()));
        m_profiles.resize(kMaxProfiles);
        m_truncated = true;
    }
    if (m_subscriptions.size() > kMaxSubscriptions) {
        AppLog::instance().warn(
            QStringLiteral("subscriptions exceeded %1 records; truncated from %2")
                .arg(kMaxSubscriptions)
                .arg(m_subscriptions.size()));
        m_subscriptions.resize(kMaxSubscriptions);
    }

    const int orphans = purgeOrphansImpl();
    if (orphans > 0) {
        AppLog::instance().warn(
            QStringLiteral("Removed %1 orphan profiles whose subscription no longer exists")
                .arg(orphans));
    }

    m_loaded = true;
    rememberSavedState();
    emit loaded();
    return true;
}

QJsonObject ProfileStore::toJsonObject() const
{
    QJsonArray profileArray;
    for (const Profile &p : m_profiles) {
        QJsonObject object = p.toJson();
        object.insert(QStringLiteral("supported"),
                      p.supported && isKernelSupported(p.protocol));
        profileArray.append(object);
    }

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

    auto saved = JsonStore::saveWithBackup(path, QJsonDocument(toJsonObject()));
    if (!saved) {
        m_lastSaveError = saved.error();
        const QString msg =
            QStringLiteral("Failed to save profiles (%1): %2").arg(path, saved.error());
        AppLog::instance().error(msg);
        restoreSavedState();
        emit saveFailed(saved.error());
        emit changed();
        return false;
    }
    m_lastSaveError.clear();
    rememberSavedState();
    return true;
}

void ProfileStore::rememberSavedState()
{
    m_savedProfiles = m_profiles;
    m_savedSubscriptions = m_subscriptions;
    m_savedTruncated = m_truncated;
}

void ProfileStore::restoreSavedState()
{
    m_profiles = m_savedProfiles;
    m_subscriptions = m_savedSubscriptions;
    m_truncated = m_savedTruncated;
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

bool ProfileStore::updateLatency(const Profile &target, int rttMs)
{
    const Profile *current = find(target.id);
    if (!current || dedupKey(*current) != dedupKey(target))
        return false;
    const auto index = current - m_profiles.constData();
    m_profiles[index].latencyMs = rttMs >= 0 ? QVariant(rttMs) : QVariant();
    return true;
}

int ProfileStore::count() const
{
    return static_cast<int>(m_profiles.size());
}

QString ProfileStore::dedupKey(const Profile &p)
{
    QJsonObject identity;
    identity.insert(QStringLiteral("protocol"), static_cast<int>(p.protocol));
    identity.insert(QStringLiteral("server"), p.server.trimmed().toLower());
    identity.insert(QStringLiteral("port"), p.port);
    identity.insert(QStringLiteral("credentialId"), p.credentialId);
    identity.insert(QStringLiteral("credentialPw"), p.credentialPw);
    identity.insert(QStringLiteral("ssMethod"), p.ssMethod);
    identity.insert(QStringLiteral("alterId"), p.alterId);
    identity.insert(QStringLiteral("encryption"), p.encryption);
    identity.insert(QStringLiteral("flow"), p.flow);
    identity.insert(QStringLiteral("transport"), static_cast<int>(p.transport));
    identity.insert(QStringLiteral("security"), static_cast<int>(p.security));
    identity.insert(QStringLiteral("sni"), p.sni);
    identity.insert(QStringLiteral("alpn"), QJsonArray::fromStringList(p.alpn));
    identity.insert(QStringLiteral("fingerprint"), p.fingerprint);
    identity.insert(QStringLiteral("publicKey"), p.publicKey);
    identity.insert(QStringLiteral("shortId"), p.shortId);
    identity.insert(QStringLiteral("spiderX"), p.spiderX);
    identity.insert(QStringLiteral("wsPath"), p.wsPath);
    identity.insert(QStringLiteral("wsHost"), p.wsHost);
    identity.insert(QStringLiteral("grpcServiceName"), p.grpcServiceName);
    identity.insert(QStringLiteral("grpcMultiMode"), p.grpcMultiMode);
    identity.insert(QStringLiteral("xhttpMode"), p.xhttpMode);
    identity.insert(QStringLiteral("xhttpPath"), p.xhttpPath);
    identity.insert(QStringLiteral("xhttpHost"), p.xhttpHost);
    identity.insert(QStringLiteral("xhttpExtra"), p.xhttpExtra);
    identity.insert(QStringLiteral("httpupgradePath"), p.httpupgradePath);
    identity.insert(QStringLiteral("httpupgradeHost"), p.httpupgradeHost);
    identity.insert(QStringLiteral("echConfigList"), p.echConfigList);
    identity.insert(QStringLiteral("supported"), p.supported);
    identity.insert(QStringLiteral("unsupportedScheme"), p.unsupportedScheme);
    identity.insert(QStringLiteral("unsupportedReason"), p.unsupportedReason);
    return QString::fromUtf8(QJsonDocument(identity).toJson(QJsonDocument::Compact));
}

Profile ProfileStore::materialize(const Profile &input, const QString &subscriptionId,
                                  const Profile *seed) const
{
    Profile p = input;
    const QDateTime now = QDateTime::currentDateTimeUtc();

    p.subscriptionId = subscriptionId.isEmpty() ? manualSubscriptionId() : subscriptionId;

    if (seed != nullptr) {
        p.id = seed->id;
        p.createdAt = seed->createdAt.isValid() ? seed->createdAt : now;
        if (dedupKey(p) != dedupKey(*seed))
            p.latencyMs.clear();
        else if (!p.latencyMs.isValid())
            p.latencyMs = seed->latencyMs;
        p.updatedAt = sameContent(p, *seed) ? (seed->updatedAt.isValid() ? seed->updatedAt : now)
                                                : now;
    } else {
        if (p.id.isEmpty())
            p.id = newUuid();
        if (!p.createdAt.isValid())
            p.createdAt = now;
        p.updatedAt = now;
    }

    p.supported = p.supported && isKernelSupported(p.protocol);
    return p;
}

bool ProfileStore::replaceSubscription(const QString &subscriptionId,
                                       const QVector<Profile> &profiles,
                                       QString *error)
{
    if (subscriptionId.isEmpty()) {
        if (error)
            *error = QStringLiteral("Subscription id is empty");
        return false;
    }

    m_truncated = false;

    QHash<QString, const Profile *> seeds;
    for (const Profile &old : m_profiles) {
        if (old.subscriptionId == subscriptionId)
            seeds.insert(dedupKey(old), &old);
    }

    QVector<Profile> next;
    QSet<QString> reservedIds;
    next.reserve(m_profiles.size());
    for (const Profile &old : std::as_const(m_profiles)) {
        reservedIds.insert(old.id);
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
        Profile stored = materialize(draft, subscriptionId, seed);
        if (!seed && reservedIds.contains(stored.id))
            stored.id = newUuid();
        reservedIds.insert(stored.id);
        next.append(std::move(stored));
    }
    m_profiles = std::move(next);
    emit changed();
    if (error)
        error->clear();
    return true;
}

bool ProfileStore::addProfile(const Profile &p, QString *error)
{
    const QString targetSubscription =
        p.subscriptionId.isEmpty() ? manualSubscriptionId() : p.subscriptionId;
    const Profile *seed = find(p.id);
    const QString identity = dedupKey(p);
    for (const Profile &old : std::as_const(m_profiles)) {
        if (&old == seed || old.subscriptionId != targetSubscription
            || old.port != p.port || old.protocol != p.protocol || dedupKey(old) != identity)
            continue;
        if (seed) {
            if (error)
                *error = QStringLiteral("A profile with these connection settings already exists in this group");
            return false;
        }
        seed = &old;
        break;
    }

    if (seed != nullptr) {
        const auto index = static_cast<qsizetype>(seed - m_profiles.constData());
        m_profiles[index] = materialize(p, targetSubscription, seed);
        emit changed();
        if (error)
            error->clear();
        return true;
    }

    if (m_profiles.size() >= static_cast<qsizetype>(kMaxProfiles)) {
        m_truncated = true;
        const QString message =
            QStringLiteral("Profile limit reached (%1); new profile was not added")
                .arg(kMaxProfiles);
        AppLog::instance().warn(message);
        if (error)
            *error = message;
        return false;
    }

    m_profiles.append(materialize(p, targetSubscription, nullptr));
    emit changed();
    if (error)
        error->clear();
    return true;
}

bool ProfileStore::addProfileAndSave(const Profile &p, QString *error)
{
    if (!addProfile(p, error))
        return false;
    if (!save()) {
        if (error) {
            *error = m_lastSaveError.isEmpty()
                         ? QStringLiteral("Failed to save profile store")
                         : m_lastSaveError;
        }
        return false;
    }
    if (error)
        error->clear();
    return true;
}

bool ProfileStore::replaceSubscriptionAndSave(const QString &subscriptionId,
                                              const QVector<Profile> &profiles,
                                              QString *error)
{
    if (!replaceSubscription(subscriptionId, profiles, error))
        return false;
    if (!save()) {
        if (error) {
            *error = m_lastSaveError.isEmpty()
                         ? QStringLiteral("Failed to save profile store")
                         : m_lastSaveError;
        }
        return false;
    }
    if (error)
        error->clear();
    return true;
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

bool ProfileStore::subscriptionUrlInUse(const QString &url, const QString &exceptId) const
{
    const QString normalized = normalizeUrl(url);
    if (normalized.isEmpty())
        return false;
    for (const Subscription &existing : m_subscriptions) {
        if (!exceptId.isEmpty() && existing.id == exceptId)
            continue;
        if (normalizeUrl(existing.url) == normalized)
            return true;
    }
    return false;
}

bool ProfileStore::upsertSubscription(const Subscription &s, QString *error)
{
    if (error)
        error->clear();
    const QString normalized = normalizeUrl(s.url);

    for (int i = 0; i < m_subscriptions.size(); ++i) {
        if (!s.id.isEmpty() && m_subscriptions.at(i).id == s.id) {
            if (!normalized.isEmpty()
                && normalizeUrl(m_subscriptions.at(i).url) != normalized
                && subscriptionUrlInUse(s.url, s.id)) {
                if (error)
                    *error = QStringLiteral("Subscription URL already exists");
                return false;
            }
            Subscription copy = s;
            if (copy.name.size() > kMaxSubscriptionNameLength)
                copy.name.truncate(kMaxSubscriptionNameLength);
            m_subscriptions[i] = copy;
            emit changed();
            return true;
        }
    }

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
        const QString message =
            QStringLiteral("Subscription limit reached (%1); new subscription was not added")
                .arg(kMaxSubscriptions);
        AppLog::instance().warn(message);
        if (error)
            *error = message;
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
    for (Profile &profile : m_profiles) {
        if (profile.subscriptionId == subscriptionId)
            profile.subscriptionId = manualSubscriptionId();
    }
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
            QStringLiteral("Removed %1 orphan profiles whose subscription no longer exists")
                .arg(removed));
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
        AppLog::instance().info(
            QStringLiteral("Deduplicated subscription %1; removed %2 duplicate profiles")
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

    QString path = parsed.path(QUrl::FullyEncoded);
    while (path.endsWith(QLatin1Char('/')))
        path.chop(1);
    parsed.setPath(path, QUrl::StrictMode);

    return parsed.toString(QUrl::FullyEncoded);
}
