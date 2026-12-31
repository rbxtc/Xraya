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
// callers mutate the store and then call save(). A failed save() restores the
// last successfully persisted state so memory and disk stay consistent.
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
    // Call save() once at batch completion. No structural change notification.
    bool updateLatency(const Profile &target, int rttMs);

    // Replaces every profile belonging to a subscription in one operation.
    // Returns false only when subscriptionId is empty.
    bool replaceSubscription(const QString &subscriptionId, const QVector<Profile> &profiles,
                             QString *error = nullptr);
    bool replaceBySubscription(const QString &subscriptionId, const QVector<Profile> &profiles,
                               QString *error = nullptr)
    {
        return replaceSubscription(subscriptionId, profiles, error);
    }

    // An edit targets its exact id. Reject edits colliding with another identity
    // in the group. Imports with an existing identity retain the local id.
    bool addProfile(const Profile &p, QString *error = nullptr);
    // Transactional convenience wrappers around add/replace plus save().
    bool addProfileAndSave(const Profile &p, QString *error = nullptr);
    bool replaceSubscriptionAndSave(const QString &subscriptionId,
                                    const QVector<Profile> &profiles,
                                    QString *error = nullptr);
    bool removeProfile(const QString &profileId);
    bool removeProfiles(const QStringList &ids);

    // True when a load or import dropped profiles beyond kMaxProfiles.
    bool truncated() const { return m_truncated; }

    bool isLoaded() const { return m_loaded; }

    bool legacyMigrated() const { return m_legacyMigrated; }
    QString lastSaveError() const { return m_lastSaveError; }

    QVector<Subscription> subscriptions() const;
    const Subscription *findSubscription(const QString &subscriptionId) const;

    // Inserts or updates a subscription record by id.
    // Returns false when the subscription limit is reached or an edit would duplicate
    // another subscription's normalized URL.
    bool upsertSubscription(const Subscription &s, QString *error = nullptr);
    bool subscriptionUrlInUse(const QString &url, const QString &exceptId = QString()) const;

    // Removes the subscription and its profiles.
    bool removeSubscription(const QString &subscriptionId);
    // Moves the profiles into the manual group and removes the record atomically.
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
    void rememberSavedState();
    void restoreSavedState();

    Profile materialize(const Profile &input, const QString &subscriptionId,
                        const Profile *seed) const;

    QJsonObject toJsonObject() const;

    QVector<Profile> m_profiles;
    QVector<Subscription> m_subscriptions;
    QVector<Profile> m_savedProfiles;
    QVector<Subscription> m_savedSubscriptions;
    bool m_loaded = false;
    bool m_truncated = false;
    bool m_savedTruncated = false;
    bool m_legacyMigrated = false;
    QString m_lastSaveError;
};
