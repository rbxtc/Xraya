#include "SubscriptionDialog.h"

#include "ProfileStore.h"
#include "Subscription.h"
#include "Theme.h"

#include <QDateTime>
#include <QFrame>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QScrollArea>
#include <QSignalBlocker>
#include <QUrl>
#include <QVBoxLayout>

SubscriptionDialog::SubscriptionDialog(ProfileStore *store, QWidget *parent)
    : M3::Dialog(parent)
    , m_store(store)
{
    setTitle(QStringLiteral("订阅管理"));
    setMessage(QStringLiteral("维护订阅地址与自动更新策略。删除订阅可选择是否连带删除其节点。"));
    setKind(M3::Dialog::Kind::Info);

    buildUi();
    addAction(QStringLiteral("关闭"), true, false, [this] { accept(); });
    rebuildList();
}

void SubscriptionDialog::buildUi()
{
    auto *form = new QWidget(this);
    form->setObjectName(QStringLiteral("subscriptionForm"));
    auto *formLayout = new QVBoxLayout(form);
    formLayout->setContentsMargins(0, 0, 0, 0);
    formLayout->setSpacing(8);

    auto *firstRow = new QHBoxLayout;
    firstRow->setSpacing(8);
    m_name = new QLineEdit(form);
    m_name->setObjectName(QStringLiteral("subscriptionNameField"));
    m_name->setPlaceholderText(QStringLiteral("订阅名称（留空取域名）"));
    m_name->setMinimumWidth(180);
    m_url = new QLineEdit(form);
    m_url->setObjectName(QStringLiteral("subscriptionUrlField"));
    m_url->setPlaceholderText(QStringLiteral("https://example.com/sub?token=…"));
    m_url->setMinimumWidth(260);
    firstRow->addWidget(m_name);
    firstRow->addWidget(m_url, 1);

    auto *secondRow = new QHBoxLayout;
    secondRow->setSpacing(8);
    m_userAgent = new QLineEdit(form);
    m_userAgent->setObjectName(QStringLiteral("subscriptionUserAgentField"));
    m_userAgent->setPlaceholderText(QStringLiteral("自定义 User-Agent（可选）"));
    m_userAgent->setMinimumWidth(200);
    m_interval = new M3::Dropdown(form);
    m_interval->setObjectName(QStringLiteral("subscriptionIntervalDropdown"));
    m_interval->addItem(QStringLiteral("不自动更新"));
    m_interval->addItem(QStringLiteral("每 6 小时"));
    m_interval->addItem(QStringLiteral("每 24 小时"));
    m_interval->setMinimumWidth(130);
    m_submit = new M3::PillButton(QStringLiteral("添加订阅"), form);
    m_submit->setObjectName(QStringLiteral("subscriptionSubmit"));
    m_submit->setButtonSize(M3::ButtonSize::Medium);
    m_submit->setVariant(M3::ButtonVariant::Filled);
    m_submit->setLeadingIcon(QStringLiteral(":/icons/plus.svg"), 16);
    connect(m_submit, &QPushButton::clicked, this, &SubscriptionDialog::submitForm);
    m_cancelEdit = new M3::PillButton(QStringLiteral("取消编辑"), form);
    m_cancelEdit->setObjectName(QStringLiteral("subscriptionCancelEdit"));
    m_cancelEdit->setButtonSize(M3::ButtonSize::Medium);
    m_cancelEdit->setVariant(M3::ButtonVariant::Text);
    m_cancelEdit->setVisible(false);
    connect(m_cancelEdit, &QPushButton::clicked, this, &SubscriptionDialog::resetForm);

    secondRow->addWidget(m_userAgent, 1);
    secondRow->addWidget(m_interval);
    secondRow->addWidget(m_submit);
    secondRow->addWidget(m_cancelEdit);
    formLayout->addLayout(firstRow);
    formLayout->addLayout(secondRow);

    m_error = new QLabel(form);
    m_error->setObjectName(QStringLiteral("settingsHint"));
    m_error->setProperty("level", "danger");
    m_error->setWordWrap(true);
    m_error->setVisible(false);
    formLayout->addWidget(m_error);
    addContent(form);

    m_scroll = new QScrollArea(this);
    m_scroll->setObjectName(QStringLiteral("subscriptionScroll"));
    m_scroll->setWidgetResizable(true);
    m_scroll->setFrameShape(QFrame::NoFrame);
    m_scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_scroll->setMinimumHeight(260);
    m_scroll->setMaximumHeight(360);

    m_listHost = new QWidget(m_scroll);
    m_listHost->setObjectName(QStringLiteral("subscriptionList"));
    m_listLayout = new QVBoxLayout(m_listHost);
    m_listLayout->setContentsMargins(0, 0, 0, 0);
    m_listLayout->setSpacing(6);
    m_scroll->setWidget(m_listHost);
    addContent(m_scroll);

    m_empty = new QLabel(QStringLiteral("还没有订阅。上面粘贴一条订阅地址即可添加。"), this);
    m_empty->setObjectName(QStringLiteral("settingsHint"));
    m_empty->setWordWrap(true);
    m_empty->setVisible(false);
    addContent(m_empty);
}

void SubscriptionDialog::resetForm()
{
    m_editingId.clear();
    m_name->clear();
    m_url->clear();
    m_userAgent->clear();
    m_interval->setCurrentIndex(0);
    m_submit->setText(QStringLiteral("添加订阅"));
    m_cancelEdit->setVisible(false);
    m_error->setVisible(false);
}

void SubscriptionDialog::submitForm()
{
    const QString url = m_url->text().trimmed();
    const QUrl parsed(url);
    if (url.isEmpty()
        || (!parsed.isValid()
            || (parsed.scheme() != QLatin1String("http")
                && parsed.scheme() != QLatin1String("https")))) {
        m_error->setText(QStringLiteral("订阅地址必须以 http:// 或 https:// 开头。"));
        m_error->setVisible(true);
        return;
    }
    if (!m_store)
        return;

    Subscription sub;
    if (!m_editingId.isEmpty()) {
        if (const Subscription *existing = m_store->findSubscription(m_editingId))
            sub = *existing;
    }
    sub.url = url;
    sub.name = m_name->text().trimmed().isEmpty() ? parsed.host() : m_name->text().trimmed();
    sub.userAgent = m_userAgent->text().trimmed();
    const int intervalIndex = m_interval->currentIndex();
    sub.userInfo.updateIntervalHours = intervalIndex == 1 ? 6 : (intervalIndex == 2 ? 24 : 0);
    if (sub.lastRefreshAt.isNull())
        sub.lastRefreshAt = QDateTime::currentDateTimeUtc();

    QString validationError;
    if (!m_store->upsertSubscription(sub)) {
        validationError = QStringLiteral("订阅数量已达上限 %1。")
                              .arg(ProfileStore::kMaxSubscriptions);
    } else if (!m_store->save()) {
        validationError = QStringLiteral("订阅保存失败。");
    }
    if (!validationError.isEmpty()) {
        m_error->setText(validationError);
        m_error->setVisible(true);
        return;
    }

    const bool editing = !m_editingId.isEmpty();
    resetForm();
    rebuildList();
    emit changed();
    emit fetchRequested(url);
    m_error->setText(editing ? QStringLiteral("已保存，正在刷新节点…")
                             : QStringLiteral("已添加，正在拉取节点…"));
    m_error->setProperty("level", QVariant());
    m_error->setVisible(true);
}

void SubscriptionDialog::rebuildList()
{
    if (!m_listLayout || !m_store)
        return;
    while (QLayoutItem *item = m_listLayout->takeAt(0)) {
        if (QWidget *widget = item->widget())
            widget->deleteLater();
        delete item;
    }

    const QVector<Subscription> subscriptions = m_store->subscriptions();
    if (m_empty)
        m_empty->setVisible(subscriptions.isEmpty());

    for (const Subscription &sub : subscriptions) {
        auto *row = new QWidget(m_listHost);
        row->setObjectName(QStringLiteral("subscriptionRow"));
        auto *rowLayout = new QHBoxLayout(row);
        rowLayout->setContentsMargins(8, 6, 8, 6);
        rowLayout->setSpacing(10);

        auto *texts = new QWidget(row);
        auto *textsLayout = new QVBoxLayout(texts);
        textsLayout->setContentsMargins(0, 0, 0, 0);
        textsLayout->setSpacing(1);
        auto *name = new QLabel(sub.name, texts);
        name->setObjectName(QStringLiteral("settingsLabel"));
        auto *meta = new QLabel(
            QStringLiteral("%1 · %2 个节点 · %3")
                .arg(sub.displayUrl())
                .arg(sub.nodeCount)
                .arg(sub.lastRefreshAt.isValid()
                         ? QStringLiteral("更新于 %1")
                               .arg(sub.lastRefreshAt.toLocalTime().toString(
                                   QStringLiteral("MM-dd HH:mm")))
                         : QStringLiteral("尚未更新")),
            texts);
        meta->setObjectName(QStringLiteral("settingsHint"));
        meta->setWordWrap(true);
        textsLayout->addWidget(name);
        textsLayout->addWidget(meta);
        rowLayout->addWidget(texts, 1);

        auto *interval = new M3::Dropdown(row);
        interval->setObjectName(QStringLiteral("subscriptionRowInterval"));
        interval->addItem(QStringLiteral("不自动"));
        interval->addItem(QStringLiteral("6 小时"));
        interval->addItem(QStringLiteral("24 小时"));
        const int hours = sub.userInfo.updateIntervalHours;
        interval->setCurrentIndex(hours == 6 ? 1 : (hours == 24 ? 2 : 0));
        interval->setMinimumWidth(104);
        connect(interval, &M3::Dropdown::currentIndexChanged, row,
                [this, id = sub.id](int index) {
                    if (!m_store)
                        return;
                    if (const Subscription *existing = m_store->findSubscription(id)) {
                        Subscription updated = *existing;
                        updated.userInfo.updateIntervalHours =
                            index == 1 ? 6 : (index == 2 ? 24 : 0);
                        m_store->upsertSubscription(updated);
                        m_store->save();
                        emit changed();
                    }
                });
        rowLayout->addWidget(interval);

        auto *enabled = new M3::Switch(row);
        enabled->setObjectName(QStringLiteral("subscriptionRowEnabled"));
        enabled->setChecked(sub.enabled);
        enabled->setToolTip(QStringLiteral("关闭后不参与「更新全部」与自动更新"));
        connect(enabled, &QAbstractButton::toggled, row, [this, id = sub.id](bool checked) {
            if (!m_store)
                return;
            if (const Subscription *existing = m_store->findSubscription(id)) {
                Subscription updated = *existing;
                updated.enabled = checked;
                m_store->upsertSubscription(updated);
                m_store->save();
                emit changed();
            }
        });
        rowLayout->addWidget(enabled);

        auto *update = new M3::PillButton(QStringLiteral("立即更新"), row);
        update->setObjectName(QStringLiteral("subscriptionRowUpdate"));
        update->setButtonSize(M3::ButtonSize::Small);
        update->setVariant(M3::ButtonVariant::Tonal);
        update->setLeadingIcon(QStringLiteral(":/icons/refresh.svg"), 14);
        connect(update, &QPushButton::clicked, this, [this, id = sub.id] {
            emit updateRequested(id);
        });
        rowLayout->addWidget(update);

        auto *edit = new M3::PillButton(QString(), row);
        edit->setObjectName(QStringLiteral("subscriptionRowEdit"));
        edit->setButtonSize(M3::ButtonSize::Small);
        edit->setVariant(M3::ButtonVariant::Text);
        edit->setIconOnly(true);
        edit->setLeadingIcon(QStringLiteral(":/icons/edit.svg"), 16);
        edit->setToolTip(QStringLiteral("编辑名称 / 地址 / User-Agent"));
        connect(edit, &QPushButton::clicked, this, [this, sub] {
            m_editingId = sub.id;
            m_name->setText(sub.name);
            m_url->setText(sub.url);
            m_userAgent->setText(sub.userAgent);
            const int h = sub.userInfo.updateIntervalHours;
            m_interval->setCurrentIndex(h == 6 ? 1 : (h == 24 ? 2 : 0));
            m_submit->setText(QStringLiteral("保存修改"));
            m_cancelEdit->setVisible(true);
            m_error->setVisible(false);
            m_name->setFocus();
        });
        rowLayout->addWidget(edit);

        auto *remove = new M3::PillButton(QString(), row);
        remove->setObjectName(QStringLiteral("subscriptionRowDelete"));
        remove->setButtonSize(M3::ButtonSize::Small);
        remove->setVariant(M3::ButtonVariant::Error);
        remove->setIconOnly(true);
        remove->setLeadingIcon(QStringLiteral(":/icons/trash.svg"), 16);
        remove->setToolTip(QStringLiteral("删除订阅"));
        connect(remove, &QPushButton::clicked, this, [this, sub] {
            deleteSubscription(sub.id, sub.name);
        });
        rowLayout->addWidget(remove);

        m_listLayout->addWidget(row);
    }
    m_listLayout->addStretch(1);
}

void SubscriptionDialog::deleteSubscription(const QString &subscriptionId,
                                             const QString &name)
{
    if (!m_store)
        return;
    auto *dialog = new M3::Dialog(this);
    dialog->setTitle(QStringLiteral("删除订阅"));
    dialog->setMessage(QStringLiteral("要删除「%1」吗？\n\n"
                                      "「删除订阅和节点」会把它名下的节点一起移除；\n"
                                      "「仅删除订阅」会保留节点并归入「本地手动」。")
                           .arg(name));
    dialog->setKind(M3::Dialog::Kind::Warning);
    dialog->addAction(QStringLiteral("删除订阅和节点"), false, true, [this, dialog, subscriptionId] {
        m_store->removeSubscription(subscriptionId);
        m_store->save();
        dialog->accept();
        rebuildList();
        emit changed();
    });
    dialog->addAction(QStringLiteral("仅删除订阅"), false, false, [this, dialog, subscriptionId] {
        const QVector<Profile> profiles = m_store->profilesOf(subscriptionId);
        for (const Profile &profile : profiles) {
            Profile moved = profile;
            moved.subscriptionId = ProfileStore::manualSubscriptionId();
            m_store->addProfile(moved);
        }
        m_store->removeSubscriptionRecord(subscriptionId);
        m_store->save();
        dialog->accept();
        rebuildList();
        emit changed();
    });
    dialog->addCancelAction();
    dialog->open();
    connect(dialog, &QDialog::finished, dialog, &QObject::deleteLater);
}
