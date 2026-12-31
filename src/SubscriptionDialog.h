#pragma once
//
// Dialog for adding, refreshing and removing subscriptions.

#include "ui/M3.h"

class QLabel;
class QLineEdit;
class QScrollArea;
class QVBoxLayout;

class ProfileStore;

class SubscriptionDialog : public M3::Dialog
{
    Q_OBJECT

public:
    explicit SubscriptionDialog(ProfileStore *store, QWidget *parent = nullptr);

    QSize sizeHint() const override;

    static void populateIntervals(M3::Dropdown *dropdown, int hours, const QString &offLabel);

signals:
    void fetchRequested(const QString &url, const QString &subscriptionId);
    void updateRequested(const QString &subscriptionId);
    void changed();

private:
    void buildUi();
    void rebuildList();
    void setFeedbackLevel(bool error);
    void resetForm();
    void submitForm();
    void deleteSubscription(const QString &subscriptionId, const QString &name);

    ProfileStore *m_store = nullptr;
    QWidget *m_listHost = nullptr;
    QVBoxLayout *m_listLayout = nullptr;
    QScrollArea *m_scroll = nullptr;
    QLabel *m_empty = nullptr;

    QLineEdit *m_name = nullptr;
    QLineEdit *m_url = nullptr;
    QLineEdit *m_userAgent = nullptr;
    M3::Dropdown *m_interval = nullptr;
    M3::PillButton *m_submit = nullptr;
    M3::PillButton *m_cancelEdit = nullptr;
    QLabel *m_error = nullptr;
    QString m_editingId;
};
