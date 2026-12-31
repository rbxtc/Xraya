#include "RoutingPage.h"

#include "Paths.h"
#include "RoutingRule.h"
#include "Settings.h"
#include "Theme.h"
#include "XrayProcess.h"

#include <QDateTime>
#include <QFileInfo>
#include <QFrame>
#include <QHBoxLayout>
#include <QIcon>
#include <QLabel>
#include <QLineEdit>
#include <QPainter>
#include <QPixmap>
#include <QScrollArea>
#include <QSettings>
#include <QSignalBlocker>
#include <QVBoxLayout>

#include <algorithm>

namespace {

constexpr int kMaxContentWidth = 960;

QString geoStatusText(const QString &assetDir, const QString &fileName)
{
    if (assetDir.isEmpty())
        return QStringLiteral("未下载，使用内置回退规则");
    const QString path = assetDir + QLatin1Char('/') + fileName;
    const QFileInfo info(path);
    if (!info.exists() || info.size() <= 0)
        return QStringLiteral("未下载，使用内置回退规则");
    const QString size = info.size() >= 1024 * 1024
                             ? QStringLiteral("%1 MB").arg(info.size() / 1024.0 / 1024.0, 0, 'f', 1)
                             : QStringLiteral("%1 KB").arg(info.size() / 1024.0, 0, 'f', 0);
    return QStringLiteral("已就绪 · %1 · 更新于 %2")
        .arg(size, info.lastModified().toLocalTime().toString(QStringLiteral("MM-dd HH:mm")));
}

QString targetTone(RoutingRuleTarget target)
{
    switch (target) {
    case RoutingRuleTarget::Proxy: return QStringLiteral("primary");
    case RoutingRuleTarget::Direct: return QStringLiteral("success");
    case RoutingRuleTarget::Block: return QStringLiteral("danger");
    }
    return QStringLiteral("primary");
}

QIcon themedIcon(const QString &resourcePath, const QColor &color, int pixels = 16)
{
    const QIcon source(resourcePath);
    if (source.isNull())
        return source;
    QPixmap glyph = source.pixmap(QSize(pixels, pixels));
    if (glyph.isNull())
        return source;
    glyph.setDevicePixelRatio(1.0);
    QPixmap canvas(glyph.size());
    canvas.fill(Qt::transparent);
    {
        QPainter painter(&canvas);
        painter.drawPixmap(0, 0, glyph);
        painter.setCompositionMode(QPainter::CompositionMode_SourceIn);
        painter.fillRect(canvas.rect(), color);
    }
    return QIcon(canvas);
}

QString kindIcon(RoutingRuleKind kind)
{
    switch (kind) {
    case RoutingRuleKind::GeoSite:
    case RoutingRuleKind::GeoIp:
        return QStringLiteral(":/icons/database.svg");
    case RoutingRuleKind::Port:
        return QStringLiteral(":/icons/lan.svg");
    default:
        return QStringLiteral(":/icons/globe.svg");
    }
}

} // namespace

RoutingPage::RoutingPage(QWidget *parent)
    : M3::Page(QStringLiteral(":/icons/layers.svg"), QStringLiteral("路由与分流规则"),
               QStringLiteral("控制流量去向（直连 / 代理 / 拦截）与 GeoIP / GeoSite 路由库管理。"),
               parent)
{
    buildUi();
    RoutingRuleStore &store = RoutingRuleStore::shared();
    connect(&store, &RoutingRuleStore::changed, this, [this] {
        showRuleError(QString());
        rebuildRules();
    });
    reload();
}

void RoutingPage::buildUi()
{
    auto *applyButton = new M3::PillButton(QStringLiteral("立即应用并保存"), this);
    applyButton->setObjectName(QStringLiteral("routingApplyButton"));
    applyButton->setButtonSize(M3::ButtonSize::Medium);
    applyButton->setVariant(M3::ButtonVariant::Filled);
    applyButton->setLeadingIcon(QStringLiteral(":/icons/check.svg"), 18);
    connect(applyButton, &QPushButton::clicked, this, [this] {
        emit applyRequested(routingMode(), m_adBlock->isChecked(),
                            m_dnsStrategy->currentIndex());
        if (m_applyHint)
            m_applyHint->setText(QStringLiteral("已保存；重新连接后生效。"));
    });
    header()->addAction(applyButton);

    auto *outer = bodyLayout();
    auto *scroll = new QScrollArea(this);
    scroll->setObjectName(QStringLiteral("routingScroll"));
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);

    auto *host = new QWidget(scroll);
    auto *hostLayout = new QHBoxLayout(host);
    hostLayout->setContentsMargins(0, 0, 0, 0);
    hostLayout->setSpacing(0);
    hostLayout->addStretch(1);
    auto *column = new QWidget(host);
    column->setMaximumWidth(kMaxContentWidth);
    column->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
    auto *layout = new QVBoxLayout(column);
    layout->setContentsMargins(0, 0, 0, 24);
    layout->setSpacing(16);

    layout->addWidget(buildModeCard());
    layout->addWidget(buildGeoCard());
    layout->addWidget(buildRulesCard(), 1);

    m_applyHint = new QLabel(QStringLiteral("修改后点右上角「立即应用并保存」；已连接时需重连生效。"),
                             column);
    m_applyHint->setObjectName(QStringLiteral("settingsHint"));
    m_applyHint->setWordWrap(true);
    layout->addWidget(m_applyHint);
    layout->addStretch(1);

    hostLayout->addWidget(column, 1000);
    hostLayout->addStretch(1);
    scroll->setWidget(host);
    outer->addWidget(scroll, 1);
}

QWidget *RoutingPage::buildModeCard()
{
    auto *card = new M3::Card(M3::CardRole::SurfaceContainer, M3::Shape::Xl, this);
    card->setObjectName(QStringLiteral("routingModeCard"));
    auto *layout = new QVBoxLayout(card);
    layout->setContentsMargins(20, 16, 20, 16);
    layout->setSpacing(12);

    auto *title = new QLabel(QStringLiteral("分流模式"), card);
    title->setObjectName(QStringLiteral("cardTitle"));
    layout->addWidget(title);

    m_mode = new M3::SegmentedControl(card);
    m_mode->setObjectName(QStringLiteral("routingModeControl"));
    m_mode->addOption(QStringLiteral("规则分流"));
    m_mode->addOption(QStringLiteral("全局代理"));
    m_mode->addOption(QStringLiteral("全局直连"));
    m_mode->addOption(QStringLiteral("纯自定义"));
    layout->addWidget(m_mode, 0, Qt::AlignLeft);

    m_modeDescription = new QLabel(card);
    m_modeDescription->setObjectName(QStringLiteral("settingsHint"));
    m_modeDescription->setWordWrap(true);
    layout->addWidget(m_modeDescription);

    connect(m_mode, &M3::SegmentedControl::currentChanged, this, [this](int index) {
        switch (index) {
        case 1:
            m_modeDescription->setText(QStringLiteral("所有流量都走当前节点（不绕过局域网 / 大陆）。"));
            break;
        case 2:
            m_modeDescription->setText(QStringLiteral("只保留本地入站，不转发任何流量。"));
            break;
        case 3:
            m_modeDescription->setText(
                QStringLiteral("只执行你写的规则；不会自动绕过私网或大陆站点。"));
            break;
        default:
            m_modeDescription->setText(
                QStringLiteral("绕过局域网与大陆站点，其余流量走代理（推荐日常使用）。"));
            break;
        }
    });

    auto *row = new QWidget(card);
    auto *rowLayout = new QHBoxLayout(row);
    rowLayout->setContentsMargins(0, 0, 0, 0);
    rowLayout->setSpacing(12);

    auto *adBlockLabel = new QLabel(QStringLiteral("广告拦截"), row);
    adBlockLabel->setObjectName(QStringLiteral("settingsLabel"));
    m_adBlock = new M3::Switch(row);
    m_adBlock->setObjectName(QStringLiteral("routingAdBlockSwitch"));
    auto *dnsLabel = new QLabel(QStringLiteral("DNS 解析策略"), row);
    dnsLabel->setObjectName(QStringLiteral("settingsLabel"));
    m_dnsStrategy = new M3::Dropdown(row);
    m_dnsStrategy->setObjectName(QStringLiteral("routingDnsStrategy"));
    m_dnsStrategy->addItem(QStringLiteral("AsIs（不解析）"));
    m_dnsStrategy->addItem(QStringLiteral("IPIfNonMatch（推荐）"));
    m_dnsStrategy->addItem(QStringLiteral("IPOnDemand（即时解析）"));

    rowLayout->addWidget(adBlockLabel);
    rowLayout->addWidget(m_adBlock);
    rowLayout->addSpacing(24);
    rowLayout->addWidget(dnsLabel);
    rowLayout->addWidget(m_dnsStrategy);
    rowLayout->addStretch(1);
    layout->addWidget(row);

    auto *hint = new QLabel(
        QStringLiteral("广告拦截会在规则最前面注入 geosite:category-ads-all → 拦截。"), card);
    hint->setObjectName(QStringLiteral("settingsHint"));
    hint->setWordWrap(true);
    layout->addWidget(hint);
    return card;
}

QWidget *RoutingPage::buildGeoCard()
{
    auto *card = new M3::Card(M3::CardRole::SurfaceContainer, M3::Shape::Xl, this);
    card->setObjectName(QStringLiteral("routingGeoCard"));
    auto *layout = new QVBoxLayout(card);
    layout->setContentsMargins(20, 16, 20, 16);
    layout->setSpacing(10);

    auto *head = new QHBoxLayout;
    auto *title = new QLabel(QStringLiteral("GeoIP & GeoSite 路由数据库"), card);
    title->setObjectName(QStringLiteral("cardTitle"));
    head->addWidget(title);
    head->addStretch(1);
    m_geoMirror = new M3::Dropdown(card);
    m_geoMirror->setObjectName(QStringLiteral("routingGeoMirror"));
    m_geoMirror->addItem(QStringLiteral("GitHub 官方源"));
    m_geoMirror->addItem(QStringLiteral("ghfast 镜像"));
    m_geoMirror->addItem(QStringLiteral("gh-proxy 镜像"));
    m_geoMirror->setMinimumWidth(150);
    const int storedMirror = QSettings().value(QStringLiteral("geo/mirror"), 0).toInt();
    m_geoMirror->setCurrentIndex(qBound(0, storedMirror, 2));
    connect(m_geoMirror, &M3::Dropdown::currentIndexChanged, this, [this](int index) {
        QSettings().setValue(QStringLiteral("geo/mirror"), index);
        emit logMessage(QStringLiteral("路由库下载源：%1").arg(
            m_geoMirror->currentText()));
    });
    head->addWidget(m_geoMirror);
    head->addSpacing(8);
    m_geoUpdateButton = new M3::PillButton(QStringLiteral("更新路由库"), card);
    m_geoUpdateButton->setObjectName(QStringLiteral("routingGeoUpdate"));
    m_geoUpdateButton->setButtonSize(M3::ButtonSize::Medium);
    m_geoUpdateButton->setVariant(M3::ButtonVariant::Tonal);
    m_geoUpdateButton->setLeadingIcon(QStringLiteral(":/icons/download.svg"), 16);
    connect(m_geoUpdateButton, &QPushButton::clicked, this, &RoutingPage::geoUpdateRequested);
    head->addWidget(m_geoUpdateButton);
    layout->addLayout(head);

    auto makeFileRow = [card, layout](const QString &fileName, QLabel **statusOut) {
        auto *row = new QWidget(card);
        auto *rowLayout = new QHBoxLayout(row);
        rowLayout->setContentsMargins(0, 2, 0, 2);
        rowLayout->setSpacing(10);
        auto *icon = new QLabel(row);
        icon->setObjectName(QStringLiteral("routingGeoIcon"));
        icon->setProperty("iconResource", QStringLiteral(":/icons/database.svg"));
        icon->setFixedSize(28, 28);
        icon->setPixmap(themedIcon(QStringLiteral(":/icons/database.svg"),
                                   Theme::palette().onSecondaryContainer, 20)
                            .pixmap(20, 20));
        auto *name = new QLabel(fileName, row);
        name->setObjectName(QStringLiteral("settingsLabel"));
        auto *status = new QLabel(row);
        status->setObjectName(QStringLiteral("settingsValue"));
        status->setWordWrap(true);
        rowLayout->addWidget(icon);
        rowLayout->addWidget(name);
        rowLayout->addWidget(status, 1);
        layout->addWidget(row);
        *statusOut = status;
    };
    makeFileRow(QStringLiteral("geoip.dat"), &m_geoIpStatus);
    makeFileRow(QStringLiteral("geosite.dat"), &m_geoSiteStatus);

    m_geoProgress = new M3::LinearProgress(card);
    m_geoProgress->setObjectName(QStringLiteral("routingGeoProgress"));
    m_geoProgress->setVisible(false);
    layout->addWidget(m_geoProgress);

    m_geoMessage = new QLabel(card);
    m_geoMessage->setObjectName(QStringLiteral("settingsHint"));
    m_geoMessage->setWordWrap(true);
    m_geoMessage->setVisible(false);
    layout->addWidget(m_geoMessage);

    auto *path = new QLabel(QStringLiteral("存储路径：%1").arg(Paths::dataDir()), card);
    path->setObjectName(QStringLiteral("settingsHint"));
    path->setWordWrap(true);
    layout->addWidget(path);
    return card;
}

QWidget *RoutingPage::buildRulesCard()
{
    auto *card = new M3::Card(M3::CardRole::SurfaceContainer, M3::Shape::Xl, this);
    card->setObjectName(QStringLiteral("routingRulesCard"));
    auto *layout = new QVBoxLayout(card);
    layout->setContentsMargins(20, 16, 20, 16);
    layout->setSpacing(10);

    auto *head = new QHBoxLayout;
    auto *title = new QLabel(QStringLiteral("自定义分流规则"), card);
    title->setObjectName(QStringLiteral("cardTitle"));
    head->addWidget(title);
    head->addStretch(1);
    m_ruleCount = new QLabel(card);
    m_ruleCount->setObjectName(QStringLiteral("settingsHint"));
    head->addWidget(m_ruleCount);
    layout->addLayout(head);

    auto *filterRow = new QHBoxLayout;
    filterRow->setSpacing(8);
    const struct { const char *text; int target; } kFilters[] = {
        {"全部", -1}, {"代理", 0}, {"直连", 1}, {"拦截", 2},
    };
    for (const auto &entry : kFilters) {
        auto *chip = new M3::Chip(QString::fromUtf8(entry.text), card);
        chip->setObjectName(QStringLiteral("routingRuleFilter"));
        chip->setProperty("ruleTarget", entry.target);
        const int target = entry.target;
        connect(chip, &QAbstractButton::clicked, this, [this, target] {
            m_filterTarget = target;
            for (M3::Chip *other : m_filterChips)
                other->setActive(other->property("ruleTarget").toInt() == target);
            rebuildRules();
        });
        m_filterChips.append(chip);
        filterRow->addWidget(chip);
    }
    filterRow->addStretch(1);
    auto *resetButton = new M3::PillButton(QStringLiteral("恢复默认规则"), card);
    resetButton->setObjectName(QStringLiteral("routingRuleReset"));
    resetButton->setButtonSize(M3::ButtonSize::Small);
    resetButton->setVariant(M3::ButtonVariant::Text);
    resetButton->setLeadingIcon(QStringLiteral(":/icons/refresh.svg"), 14);
    connect(resetButton, &QPushButton::clicked, this, [this] {
        RoutingRuleStore &store = RoutingRuleStore::shared();
        RoutingRule direct;
        direct.kind = RoutingRuleKind::GeoIp;
        direct.value = QStringLiteral("private");
        direct.target = RoutingRuleTarget::Direct;
        RoutingRule cn;
        cn.kind = RoutingRuleKind::GeoSite;
        cn.value = QStringLiteral("cn");
        cn.target = RoutingRuleTarget::Direct;
        QString error;
        if (!store.replaceAll({direct, cn}, &error)) {
            showRuleError(error);
            return;
        }
        emit logMessage(QStringLiteral("已恢复默认分流规则（私网 + 大陆直连）"));
    });
    filterRow->addWidget(resetButton);
    layout->addLayout(filterRow);

    auto *form = new QWidget(card);
    form->setObjectName(QStringLiteral("routingRuleForm"));
    auto *formLayout = new QHBoxLayout(form);
    formLayout->setContentsMargins(0, 0, 0, 0);
    formLayout->setSpacing(8);
    m_kind = new M3::Dropdown(form);
    m_kind->setObjectName(QStringLiteral("routingRuleKind"));
    m_kind->addItem(QStringLiteral("域名后缀"));
    m_kind->addItem(QStringLiteral("域名关键字"));
    m_kind->addItem(QStringLiteral("IP / CIDR"));
    m_kind->addItem(QStringLiteral("端口"));
    m_kind->addItem(QStringLiteral("GeoSite"));
    m_kind->addItem(QStringLiteral("GeoIP"));
    m_kind->setMinimumWidth(130);
    m_value = new QLineEdit(form);
    m_value->setObjectName(QStringLiteral("routingRuleValue"));
    m_value->setPlaceholderText(QStringLiteral("如 openai.com / 10.0.0.0/8 / 443 / cn"));
    m_value->setMinimumWidth(220);
    m_target = new M3::Dropdown(form);
    m_target->setObjectName(QStringLiteral("routingRuleTarget"));
    m_target->addItem(QStringLiteral("代理"));
    m_target->addItem(QStringLiteral("直连"));
    m_target->addItem(QStringLiteral("拦截"));
    m_target->setMinimumWidth(100);
    m_addButton = new M3::PillButton(QStringLiteral("添加规则"), form);
    m_addButton->setObjectName(QStringLiteral("routingRuleAdd"));
    m_addButton->setButtonSize(M3::ButtonSize::Medium);
    m_addButton->setVariant(M3::ButtonVariant::Tonal);
    m_addButton->setLeadingIcon(QStringLiteral(":/icons/plus.svg"), 16);
    connect(m_addButton, &QPushButton::clicked, this, &RoutingPage::addRuleFromForm);
    connect(m_value, &QLineEdit::returnPressed, this, &RoutingPage::addRuleFromForm);

    formLayout->addWidget(m_kind);
    formLayout->addWidget(m_value, 1);
    formLayout->addWidget(m_target);
    formLayout->addWidget(m_addButton);
    layout->addWidget(form);

    m_ruleError = new QLabel(card);
    m_ruleError->setObjectName(QStringLiteral("settingsHint"));
    m_ruleError->setProperty("level", "danger");
    m_ruleError->setWordWrap(true);
    m_ruleError->setVisible(false);
    layout->addWidget(m_ruleError);

    auto *listCard = new QWidget(card);
    listCard->setObjectName(QStringLiteral("routingRuleList"));
    m_ruleLayout = new QVBoxLayout(listCard);
    m_ruleLayout->setContentsMargins(0, 0, 0, 0);
    m_ruleLayout->setSpacing(6);
    layout->addWidget(listCard);
    layout->addStretch(1);
    return card;
}

int RoutingPage::routingMode() const
{
    return m_mode ? m_mode->currentIndex() : 0;
}

void RoutingPage::setRoutingMode(int mode)
{
    // Update only the mode and its description, keeping draft rules and filters intact.
    m_mode->setCurrentIndex(qBound(0, mode, 3));
}

void RoutingPage::reload()
{
    const Settings &settings = Settings::instance();
    const QSignalBlocker blockAd(m_adBlock);
    const QSignalBlocker blockDns(m_dnsStrategy);

    setRoutingMode(settings.routingMode());
    m_adBlock->setChecked(settings.adBlockEnabled());
    m_dnsStrategy->setCurrentIndex(qBound(0, settings.dnsStrategy(), 2));

    for (M3::Chip *chip : m_filterChips)
        chip->setActive(chip->property("ruleTarget").toInt() == m_filterTarget);
    const RoutingRuleStore &store = RoutingRuleStore::shared();
    if (!store.loaded() && !store.lastError().isEmpty())
        showRuleError(QStringLiteral("规则文件读取失败：%1").arg(store.lastError()));
    else
        showRuleError(QString());

    refreshGeoStatus();
    rebuildRules();
}

void RoutingPage::setGeoUpdateProgress(int percent)
{
    if (!m_geoProgress)
        return;
    m_geoProgress->setVisible(true);
    m_geoProgress->setIndeterminate(false);
    m_geoProgress->setValue(qBound(0, percent, 100) / 100.0);
    if (m_geoMessage) {
        m_geoMessage->setVisible(true);
        m_geoMessage->setText(QStringLiteral("正在下载路由库… %1%").arg(qBound(0, percent, 100)));
    }
}

void RoutingPage::setGeoUpdateFinished(bool ok, const QString &message)
{
    if (m_geoProgress) {
        if (ok)
            m_geoProgress->setValue(1.0);
        else
            m_geoProgress->setVisible(false);
    }
    if (m_geoMessage) {
        m_geoMessage->setVisible(true);
        m_geoMessage->setText(message);
    }
    refreshGeoStatus();
}

void RoutingPage::refreshGeoStatus()
{
    const QString corePath = Settings::instance().corePath();
    const QString assetDir = XrayProcess::geoAssetDirectory(corePath);
    const QString displayDir = assetDir.isEmpty() ? Paths::dataDir() : assetDir;
    if (m_geoIpStatus)
        m_geoIpStatus->setText(geoStatusText(displayDir, QStringLiteral("geoip.dat")));
    if (m_geoSiteStatus)
        m_geoSiteStatus->setText(geoStatusText(displayDir, QStringLiteral("geosite.dat")));
    if (m_geoUpdateButton) {
        const bool ready = !assetDir.isEmpty();
        m_geoUpdateButton->setText(ready ? QStringLiteral("重新下载路由库")
                                         : QStringLiteral("更新路由库"));
    }
}

void RoutingPage::showRuleError(const QString &text)
{
    if (!m_ruleError)
        return;
    m_ruleError->setText(text);
    m_ruleError->setVisible(!text.isEmpty());
}

void RoutingPage::addRuleFromForm()
{
    if (!m_kind || !m_value || !m_target)
        return;
    RoutingRule rule;
    rule.kind = static_cast<RoutingRuleKind>(m_kind->currentIndex());
    rule.value = m_value->text().trimmed();
    rule.target = static_cast<RoutingRuleTarget>(m_target->currentIndex());
    rule.enabled = true;

    QString error;
    if (!m_editingRuleId.isEmpty()) {
        rule.id = m_editingRuleId;
        if (const QVector<RoutingRule> rules = RoutingRuleStore::shared().rules();
            std::any_of(rules.cbegin(), rules.cend(), [this](const RoutingRule &existing) {
                return existing.id == m_editingRuleId;
            })) {
            for (const RoutingRule &existing : rules) {
                if (existing.id == m_editingRuleId)
                    rule.enabled = existing.enabled;
            }
        }
        if (!RoutingRuleStore::shared().update(rule, &error)) {
            showRuleError(error);
            return;
        }
        emit logMessage(QStringLiteral("已更新分流规则：%1").arg(rule.summary()));
    } else if (!RoutingRuleStore::shared().add(rule, &error)) {
        showRuleError(error);
        return;
    } else {
        emit logMessage(QStringLiteral("已添加分流规则：%1").arg(rule.summary()));
    }
    showRuleError(QString());
    m_editingRuleId.clear();
    m_addButton->setText(QStringLiteral("添加规则"));
    m_value->clear();
}

void RoutingPage::rebuildRules()
{
    if (!m_ruleLayout)
        return;
    while (QLayoutItem *item = m_ruleLayout->takeAt(0)) {
        if (QWidget *widget = item->widget())
            widget->deleteLater();
        delete item;
    }

    const QVector<RoutingRule> rules = RoutingRuleStore::shared().rules();
    int visible = 0;
    for (const RoutingRule &rule : rules) {
        if (m_filterTarget >= 0 && static_cast<int>(rule.target) != m_filterTarget)
            continue;

        auto *row = new QWidget(m_ruleList);
        row->setObjectName(QStringLiteral("routingRuleRow"));
        auto *rowLayout = new QHBoxLayout(row);
        rowLayout->setContentsMargins(8, 4, 8, 4);
        rowLayout->setSpacing(10);

        auto *toggle = new M3::Switch(row);
        toggle->setObjectName(QStringLiteral("routingRuleEnabled"));
        toggle->setChecked(rule.enabled);
        connect(toggle, &QAbstractButton::toggled, row, [this, rule](bool checked) {
            RoutingRule updated = rule;
            updated.enabled = checked;
            QString error;
            if (!RoutingRuleStore::shared().update(updated, &error)) {
                showRuleError(error);
                rebuildRules();
            }
        });
        rowLayout->addWidget(toggle);

        auto *icon = new QLabel(row);
        icon->setFixedSize(20, 20);
        icon->setPixmap(themedIcon(kindIcon(rule.kind),
                                   Theme::palette().onSurfaceVariant, 16)
                            .pixmap(16, 16));
        rowLayout->addWidget(icon);

        auto *kind = new QLabel(RoutingRule::kindLabel(rule.kind), row);
        kind->setObjectName(QStringLiteral("settingsValue"));
        kind->setMinimumWidth(84);
        rowLayout->addWidget(kind);

        auto *value = new M3::ElidedLabel(rule.value, row);
        value->setObjectName(QStringLiteral("routingRuleValueLabel"));
        value->setToolTip(rule.value);
        value->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
        rowLayout->addWidget(value, 1);

        auto *target = new M3::Badge(RoutingRule::targetLabel(rule.target),
                                     rule.target == RoutingRuleTarget::Proxy
                                         ? M3::Badge::Tone::Primary
                                         : (rule.target == RoutingRuleTarget::Direct
                                                ? M3::Badge::Tone::Success
                                                : M3::Badge::Tone::Error),
                                     row);
        target->setProperty("tone", targetTone(rule.target));
        rowLayout->addWidget(target);

        auto *up = new M3::PillButton(QStringLiteral("↑"), row);
        up->setObjectName(QStringLiteral("routingRuleUp"));
        up->setButtonSize(M3::ButtonSize::Small);
        up->setVariant(M3::ButtonVariant::Text);
        up->setFixedWidth(32);
        up->setToolTip(QStringLiteral("上移（优先级更高）"));
        connect(up, &QPushButton::clicked, this, [this, id = rule.id] {
            QString error;
            if (!RoutingRuleStore::shared().move(id, -1, &error)) {
                showRuleError(error);
                rebuildRules();
            }
        });
        rowLayout->addWidget(up);

        auto *down = new M3::PillButton(QStringLiteral("↓"), row);
        down->setObjectName(QStringLiteral("routingRuleDown"));
        down->setButtonSize(M3::ButtonSize::Small);
        down->setVariant(M3::ButtonVariant::Text);
        down->setFixedWidth(32);
        down->setToolTip(QStringLiteral("下移（优先级更低）"));
        connect(down, &QPushButton::clicked, this, [this, id = rule.id] {
            QString error;
            if (!RoutingRuleStore::shared().move(id, 1, &error)) {
                showRuleError(error);
                rebuildRules();
            }
        });
        rowLayout->addWidget(down);

        auto *edit = new M3::PillButton(QString(), row);
        edit->setObjectName(QStringLiteral("routingRuleEdit"));
        edit->setButtonSize(M3::ButtonSize::Small);
        edit->setVariant(M3::ButtonVariant::Text);
        edit->setIconOnly(true);
        edit->setLeadingIcon(QStringLiteral(":/icons/edit.svg"), 16);
        edit->setToolTip(QStringLiteral("编辑这条规则"));
        connect(edit, &QPushButton::clicked, this, [this, rule] {
            m_editingRuleId = rule.id;
            m_kind->setCurrentIndex(static_cast<int>(rule.kind));
            m_value->setText(rule.value);
            m_target->setCurrentIndex(static_cast<int>(rule.target));
            m_addButton->setText(QStringLiteral("保存修改"));
            m_value->setFocus();
        });
        rowLayout->addWidget(edit);

        auto *remove = new M3::PillButton(QString(), row);
        remove->setObjectName(QStringLiteral("routingRuleDelete"));
        remove->setButtonSize(M3::ButtonSize::Small);
        remove->setVariant(M3::ButtonVariant::Text);
        remove->setIconOnly(true);
        remove->setLeadingIcon(QStringLiteral(":/icons/trash.svg"), 16);
        remove->setToolTip(QStringLiteral("删除这条规则"));
        connect(remove, &QPushButton::clicked, this, [this, id = rule.id] {
            QString error;
            if (!RoutingRuleStore::shared().remove(id, &error)) {
                showRuleError(error);
                rebuildRules();
            }
        });
        rowLayout->addWidget(remove);

        m_ruleLayout->addWidget(row);
        ++visible;
    }

    if (visible == 0) {
        auto *empty = new QLabel(
            m_filterTarget < 0
                ? QStringLiteral("还没有自定义规则。上面添加一条，或点「恢复默认规则」。")
                : QStringLiteral("当前筛选下没有规则。"),
            m_ruleList);
        empty->setObjectName(QStringLiteral("settingsHint"));
        empty->setWordWrap(true);
        m_ruleLayout->addWidget(empty);
    }
    if (m_ruleCount)
        m_ruleCount->setText(QStringLiteral("%1 / %2 条").arg(visible).arg(rules.size()));
}

void RoutingPage::applyTheme()
{
    header()->refreshTheme();
    for (M3::PillButton *button : m_iconButtons) {
        if (button)
            button->refreshTheme();
    }
    if (m_geoUpdateButton)
        m_geoUpdateButton->refreshTheme();
    const QColor iconColor = Theme::palette().onSecondaryContainer;
    for (QLabel *icon : findChildren<QLabel *>(QStringLiteral("routingGeoIcon"))) {
        const QString glyph = icon->property("iconResource").toString();
        if (!glyph.isEmpty())
            icon->setPixmap(themedIcon(glyph, iconColor, 20).pixmap(20, 20));
    }
    m_mode->update();
    rebuildRules();
    refreshGeoStatus();
    update();
}
