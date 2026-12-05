#pragma once
//
// Persistent store for node profiles and subscription metadata.

#include "Profile.h"
#include "Subscription.h"

#include <QJsonObject>
#include <QObject>
#include <QString>
#include <QStringList>
#include <QVector>

// In-memory owner of profiles and subscriptions. Persistence is explicit:
// callers mutate the store and then call save().
class ProfileStore : public QObject
{
    Q_OBJECT

public:
    static constexpr int kMaxProfiles = 2000;
    static constexpr int kMaxSubscriptions = 50;

    // Synthetic subscription id for nodes created by the user.
    static QString manualSubscriptionId();

    static QString legacySubscriptionId();

    explicit ProfileStore(QObject *parent = nullptr);
    ~ProfileStore() override;

    bool load();
    bool save();

    QVector<Profile> profiles() const;
    QVector<Profile> profilesOf(const QString &subscriptionId) const;
    // The returned pointer is invalidated by any mutating operation.
    const Profile *find(const QString &profileId) const;
    int count() const;

    // Replaces every profile belonging to a subscription in one operation.
    void replaceSubscription(const QString &subscriptionId, const QVector<Profile> &profiles);
    void replaceBySubscription(const QString &subscriptionId, const QVector<Profile> &profiles)
    {
        replaceSubscription(subscriptionId, profiles);
    }

    void addProfile(const Profile &p);
    bool removeProfile(const QString &profileId);
    bool removeProfiles(const QStringList &ids);

    // True when the loaded profile list exceeded kMaxProfiles.
    bool truncated() const { return m_truncated; }

    bool isLoaded() const { return m_loaded; }

    bool legacyMigrated() const { return m_legacyMigrated; }

    QVector<Subscription> subscriptions() const;
    const Subscription *findSubscription(const QString &subscriptionId) const;

    // Inserts or updates a subscription record by id.
    bool upsertSubscription(const Subscription &s);

    // Removes the subscription and its profiles.
    bool removeSubscription(const QString &subscriptionId);
    // Removes only the subscription record and keeps its profiles.
    bool removeSubscriptionRecord(const QString &subscriptionId);

    // Deletes profiles whose subscription no longer exists and returns the count.
    int purgeOrphans();

    // Removes duplicate nodes within a subscription and returns the count.
    int deduplicate(const QString &subscriptionId);

    void clear();

    static QString normalizeUrl(const QString &url);

    static QString dedupKey(const Profile &p);

signals:
    void changed();
    void loaded();
    void saveFailed(const QString &error);

private:
    int purgeOrphansImpl();
    int deduplicateImpl(const QString &subscriptionId);

    Profile materialize(const Profile &input, const QString &subscriptionId,
                        const Profile *seed) const;

    QJsonObject toJsonObject() const;

    QVector<Profile> m_profiles;
    QVector<Subscription> m_subscriptions;
    bool m_loaded = false;
    bool m_truncated = false;
    bool m_legacyMigrated = false;
};
