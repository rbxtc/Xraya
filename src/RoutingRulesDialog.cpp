#include "RoutingRulesDialog.h"

#include "RoutingRule.h"
#include "Theme.h"

#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QScrollArea>
#include <QVBoxLayout>

RoutingRulesDialog::RoutingRulesDialog(RoutingRuleStore *store, QWidget *parent)
    : M3::Dialog(parent)
    , m_store(store)
{
    setTitle(QStringLiteral("路由规则"));
    setMessage(QStringLiteral(
        "自定义域名 / IP / 端口的分流目标。列表顺序即优先级；仅在「规则分流」模式下生效。"));
    setMaximumWidth(760);
    setMinimumWidth(700);
    buildUi();

    addCancelAction(QStringLiteral("关闭"));
}

void RoutingRulesDialog::buildUi()
{
    auto *addRow = new QWidget(this);
    auto *addLayout = new QHBoxLayout(addRow);
    addLayout->setContentsMargins(0, 0, 0, 0);
    addLayout->setSpacing(8);

    m_kind = new M3::Dropdown(addRow);
    m_kind->setObjectName(QStringLiteral("routingRuleKind"));
    m_kind->addItem(RoutingRule::kindLabel(RoutingRuleKind::DomainSuffix));
    m_kind->addItem(RoutingRule::kindLabel(RoutingRuleKind::DomainKeyword));
    m_kind->addItem(RoutingRule::kindLabel(RoutingRuleKind::IpCidr));
    m_kind->addItem(RoutingRule::kindLabel(RoutingRuleKind::Port));
    m_kind->setFixedWidth(150);
    addLayout->addWidget(m_kind);

    m_value = new QLineEdit(addRow);
    m_value->setObjectName(QStringLiteral("routingRuleValue"));
    m_value->setPlaceholderText(QStringLiteral("example.com / 10.0.0.0/8 / 443"));
    m_value->setMinimumHeight(40);
    addLayout->addWidget(m_value, 1);

    m_target = new M3::Dropdown(addRow);
    m_target->setObjectName(QStringLiteral("routingRuleTarget"));
    m_target->addItem(RoutingRule::targetLabel(RoutingRuleTarget::Proxy));
    m_target->addItem(RoutingRule::targetLabel(RoutingRuleTarget::Direct));
    m_target->addItem(RoutingRule::targetLabel(RoutingRuleTarget::Block));
    m_target->setFixedWidth(112);
    addLayout->addWidget(m_target);

    auto *addButton = new M3::PillButton(QStringLiteral("添加"), addRow);
    addButton->setObjectName(QStringLiteral("routingRuleAdd"));
    addButton->setButtonSize(M3::ButtonSize::Medium);
    addButton->setVariant(M3::ButtonVariant::Filled);
    connect(addButton, &QPushButton::clicked, this, &RoutingRulesDialog::addRule);
    addLayout->addWidget(addButton);

    addContent(addRow);

    m_hint = new QLabel(this);
    m_hint->setObjectName(QStringLiteral("routingRuleHint"));
    m_hint->setWordWrap(true);
    m_hint->setStyleSheet(QStringLiteral("color:%1;background:transparent;")
                              .arg(Theme::palette().danger.name()));
    m_hint->setVisible(false);
    addContent(m_hint);

    auto *scroll = new QScrollArea(this);
    scroll->setObjectName(QStringLiteral("routingRulesScroll"));
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setMinimumHeight(120);
    scroll->setMaximumHeight(340);
    scroll->setStyleSheet(
        QStringLiteral("QScrollArea, QScrollArea > QWidget > QWidget { background: transparent; }"));
    m_scroll = scroll;

    auto *host = new QWidget(scroll);
    host->setObjectName(QStringLiteral("routingRulesList"));
    m_listLayout = new QVBoxLayout(host);
    m_listLayout->setContentsMargins(0, 0, 6, 0);
    m_listLayout->setSpacing(6);
    scroll->setWidget(host);
    addContent(scroll);

    rebuildList();
}

void RoutingRulesDialog::addRule()
{
    if (!m_store) {
        m_hint->setText(QStringLiteral("规则存储不可用。"));
        m_hint->setVisible(true);
        return;
    }
    RoutingRule rule;
    static const RoutingRuleKind kKinds[] = {
        RoutingRuleKind::DomainSuffix, RoutingRuleKind::DomainKeyword,
        RoutingRuleKind::IpCidr, RoutingRuleKind::Port,
    };
    static const RoutingRuleTarget kTargets[] = {
        RoutingRuleTarget::Proxy, RoutingRuleTarget::Direct, RoutingRuleTarget::Block,
    };
    rule.kind = kKinds[qBound(0, m_kind->currentIndex(), 3)];
    rule.target = kTargets[qBound(0, m_target->currentIndex(), 2)];
    rule.value = m_value->text().trimmed();
    rule.enabled = true;

    QString error;
    if (!m_store->add(rule, &error)) {
        m_hint->setText(error);
        m_hint->setVisible(true);
        return;
    }
    m_hint->setVisible(false);
    m_value->clear();
    rebuildList();
}

void RoutingRulesDialog::rebuildList()
{
    while (QLayoutItem *item = m_listLayout->takeAt(0)) {
        if (QWidget *widget = item->widget())
            widget->deleteLater();
        delete item;
    }

    if (!m_store || m_store->rules().isEmpty()) {
        auto *empty = new QLabel(QStringLiteral("还没有自定义规则。"), m_listLayout->parentWidget());
        empty->setObjectName(QStringLiteral("routingRulesEmpty"));
        empty->setStyleSheet(QStringLiteral("color:%1;background:transparent;")
                                 .arg(Theme::palette().onSurfaceVariant.name()));
        m_listLayout->addWidget(empty);
        m_listLayout->addStretch(1);
        if (m_scroll)
            m_scroll->setFixedHeight(120);
        adjustSize();
        return;
    }

    const QVector<RoutingRule> rules = m_store->rules();
    for (int i = 0; i < rules.size(); ++i) {
        const RoutingRule rule = rules.at(i);
        auto *row = new M3::Card(M3::CardRole::SurfaceLow, 14,
                                 m_listLayout->parentWidget());
        row->setObjectName(QStringLiteral("routingRuleRow"));
        row->setMinimumHeight(52);
        auto *layout = new QHBoxLayout(row);
        layout->setContentsMargins(12, 6, 12, 6);
        layout->setSpacing(8);

        auto *toggle = new M3::Switch(row);
        toggle->setObjectName(QStringLiteral("routingRuleEnabled"));
        toggle->setChecked(rule.enabled);
        connect(toggle, &QAbstractButton::toggled, this, [this, rule](bool checked) {
            RoutingRule updated = rule;
            updated.enabled = checked;
            m_store->update(updated);
            rebuildList();
        });
        layout->addWidget(toggle, 0, Qt::AlignVCenter);

        auto *kind = new M3::Badge(RoutingRule::kindLabel(rule.kind),
                                   rule.enabled ? M3::Badge::Tone::Primary
                                                : M3::Badge::Tone::Neutral,
                                   row);
        kind->setObjectName(QStringLiteral("routingRuleKindBadge"));
        layout->addWidget(kind, 0, Qt::AlignVCenter);

        auto *label = new M3::ElidedLabel(rule.value, row);
        label->setObjectName(QStringLiteral("routingRuleSummary"));
        label->setAlignment(Qt::AlignLeft | Qt::AlignVCenter);
        label->setToolTip(QStringLiteral("%1 %2").arg(RoutingRule::kindLabel(rule.kind),
                                                     rule.value));
        label->setEnabled(rule.enabled);
        layout->addWidget(label, 1);

        auto *target = new M3::Dropdown(row);
        target->setObjectName(QStringLiteral("routingRuleRowTarget"));
        target->addItem(RoutingRule::targetLabel(RoutingRuleTarget::Proxy));
        target->addItem(RoutingRule::targetLabel(RoutingRuleTarget::Direct));
        target->addItem(RoutingRule::targetLabel(RoutingRuleTarget::Block));
        target->setCurrentIndex(rule.target == RoutingRuleTarget::Direct
                                    ? 1
                                    : (rule.target == RoutingRuleTarget::Block ? 2 : 0));
        target->setFixedWidth(112);
        connect(target, &M3::Dropdown::currentIndexChanged, this, [this, rule](int index) {
            RoutingRule updated = rule;
            updated.target = index == 1 ? RoutingRuleTarget::Direct
                                        : (index == 2 ? RoutingRuleTarget::Block
                                                      : RoutingRuleTarget::Proxy);
            m_store->update(updated);
            rebuildList();
        });
        layout->addWidget(target, 0, Qt::AlignVCenter);

        auto *up = new M3::PillButton(QString(), row);
        up->setObjectName(QStringLiteral("routingRuleMoveUp"));
        up->setButtonSize(M3::ButtonSize::Small);
        up->setVariant(M3::ButtonVariant::Text);
        up->setIconOnly(true);
        up->setLeadingIcon(QStringLiteral(":/icons/chevron-up.svg"), 16);
        up->setToolTip(QStringLiteral("上移（提高优先级）"));
        up->setEnabled(i > 0);
        connect(up, &QPushButton::clicked, this, [this, rule] {
            m_store->move(rule.id, -1);
            rebuildList();
        });
        layout->addWidget(up, 0, Qt::AlignVCenter);

        auto *down = new M3::PillButton(QString(), row);
        down->setObjectName(QStringLiteral("routingRuleMoveDown"));
        down->setButtonSize(M3::ButtonSize::Small);
        down->setVariant(M3::ButtonVariant::Text);
        down->setIconOnly(true);
        down->setLeadingIcon(QStringLiteral(":/icons/chevron-down.svg"), 16);
        down->setToolTip(QStringLiteral("下移（降低优先级）"));
        down->setEnabled(i + 1 < rules.size());
        connect(down, &QPushButton::clicked, this, [this, rule] {
            m_store->move(rule.id, 1);
            rebuildList();
        });
        layout->addWidget(down, 0, Qt::AlignVCenter);

        auto *remove = new M3::PillButton(QString(), row);
        remove->setObjectName(QStringLiteral("routingRuleRemove"));
        remove->setButtonSize(M3::ButtonSize::Small);
        remove->setVariant(M3::ButtonVariant::Text);
        remove->setIconOnly(true);
        remove->setLeadingIcon(QStringLiteral(":/icons/trash.svg"), 16);
        remove->setToolTip(QStringLiteral("删除这条规则"));
        connect(remove, &QPushButton::clicked, this, [this, rule] {
            m_store->remove(rule.id);
            rebuildList();
        });
        layout->addWidget(remove, 0, Qt::AlignVCenter);

        m_listLayout->addWidget(row);
    }
    m_listLayout->addStretch(1);

    if (m_scroll) {
        const int contentHeight = m_listLayout->sizeHint().height() + 8;
        m_scroll->setFixedHeight(qBound(120, contentHeight, 340));
    }
    adjustSize();
}
