#pragma once
//
// Node management page: subscriptions, search, filtering and batch operations.

#include "ui/M3.h"
#include "ProbeFailure.h"

#include <QDateTime>
#include <QHash>
#include <QSet>
#include <QString>
#include <QStringList>
#include <QWidget>

#include <functional>

class QAction;
class QHBoxLayout;
class QLabel;
class QLineEdit;
class QScrollArea;
class QPoint;
class QStackedWidget;
class QTreeWidget;
class QTreeWidgetItem;

class ProfileStore;
struct Profile;
struct Subscription;

class ProfilesPage : public M3::Page
{
    Q_OBJECT

public:
    explicit ProfilesPage(QWidget *parent = nullptr);
    ~ProfilesPage() override;

    void setStore(ProfileStore *store);

    void setConnectedProfileIdProvider(std::function<QString()> provider);

    void rebuild();

    QString selectedProfileId() const { return m_selectedProfileId; }

    void selectProfile(const QString &profileId);

    void applyTheme();

    QStringList visibleProfileIds() const;
    void setSortMode(int mode);
    void setRealLatencyProgress(int done, int total);
    void setLatencyPending(const QString &profileId, bool pending);
    void setLatencyResult(const QString &profileId, int ms, ProbeFailure failure,
                          const QString &detail = QString());
    void refreshConnectionState();
    void setLatencyProgress(int done, int total);

private:
    void buildUi();
    void buildTree();
    QTreeWidgetItem *makeProfileItem(QTreeWidgetItem *group, const Profile &p);
    static QString groupMetaText(const Subscription &sub, int total, int matched, bool filtering);

    QString needle() const;
    bool profileMatches(const Profile &profile, const QString &needle) const;
    void updateCountLabel(int visible, int total);
    void updateSubscriptionInfoLabel();
    void updateQuotaCard();
    void updateEmptyState();
    void rebuildFilterChips();
    void updateSelectionActions();
    void copySelectedAddresses();
    void exportSelectedLinks();
    void clearAllProfiles();
    void selectAllVisible();

    void onSelectionChanged();
    void restoreSelection(const QString &previousId);
    QStringList selectedProfileIds() const;
    QString selectedSubscriptionId() const;
    static bool isProfileItem(const QTreeWidgetItem *item);
    static bool isGroupItem(const QTreeWidgetItem *item);

    void onAddClicked();
    void onRemoveClicked();
    void showItemContextMenu(const QPoint &pos);
    void refreshSubscription(const QString &subscriptionId);
    void removeSubscriptionWithConfirm(const QString &subscriptionId);
    void renameSubscription(const QString &subscriptionId);
    void copyShareUri(const QString &profileId);
    void renameProfile(const QString &profileId);
    void openNodeEditor(const QString &profileId);
    void showShareQr(const QString &profileId);
    void importShareText(const QString &text);
    void removeSingleProfile(const QString &profileId);

    bool persist();

    QString connectedNameAmong(const QStringList &profileIds) const;
    QString connectedNameInSubscription(const QString &subscriptionId) const;
    void requestDisconnectForDelete(const QString &reason);
    bool confirmDisconnectAndDelete(const QString &connectedName, int count);

    ProfileStore *m_store = nullptr;

    std::function<QString()> m_connectedProfileIdProvider;

    QTreeWidget *m_tree = nullptr;
    QStackedWidget *m_stage = nullptr;
    QLabel *m_emptyTitle = nullptr;
    QLabel *m_emptyHint = nullptr;
    QLabel *m_emptyIcon = nullptr;
    M3::PillButton *m_emptyAction = nullptr;
    QLineEdit *m_search = nullptr;
    M3::SearchField *m_searchField = nullptr;
    QLabel *m_countLabel = nullptr;
    int m_visibleCount = 0;
    int m_totalCount = 0;
    M3::Card *m_quotaCard = nullptr;
    QLabel *m_quotaText = nullptr;
    QLabel *m_quotaExpire = nullptr;
    M3::LinearProgress *m_quotaProgress = nullptr;
    M3::PillButton *m_importButton = nullptr;
    M3::PillButton *m_addButton = nullptr;
    M3::PillButton *m_removeButton = nullptr;
    M3::PillButton *m_latencyButton = nullptr;
    M3::PillButton *m_realLatencyButton = nullptr;
    M3::PillButton *m_manageSubscriptionsButton = nullptr;
    bool m_latencyRunning = false;
    int m_latencyDone = 0;
    int m_latencyTotal = 0;
    bool m_realLatencyRunning = false;
    M3::Dropdown *m_sortDropdown = nullptr;
    M3::PillButton *m_moreButton = nullptr;
    QWidget *m_morePopup = nullptr;
    int m_sortMode = 0;
    QWidget *m_realLatencyProgressRow = nullptr;
    M3::LinearProgress *m_realLatencyProgress = nullptr;
    QLabel *m_realLatencyProgressLabel = nullptr;
    QLabel *m_selectedCountLabel = nullptr;
    QWidget *m_batchBar = nullptr;

    QScrollArea *m_filterScroll = nullptr;
    QWidget *m_filterChips = nullptr;
    QHBoxLayout *m_filterLayout = nullptr;
    QString m_filterSubscriptionId;

    QHash<QString, QTreeWidgetItem *> m_itemById;
    struct LatencyView {
        int ms = -1;
        ProbeFailure failure = ProbeFailure::None;
        QString connectionKey;
        QString detail;
    };
    QSet<QString> m_pendingLatency;
    void updateLatencyBadge(const QString &id);
    void scheduleLatencySort();
    bool m_latencySortScheduled = false;
    QStringList timeoutCandidates() const;
    QHash<QString, LatencyView> m_latencyById;

    QString m_selectedProfileId;

    bool m_rebuilding = false;

signals:
    void profileSelectionChanged(const QString &profileId);
    void importRequested();
    void refreshSubscriptionRequested(const QString &subscriptionId);
    void updateAllSubscriptionsRequested();
    void disconnectRequested(const QString &reason);
    void logMessage(const QString &text);
    void statusMessage(const QString &text, int timeoutMs);
    void latencyTestRequested(const QStringList &profileIds);
    void realLatencyTestRequested(const QStringList &profileIds);
    void latencyCancelRequested();
    void realLatencyCancelRequested();
    void subscriptionManageRequested();
    void connectRequested(const QString &profileId);
};
