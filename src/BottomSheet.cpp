#include "BottomSheet.h"

#include "SpeedSparkline.h"
#include "Theme.h"
#include "support/Motion.h"
#include "ui/M3.h"

#include <QAbstractAnimation>
#include <QAbstractButton>
#include <QAbstractItemView>
#include <QClipboard>
#include <QCursor>
#include <QEasingCurve>
#include <QEvent>
#include <QFileInfo>
#include <QFont>
#include <QFontDatabase>
#include <QFontInfo>
#include <QFontMetrics>
#include <QFrame>
#include <QGridLayout>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QIcon>
#include <QKeyEvent>
#include <QLabel>
#include <QLayout>
#include <QListWidget>
#include <QMouseEvent>
#include <QPainter>
#include <QPushButton>
#include <QRegularExpression>
#include <QResizeEvent>
#include <QScrollArea>
#include <QSignalBlocker>
#include <QStackedWidget>
#include <QStyle>
#include <QVBoxLayout>
#include <QVariantAnimation>
#include <QtMath>

#include <algorithm>

namespace {

QFont monoDataFont(int pixelSize)
{
    static const bool hasJetBrainsMono =
        QFontInfo(QFont(QStringLiteral("JetBrains Mono")))
            .family()
            .contains(QStringLiteral("JetBrains Mono"));
    QFont font = hasJetBrainsMono
                     ? QFont(QStringLiteral("JetBrains Mono"))
                     : QFontDatabase::systemFont(QFontDatabase::FixedFont);
    font.setPixelSize(pixelSize);
    return font;
}

QIcon themedIcon(const QString &resourcePath, const QColor &color, int pixels = 20)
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

QString countryFlag(const QString &code)
{
    const QString upper = code.trimmed().toUpper();
    if (upper.size() != 2 || !upper.at(0).isLetter() || !upper.at(1).isLetter())
        return QString();
    const char32_t base = 0x1F1E6;
    const char32_t first = base + (upper.at(0).unicode() - u'A');
    const char32_t second = base + (upper.at(1).unicode() - u'A');
    QString flag;
    flag.append(QString::fromUcs4(&first, 1));
    flag.append(QString::fromUcs4(&second, 1));
    return flag;
}

QString orDash(const QString &value)
{
    const QString trimmed = value.trimmed();
    return trimmed.isEmpty() ? QStringLiteral("—") : trimmed;
}

QString compactCoreVersion(const QString &corePath, const QString &version)
{
    const QString path = corePath.trimmed();
    const QString raw = version.trimmed();
    if (path.isEmpty() && raw.isEmpty())
        return QStringLiteral("未检测到内核");
    if (raw.isEmpty()) {
        const QString fileName = QFileInfo(path).fileName();
        return fileName.isEmpty() ? path : fileName;
    }

    static const QRegularExpression xrayPattern(
        QStringLiteral("\\bXray(?:-core)?\\s+(?:version\\s+)?([^\\s(]+)"),
        QRegularExpression::CaseInsensitiveOption);
    static const QRegularExpression goPattern(
        QStringLiteral("\\bgo(\\d+)\\.(\\d+)"),
        QRegularExpression::CaseInsensitiveOption);
    static const QRegularExpression versionPattern(
        QStringLiteral("\\bv?\\d+\\.\\d+(?:\\.\\d+)?"));

    QString product;
    const QRegularExpressionMatch xrayMatch = xrayPattern.match(raw);
    if (xrayMatch.hasMatch()) {
        product = QStringLiteral("Xray %1").arg(xrayMatch.captured(1));
    } else {
        const QRegularExpressionMatch versionMatch = versionPattern.match(raw);
        if (versionMatch.hasMatch()) {
            product = QStringLiteral("Xray %1").arg(versionMatch.captured(0));
        } else {
            const QString first = raw.section(QRegularExpression(QStringLiteral("\\s+")), 0, 0);
            product = first.contains(QStringLiteral("xray"), Qt::CaseInsensitive)
                          ? first
                          : QStringLiteral("Xray %1").arg(first);
        }
    }

    const QRegularExpressionMatch goMatch = goPattern.match(raw);
    if (goMatch.hasMatch()) {
        product += QStringLiteral(" · Go %1.%2")
                       .arg(goMatch.captured(1), goMatch.captured(2));
    }
    return product;
}

class FloatingPanel : public QWidget
{
public:
    explicit FloatingPanel(QWidget *parent = nullptr)
        : QWidget(parent)
    {
        setAttribute(Qt::WA_TranslucentBackground, true);
        setAttribute(Qt::WA_NoSystemBackground, true);
        setAutoFillBackground(false);
    }

    void setPanelAlpha(int alpha)
    {
        const int bounded = qBound(0, alpha, 255);
        if (m_alpha == bounded)
            return;
        m_alpha = bounded;
        update();
    }

protected:
    void paintEvent(QPaintEvent *) override
    {
        if (width() <= 0 || height() <= 0)
            return;
        const Theme::Palette &palette = Theme::palette();
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing, true);

        const QRectF box = QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5);
        const qreal radius = std::min(12.0, std::min(box.width(), box.height()) / 2.0);

        QColor fill = palette.surfaceHigh;
        fill.setAlpha(qBound(0, m_alpha, 255));
        painter.setPen(Qt::NoPen);
        painter.setBrush(fill);
        painter.drawRoundedRect(box, radius, radius);

        QColor border = palette.outlineVariant;
        border.setAlpha(130);
        painter.setBrush(Qt::NoBrush);
        painter.setPen(QPen(border, 1.0));
        painter.drawRoundedRect(box, radius, radius);
    }

private:
    int m_alpha = 230;
};

class HairlineSeparator : public QWidget
{
public:
    explicit HairlineSeparator(QWidget *parent = nullptr)
        : QWidget(parent)
    {
        setFixedSize(1, 32);
        setAttribute(Qt::WA_TransparentForMouseEvents, true);
        setAttribute(Qt::WA_TranslucentBackground, true);
        setAttribute(Qt::WA_NoSystemBackground, true);
    }

protected:
    void paintEvent(QPaintEvent *) override
    {
        QColor color = Theme::palette().outlineVariant;
        color.setAlpha(120);
        QPainter painter(this);
        painter.fillRect(rect(), color);
    }
};

M3::PillButton *makeIconButton(const QString &objectName, const QString &icon,
                               const QString &tooltip, QWidget *parent,
                               int size = 28, int iconPixels = 14)
{
    auto *button = new M3::PillButton(QString(), parent);
    button->setObjectName(objectName);
    button->setButtonSize(M3::ButtonSize::Small);
    button->setVariant(M3::ButtonVariant::Text);
    button->setIconOnly(true);
    button->setLeadingIcon(icon, iconPixels);
    button->setFixedSize(size, size);
    button->setToolTip(tooltip);
    return button;
}

M3::Card *makeCardShell(const QString &objectName, const QString &title, QWidget *parent,
                        QWidget *trailing = nullptr)
{
    auto *card = new M3::Card(M3::CardRole::SurfaceLow, 8, parent);
    card->setObjectName(objectName);
    card->setHairline(true);
    card->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);

    auto *layout = new QVBoxLayout(card);
    layout->setContentsMargins(12, 12, 12, 12);
    layout->setSpacing(8);

    auto *titleRow = new QHBoxLayout;
    titleRow->setContentsMargins(0, 0, 0, 0);
    titleRow->setSpacing(6);

    auto *titleLabel = new QLabel(title, card);
    titleLabel->setObjectName(QStringLiteral("cardTitle"));
    titleLabel->setAttribute(Qt::WA_TransparentForMouseEvents, true);
    titleRow->addWidget(titleLabel, 0, Qt::AlignVCenter);
    titleRow->addStretch(1);
    if (trailing != nullptr)
        titleRow->addWidget(trailing, 0, Qt::AlignVCenter);
    layout->addLayout(titleRow);
    return card;
}

QLabel *makeFieldCaption(const QString &text, QWidget *parent, int fixedWidth = 66)
{
    auto *label = new QLabel(text, parent);
    label->setObjectName(QStringLiteral("cardFieldCaption"));
    label->setFixedWidth(fixedWidth);
    label->setAlignment(Qt::AlignLeft | Qt::AlignVCenter);
    label->setAttribute(Qt::WA_TransparentForMouseEvents, true);
    return label;
}

QLabel *makeFieldValue(const QString &objectName, QWidget *parent)
{
    auto *label = new QLabel(QStringLiteral("—"), parent);
    label->setObjectName(objectName);
    label->setTextInteractionFlags(Qt::TextSelectableByMouse);
    label->setWordWrap(false);
    label->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
    label->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
    label->setMinimumWidth(0);
    label->setToolTip(QStringLiteral("—"));
    return label;
}

} // namespace

// Region badge used by the inspector header. Renders a two-letter ISO code or
// a globe glyph plus a state dot driven by the connection state machine.
class NodeBadge : public QWidget
{
public:
    explicit NodeBadge(QWidget *parent = nullptr)
        : QWidget(parent)
    {
        setObjectName(QStringLiteral("ipBarRegion"));
        setFixedSize(56, 56);
        setAttribute(Qt::WA_TransparentForMouseEvents, true);

        m_pulse = new QVariantAnimation(this);
        m_pulse->setStartValue(0.0);
        m_pulse->setEndValue(1.0);
        m_pulse->setDuration(1500);
        m_pulse->setLoopCount(-1);
        m_pulse->setEasingCurve(QEasingCurve::InOutSine);
        connect(m_pulse, &QVariantAnimation::valueChanged, this, [this](const QVariant &v) {
            m_pulseValue = v.toReal();
            update();
        });
    }

    void setRegion(const QString &code)
    {
        QString normalized = code.trimmed().toUpper();
        if (normalized.size() != 2 || !normalized.at(0).isLetter() || !normalized.at(1).isLetter())
            normalized.clear();
        if (m_region == normalized)
            return;
        m_region = normalized;
        update();
    }

    void setPhase(int phase)
    {
        m_phase = qBound(0, phase, 3);
        if (m_phase == 1 && Motion::enabled()) {
            if (m_pulse->state() != QAbstractAnimation::Running)
                m_pulse->start();
        } else {
            m_pulse->stop();
            m_pulseValue = 0.0;
        }
        update();
    }

    QSize sizeHint() const override { return QSize(56, 56); }

protected:
    void paintEvent(QPaintEvent *) override
    {
        const Theme::Palette &p = Theme::palette();
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing, true);

        const QRectF box = QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5);
        const bool idleEmpty = m_region.isEmpty() && m_phase == 0;
        painter.setPen(Qt::NoPen);
        painter.setBrush(idleEmpty ? p.surfaceHigh : p.secondaryContainer);
        painter.drawRoundedRect(box, 18, 18);

        if (m_phase == 0) {
            QColor border = p.outlineVariant;
            border.setAlpha(150);
            painter.setBrush(Qt::NoBrush);
            painter.setPen(QPen(border, 1.0));
            painter.drawRoundedRect(box, 18, 18);
        }

        const QColor content = idleEmpty ? p.onSurfaceVariant : p.onSecondaryContainer;
        if (m_region.isEmpty()) {
            const QIcon icon = themedIcon(QStringLiteral(":/icons/globe.svg"), content, 26);
            if (!icon.isNull())
                icon.paint(&painter, QRect(15, 15, 26, 26), Qt::AlignCenter);
        } else {
            QFont font = QWidget::font();
            font.setPixelSize(18);
            font.setWeight(QFont::Bold);
            painter.setFont(font);
            painter.setPen(content);
            painter.drawText(rect(), Qt::AlignCenter, m_region);
        }

        const qreal pulse = m_phase == 1 ? 0.5 + 0.5 * qSin(m_pulseValue * 6.283185307) : 1.0;
        QColor dot = m_phase == 2 ? p.success
                                  : m_phase == 1 ? p.warning
                                                 : m_phase == 3 ? p.danger : p.dotIdle;
        const QRectF dotRect(41.0, 41.0, 10.0, 10.0);

        if (m_phase == 1 || m_phase == 2) {
            QColor halo = dot;
            halo.setAlphaF(m_phase == 1 ? 0.10 + 0.14 * pulse : 0.18);
            painter.setPen(Qt::NoPen);
            painter.setBrush(halo);
            painter.drawEllipse(dotRect.adjusted(-4.0, -4.0, 4.0, 4.0));
        }

        painter.setPen(Qt::NoPen);
        painter.setBrush(p.surfaceLow);
        painter.drawEllipse(dotRect.adjusted(-1.5, -1.5, 1.5, 1.5));
        if (m_phase == 1)
            dot.setAlphaF(0.65 + 0.35 * pulse);
        painter.setBrush(dot);
        painter.drawEllipse(dotRect);
    }

private:
    QString m_region;
    int m_phase = 0;
    qreal m_pulseValue = 0.0;
    QVariantAnimation *m_pulse = nullptr;
};

BottomSheet::BottomSheet(QWidget *parent)
    : QWidget(parent)
{
    setupUi();
    buildDetailPage();

    m_inspectorAnim = new QVariantAnimation(this);
    m_inspectorAnim->setDuration(Motion::duration(220));
    m_inspectorAnim->setEasingCurve(QEasingCurve::OutCubic);
    connect(m_inspectorAnim, &QVariantAnimation::valueChanged, this,
            [this](const QVariant &value) {
                m_inspectorProgress = qBound(0.0, value.toReal(), 1.0);
                updateInspectorGeometryAndMask();
            });
    connect(m_inspectorAnim, &QVariantAnimation::finished, this, [this] {
        if (!m_inspectorShown) {
            m_inspectorProgress = 0.0;
            if (m_inspectorWidget)
                m_inspectorWidget->hide();
        } else {
            m_inspectorProgress = 1.0;
            if (m_inspectorWidget) {
                m_inspectorWidget->show();
                m_inspectorWidget->raise();
            }
        }
        updateInspectorGeometryAndMask();
    });

    m_snap = Snap::Collapsed;
    m_inspectorShown = false;
    m_inspectorProgress = 0.0;
    if (m_inspectorWidget)
        m_inspectorWidget->hide();
    if (m_collapseButton)
        m_collapseButton->setVisible(false);
    updateInspectorIcons();
    relayout();
}

void BottomSheet::setupUi()
{
    setObjectName(QStringLiteral("bottomSheet"));
    setFocusPolicy(Qt::StrongFocus);
    setMouseTracking(true);
    setAttribute(Qt::WA_TranslucentBackground, true);
    setAttribute(Qt::WA_NoSystemBackground, true);
    setAutoFillBackground(false);

    auto *dock = new FloatingPanel(this);
    m_dockWidget = dock;
    dock->setObjectName(QStringLiteral("sheetDock"));
    dock->setPanelAlpha(m_panelAlpha);

    auto *inspector = new FloatingPanel(this);
    m_inspectorWidget = inspector;
    inspector->setObjectName(QStringLiteral("inspectorPanel"));
    inspector->setPanelAlpha(m_panelAlpha);
    inspector->hide();

    // ---- Dock: node summary ----
    m_nodeBlock = new QWidget(dock);
    m_nodeBlock->setObjectName(QStringLiteral("summaryNodeBlock"));
    m_nodeBlock->setAttribute(Qt::WA_StyledBackground, true);
    m_nodeBlock->setAttribute(Qt::WA_Hover, true);
    m_nodeBlock->setCursor(Qt::PointingHandCursor);
    m_nodeBlock->setToolTip(QStringLiteral("点击展开节点快捷切换"));
    m_nodeBlock->setMinimumWidth(120);
    m_nodeBlock->setFixedHeight(56);
    m_nodeBlock->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    m_nodeBlock->installEventFilter(this);
    {
        auto *nodeLayout = new QVBoxLayout(m_nodeBlock);
        nodeLayout->setContentsMargins(10, 4, 10, 4);
        nodeLayout->setSpacing(1);

        auto *topRow = new QHBoxLayout;
        topRow->setContentsMargins(0, 0, 0, 0);
        topRow->setSpacing(6);

        m_summaryFlag = new QLabel(m_nodeBlock);
        m_summaryFlag->setObjectName(QStringLiteral("summaryFlag"));
        m_summaryFlag->setSizePolicy(QSizePolicy::Maximum, QSizePolicy::Preferred);
        m_summaryFlag->setAlignment(Qt::AlignCenter);
        m_summaryFlag->setAttribute(Qt::WA_TransparentForMouseEvents, true);
        m_summaryFlag->setVisible(false);

        auto *summary = new M3::ElidedLabel(QStringLiteral("未选择节点"), m_nodeBlock);
        m_summary = summary;
        m_summary->setObjectName(QStringLiteral("sheetSummary"));
        m_summary->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Preferred);
        m_summary->setAlignment(Qt::AlignLeft | Qt::AlignVCenter);
        m_summary->setAttribute(Qt::WA_TransparentForMouseEvents, true);
        QFont summaryFont = m_summary->font();
        summaryFont.setPixelSize(14);
        summaryFont.setWeight(QFont::DemiBold);
        m_summary->setFont(summaryFont);

        m_protocol = new QLabel(m_nodeBlock);
        m_protocol->setObjectName(QStringLiteral("sheetProtocol"));
        m_protocol->setSizePolicy(QSizePolicy::Maximum, QSizePolicy::Preferred);
        m_protocol->setAlignment(Qt::AlignCenter);
        m_protocol->setAttribute(Qt::WA_TransparentForMouseEvents, true);
        m_protocol->setVisible(false);

        topRow->addWidget(m_summaryFlag, 0, Qt::AlignVCenter);
        topRow->addWidget(m_summary, 0, Qt::AlignVCenter);
        topRow->addWidget(m_protocol, 0, Qt::AlignVCenter);
        topRow->addStretch(1);

        m_summaryMeta = new M3::ElidedLabel(QStringLiteral("—"), m_nodeBlock);
        m_summaryMeta->setObjectName(QStringLiteral("sheetSummaryMeta"));
        m_summaryMeta->setFont(monoDataFont(10));
        m_summaryMeta->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
        m_summaryMeta->setAlignment(Qt::AlignLeft | Qt::AlignVCenter);
        m_summaryMeta->setAttribute(Qt::WA_TransparentForMouseEvents, true);

        nodeLayout->addStretch(1);
        nodeLayout->addLayout(topRow);
        nodeLayout->addWidget(m_summaryMeta);
        nodeLayout->addStretch(1);
    }

    // ---- Dock: capture mode + routing ----
    m_dockControls = new QWidget(dock);
    m_dockControls->setObjectName(QStringLiteral("sheetDockControls"));
    m_dockControls->setAttribute(Qt::WA_TranslucentBackground, true);
    m_dockControls->setFixedHeight(40);
    m_dockControls->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
    {
        auto *controlsLayout = new QHBoxLayout(m_dockControls);
        controlsLayout->setContentsMargins(0, 0, 0, 0);
        controlsLayout->setSpacing(8);
        controlsLayout->setAlignment(Qt::AlignVCenter);

        m_captureModeButton = new M3::PillButton(QStringLiteral("仅本地入站"), m_dockControls);
        m_captureModeButton->setObjectName(QStringLiteral("captureModeButton"));
        m_captureModeButton->setButtonSize(M3::ButtonSize::Medium);
        m_captureModeButton->setVariant(M3::ButtonVariant::Outlined);
        m_captureModeButton->setTrailingIcon(QStringLiteral(":/icons/chevron-down.svg"), 14);
        m_captureModeButton->setToolTip(QStringLiteral("切换接管模式"));
        connect(m_captureModeButton, &QPushButton::clicked, this,
                &BottomSheet::captureModeMenuRequested);

        m_routingControl = new M3::SegmentedControl(m_dockControls);
        m_routingControl->setObjectName(QStringLiteral("sheetRoutingControl"));
        m_routingControl->addOption(QStringLiteral("规则"));
        m_routingControl->addOption(QStringLiteral("全局"));
        m_routingControl->addOption(QStringLiteral("直连"));
        m_routingControl->setCompact(true);
        m_routingControl->setCurrentIndex(0);
        m_routingControl->setToolTip(
            QStringLiteral("路由模式：规则分流 / 全局代理 / 全局直连"));
        connect(m_routingControl, &M3::SegmentedControl::currentChanged, this,
                [this](int mode) { emit routingModeChangeRequested(mode); });

        controlsLayout->addWidget(m_captureModeButton, 0, Qt::AlignVCenter);
        controlsLayout->addWidget(m_routingControl, 0, Qt::AlignVCenter);
    }

    // ---- Dock: compact speed ----
    m_speedBlock = new QWidget(dock);
    m_speedBlock->setObjectName(QStringLiteral("summarySpeedBlock"));
    m_speedBlock->setAttribute(Qt::WA_TranslucentBackground, true);
    m_speedBlock->setMinimumWidth(110);
    m_speedBlock->setFixedHeight(34);
    m_speedBlock->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    {
        auto *speedLayout = new QVBoxLayout(m_speedBlock);
        speedLayout->setContentsMargins(0, 0, 0, 0);
        speedLayout->setSpacing(2);

        m_speed = new M3::ElidedLabel(QStringLiteral("—"), m_speedBlock);
        m_speed->setObjectName(QStringLiteral("sheetSpeed"));
        m_speed->setFont(monoDataFont(10));
        m_speed->setWordWrap(false);
        m_speed->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Preferred);
        m_speed->setAlignment(Qt::AlignLeft | Qt::AlignVCenter);
        m_speed->setToolTip(QStringLiteral("—"));

        m_sparkline = new SpeedSparkline(m_speedBlock);
        m_sparkline->setObjectName(QStringLiteral("speedSparkline"));
        m_sparkline->setFixedHeight(16);
        m_sparkline->setMinimumWidth(110);
        m_sparkline->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
        m_sparkline->setDualSeries(true);
        m_sparkline->setAccentColor(Theme::palette().primary);

        speedLayout->addWidget(m_speed);
        speedLayout->addWidget(m_sparkline);
    }

    // ---- Dock: connect + expand ----
    m_actionHost = new QWidget(dock);
    m_actionHost->setObjectName(QStringLiteral("sheetActions"));
    m_actionHost->setAttribute(Qt::WA_StyledBackground, true);
    m_actionHost->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Preferred);
    m_actionHost->installEventFilter(this);
    {
        auto *actionLayout = new QHBoxLayout(m_actionHost);
        actionLayout->setContentsMargins(0, 0, 0, 0);
        actionLayout->setSpacing(8);
        actionLayout->setAlignment(Qt::AlignVCenter);

        m_expandButton = new M3::PillButton(QString(), m_actionHost);
        m_expandButton->setObjectName(QStringLiteral("sheetExpandButton"));
        m_expandButton->setButtonSize(M3::ButtonSize::Small);
        m_expandButton->setVariant(M3::ButtonVariant::Text);
        m_expandButton->setIconOnly(true);
        m_expandButton->setLeadingIcon(QStringLiteral(":/icons/chevron-up.svg"), 16);
        m_expandButton->setFixedSize(32, 32);
        m_expandButton->setToolTip(QStringLiteral("展开详情"));
        connect(m_expandButton, &QPushButton::clicked, this, [this] {
            if (m_snap == Snap::Collapsed) {
                if (m_stack && m_stack->count() > 0)
                    setContentIndex(0);
                setSnap(Snap::Half, true);
            } else {
                setSnap(Snap::Collapsed, true);
            }
        });
        actionLayout->addWidget(m_expandButton, 0, Qt::AlignVCenter);
    }

    auto *dockLayout = new QHBoxLayout(dock);
    dockLayout->setContentsMargins(12, 0, 10, 0);
    dockLayout->setSpacing(10);
    dockLayout->addWidget(m_nodeBlock, 2, Qt::AlignVCenter);
    dockLayout->addWidget(new HairlineSeparator(dock), 0, Qt::AlignVCenter);
    dockLayout->addWidget(m_dockControls, 0, Qt::AlignVCenter);
    dockLayout->addWidget(new HairlineSeparator(dock), 0, Qt::AlignVCenter);
    dockLayout->addWidget(m_speedBlock, 1, Qt::AlignVCenter);
    dockLayout->addWidget(m_actionHost, 0, Qt::AlignVCenter);

    // ---- Inspector ----
    auto *inspectorLayout = new QVBoxLayout(inspector);
    inspectorLayout->setContentsMargins(14, 12, 14, 12);
    inspectorLayout->setSpacing(10);

    m_header = new QWidget(inspector);
    m_header->setObjectName(QStringLiteral("sheetHeader"));
    m_header->setAttribute(Qt::WA_TranslucentBackground, true);
    auto *headerLayout = new QVBoxLayout(m_header);
    headerLayout->setContentsMargins(0, 0, 0, 0);
    headerLayout->setSpacing(0);

    m_ipBar = new QWidget(m_header);
    m_ipBar->setObjectName(QStringLiteral("ipBar"));
    m_ipBar->setAttribute(Qt::WA_TranslucentBackground, true);
    m_ipBar->setCursor(Qt::PointingHandCursor);
    m_ipBar->setToolTip(QStringLiteral("点击查看 IP 详情"));
    m_ipBar->installEventFilter(this);
    {
        auto *ipBarLayout = new QVBoxLayout(m_ipBar);
        ipBarLayout->setContentsMargins(0, 0, 0, 0);
        ipBarLayout->setSpacing(8);

        auto *row1 = new QHBoxLayout;
        row1->setContentsMargins(0, 0, 0, 0);
        row1->setSpacing(10);

        m_ipBarRegion = new NodeBadge(m_ipBar);
        m_ipBarRegion->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
        row1->addWidget(m_ipBarRegion, 0, Qt::AlignVCenter);

        auto *textColumn = new QVBoxLayout;
        textColumn->setContentsMargins(0, 0, 0, 0);
        textColumn->setSpacing(3);

        auto *nodeLabel = new M3::ElidedLabel(QStringLiteral("未选择节点"), m_ipBar);
        m_ipBarNode = nodeLabel;
        m_ipBarNode->setObjectName(QStringLiteral("ipBarNode"));
        m_ipBarNode->setAlignment(Qt::AlignLeft | Qt::AlignVCenter);
        m_ipBarNode->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
        m_ipBarNode->setAttribute(Qt::WA_TransparentForMouseEvents, true);
        QFont nodeFont = m_ipBarNode->font();
        nodeFont.setPixelSize(16);
        nodeFont.setWeight(QFont::DemiBold);
        m_ipBarNode->setFont(nodeFont);

        auto *metaRow = new QHBoxLayout;
        metaRow->setContentsMargins(0, 0, 0, 0);
        metaRow->setSpacing(5);

        m_ipBarProtocol = new M3::Badge(QString(), M3::Badge::Tone::Primary, m_ipBar);
        m_ipBarProtocol->setObjectName(QStringLiteral("ipBarProtocol"));
        m_ipBarProtocol->setSizePolicy(QSizePolicy::Maximum, QSizePolicy::Fixed);
        m_ipBarProtocol->setAttribute(Qt::WA_TransparentForMouseEvents, true);
        m_ipBarProtocol->setVisible(false);

        auto makeSeparator = [this] {
            auto *separator = new QLabel(QStringLiteral("·"), m_ipBar);
            separator->setObjectName(QStringLiteral("ipBarSeparator"));
            separator->setAttribute(Qt::WA_TransparentForMouseEvents, true);
            separator->setSizePolicy(QSizePolicy::Maximum, QSizePolicy::Preferred);
            return separator;
        };

        m_ipBarProtocolSeparator = makeSeparator();
        m_ipBarProtocolSeparator->setVisible(false);

        m_ipBarTransport = new QLabel(QStringLiteral("—"), m_ipBar);
        m_ipBarTransport->setObjectName(QStringLiteral("ipBarTransport"));
        m_ipBarTransport->setSizePolicy(QSizePolicy::Maximum, QSizePolicy::Preferred);
        m_ipBarTransport->setAttribute(Qt::WA_TransparentForMouseEvents, true);

        m_ipBarSecurity = new QLabel(QStringLiteral("—"), m_ipBar);
        m_ipBarSecurity->setObjectName(QStringLiteral("ipBarSecurity"));
        m_ipBarSecurity->setSizePolicy(QSizePolicy::Maximum, QSizePolicy::Preferred);
        m_ipBarSecurity->setAttribute(Qt::WA_TransparentForMouseEvents, true);

        m_ipBarLatency = new QLabel(QStringLiteral("—"), m_ipBar);
        m_ipBarLatency->setObjectName(QStringLiteral("ipBarLatency"));
        m_ipBarLatency->setFont(monoDataFont(11));
        m_ipBarLatency->setAlignment(Qt::AlignCenter);
        m_ipBarLatency->setSizePolicy(QSizePolicy::Maximum, QSizePolicy::Preferred);
        m_ipBarLatency->setProperty("available", false);
        m_ipBarLatency->setAttribute(Qt::WA_TransparentForMouseEvents, true);
        m_ipBarLatency->setToolTip(QStringLiteral("尚未测速"));

        metaRow->addWidget(m_ipBarProtocol, 0, Qt::AlignVCenter);
        metaRow->addWidget(m_ipBarProtocolSeparator, 0, Qt::AlignVCenter);
        metaRow->addWidget(m_ipBarTransport, 0, Qt::AlignVCenter);
        metaRow->addWidget(makeSeparator(), 0, Qt::AlignVCenter);
        metaRow->addWidget(m_ipBarSecurity, 0, Qt::AlignVCenter);
        metaRow->addWidget(makeSeparator(), 0, Qt::AlignVCenter);
        metaRow->addWidget(m_ipBarLatency, 0, Qt::AlignVCenter);
        metaRow->addStretch(1);

        textColumn->addWidget(m_ipBarNode);
        textColumn->addLayout(metaRow);
        row1->addLayout(textColumn, 1);

        m_collapseButton = makeIconButton(QStringLiteral("sheetCollapseButton"),
                                          QStringLiteral(":/icons/close.svg"),
                                          QStringLiteral("收起详情"), m_ipBar, 30, 14);
        m_collapseButton->setVisible(false);
        connect(m_collapseButton, &QPushButton::clicked, this,
                [this] { setSnap(Snap::Collapsed, true); });
        row1->addWidget(m_collapseButton, 0, Qt::AlignTop);

        auto *row2 = new QHBoxLayout;
        row2->setContentsMargins(0, 0, 0, 0);
        row2->setSpacing(6);

        m_statusHost = new QWidget(m_ipBar);
        m_statusHost->setObjectName(QStringLiteral("statusHost"));
        m_statusHost->setAttribute(Qt::WA_TranslucentBackground, true);
    m_statusHost->setAttribute(Qt::WA_TransparentForMouseEvents, true);
        m_statusHost->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Preferred);
        auto *statusLayout = new QHBoxLayout(m_statusHost);
        statusLayout->setContentsMargins(0, 0, 0, 0);
        statusLayout->setSpacing(6);
        statusLayout->setAlignment(Qt::AlignLeft | Qt::AlignVCenter);
        row2->addWidget(m_statusHost, 0, Qt::AlignVCenter);
        row2->addStretch(1);

        m_ipBarTestButton = makeIconButton(QStringLiteral("ipBarTestButton"),
                                           QStringLiteral(":/icons/signal.svg"),
                                           QStringLiteral("测速当前节点"), m_ipBar, 34, 16);
        m_ipBarTestButton->setVariant(M3::ButtonVariant::Tonal);
        connect(m_ipBarTestButton, &QPushButton::clicked, this,
                &BottomSheet::ipBarLatencyTestRequested);
        row2->addWidget(m_ipBarTestButton, 0, Qt::AlignVCenter);

        m_ipBarSwitchButton = makeIconButton(QStringLiteral("ipBarSwitchButton"),
                                             QStringLiteral(":/icons/layers.svg"),
                                             QStringLiteral("打开节点页切换节点"),
                                             m_ipBar, 34, 16);
        m_ipBarSwitchButton->setVariant(M3::ButtonVariant::Text);
        connect(m_ipBarSwitchButton, &QPushButton::clicked, this,
                &BottomSheet::switchNodeRequested);
        row2->addWidget(m_ipBarSwitchButton, 0, Qt::AlignVCenter);

        m_ipDetailButton = new M3::PillButton(QStringLiteral("IP 详情"), m_ipBar);
        m_ipDetailButton->setObjectName(QStringLiteral("ipDetailButton"));
        m_ipDetailButton->setButtonSize(M3::ButtonSize::Small);
        m_ipDetailButton->setVariant(M3::ButtonVariant::Text);
        connect(m_ipDetailButton, &QPushButton::clicked, this, &BottomSheet::ipBarClicked);
        row2->addWidget(m_ipDetailButton, 0, Qt::AlignVCenter);

        ipBarLayout->addLayout(row1);
        ipBarLayout->addLayout(row2);
    }
    headerLayout->addWidget(m_ipBar);
    inspectorLayout->addWidget(m_header);

    m_stack = new QStackedWidget(inspector);
    m_stack->setObjectName(QStringLiteral("sheetStack"));
    m_stack->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    m_stack->setAutoFillBackground(false);
    inspectorLayout->addWidget(m_stack, 1);

    // Hidden compatibility labels retained for callers and UI tests that
    // continue to read these values directly.
    m_connectionIp = new QLabel(QStringLiteral("—"), this);
    m_connectionIp->setObjectName(QStringLiteral("connectionIp"));
    m_connectionIp->setFont(monoDataFont(11));
    m_connectionIp->setVisible(false);
    m_connectionLatency = new QLabel(QStringLiteral("—"), this);
    m_connectionLatency->setObjectName(QStringLiteral("connectionLatency"));
    m_connectionLatency->setVisible(false);
}

QWidget *BottomSheet::createOverviewPage()
{
    if (m_overviewPage != nullptr)
        return m_overviewPage;

    auto *scroll = new QScrollArea(this);
    scroll->setObjectName(QStringLiteral("inspectorScroll"));
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setWidgetResizable(true);
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    scroll->setVerticalScrollBarPolicy(Qt::ScrollBarAsNeeded);
    scroll->setAttribute(Qt::WA_TranslucentBackground, true);
    scroll->setAutoFillBackground(false);
    scroll->viewport()->setAutoFillBackground(false);
    scroll->viewport()->setAttribute(Qt::WA_TranslucentBackground, true);

    auto *content = new QWidget(scroll);
    content->setObjectName(QStringLiteral("inspectorContent"));
    content->setAttribute(Qt::WA_TranslucentBackground, true);
    content->setAutoFillBackground(false);
    auto *layout = new QVBoxLayout(content);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(10);

    auto *profileName = new QLabel(QStringLiteral("未选择节点"), content);
    profileName->setObjectName(QStringLiteral("profileName"));
    profileName->setVisible(false);
    layout->addWidget(profileName);

    // ---- Node link and security parameters ----
    auto *linkCard = makeCardShell(QStringLiteral("infoCardLink"),
                                   QStringLiteral("节点链路与安全参数"), content);
    auto *linkLayout = qobject_cast<QVBoxLayout *>(linkCard->layout());
    auto *linkGrid = new QGridLayout;
    linkGrid->setContentsMargins(0, 0, 0, 0);
    linkGrid->setHorizontalSpacing(10);
    linkGrid->setVerticalSpacing(5);
    linkGrid->setColumnMinimumWidth(0, 66);
    linkGrid->setColumnStretch(1, 1);

    auto addLinkRow = [linkCard, linkGrid](int row, const QString &caption, QWidget *value) {
        linkGrid->addWidget(makeFieldCaption(caption, linkCard, 66), row, 0,
                            Qt::AlignLeft | Qt::AlignVCenter);
        linkGrid->addWidget(value, row, 1);
    };

    m_cardLinkServer = makeFieldValue(QStringLiteral("cardLinkServer"), linkCard);
    m_cardLinkServer->setWordWrap(true);
    m_cardLinkServer->setCursor(Qt::PointingHandCursor);
    m_cardLinkServer->setToolTip(QStringLiteral("点击复制服务器地址"));
    m_cardLinkServer->installEventFilter(this);
    auto *serverBox = new QWidget(linkCard);
    serverBox->setAttribute(Qt::WA_TranslucentBackground, true);
    auto *serverRow = new QHBoxLayout(serverBox);
    serverRow->setContentsMargins(0, 0, 0, 0);
    serverRow->setSpacing(4);
    serverRow->addWidget(m_cardLinkServer, 1);
    auto *copyServer = makeIconButton(QStringLiteral("cardCopyServer"),
                                      QStringLiteral(":/icons/copy.svg"),
                                      QStringLiteral("复制服务器地址"), serverBox, 28);
    connect(copyServer, &QPushButton::clicked, this, &BottomSheet::copyServerAddress);
    serverRow->addWidget(copyServer, 0, Qt::AlignCenter);
    addLinkRow(0, QStringLiteral("服务器"), serverBox);

    m_cardLinkPort = makeFieldValue(QStringLiteral("cardLinkPort"), linkCard);
    m_cardLinkPort->setFont(monoDataFont(11));
    addLinkRow(1, QStringLiteral("端口"), m_cardLinkPort);

    m_cardLinkFlow = makeFieldValue(QStringLiteral("cardLinkFlow"), linkCard);
    addLinkRow(2, QStringLiteral("流控"), m_cardLinkFlow);

    m_cardLinkFingerprint = makeFieldValue(QStringLiteral("cardLinkFingerprint"), linkCard);
    m_cardLinkFingerprint->setWordWrap(true);
    addLinkRow(3, QStringLiteral("指纹"), m_cardLinkFingerprint);

    m_cardLinkSni = makeFieldValue(QStringLiteral("cardLinkSni"), linkCard);
    m_cardLinkSni->setWordWrap(true);
    addLinkRow(4, QStringLiteral("SNI"), m_cardLinkSni);

    m_cardLinkPath = makeFieldValue(QStringLiteral("cardLinkPath"), linkCard);
    m_cardLinkPath->setWordWrap(true);
    addLinkRow(5, QStringLiteral("传输路径"), m_cardLinkPath);

    m_cardLinkHost = makeFieldValue(QStringLiteral("cardLinkHost"), linkCard);
    m_cardLinkHost->setWordWrap(true);
    addLinkRow(6, QStringLiteral("Host"), m_cardLinkHost);

    m_cardLinkMux = makeFieldValue(QStringLiteral("cardLinkMux"), linkCard);
    addLinkRow(7, QStringLiteral("Mux"), m_cardLinkMux);

    m_cardLinkTls = makeFieldValue(QStringLiteral("cardLinkTls"), linkCard);
    m_cardLinkTls->setWordWrap(true);
    addLinkRow(8, QStringLiteral("安全策略"), m_cardLinkTls);
    linkLayout->addLayout(linkGrid);

    // ---- Exit network and routing ----
    m_summaryStatus = new QLabel(QStringLiteral("未连接"), content);
    m_summaryStatus->setObjectName(QStringLiteral("summaryStatus"));
    m_summaryStatus->setProperty("connected", false);
    m_summaryStatus->setAlignment(Qt::AlignCenter);
    m_summaryStatus->setSizePolicy(QSizePolicy::Maximum, QSizePolicy::Fixed);
    m_summaryStatus->setVisible(false);

    auto *routingCard = makeCardShell(QStringLiteral("infoCardRouting"),
                                      QStringLiteral("出口网络与路由"), content);
    auto *routingLayout = qobject_cast<QVBoxLayout *>(routingCard->layout());
    auto *routingGrid = new QGridLayout;
    routingGrid->setContentsMargins(0, 0, 0, 0);
    routingGrid->setHorizontalSpacing(10);
    routingGrid->setVerticalSpacing(6);
    routingGrid->setColumnMinimumWidth(0, 66);
    routingGrid->setColumnStretch(1, 1);

    auto addRoutingRow = [routingCard, routingGrid](int row, const QString &caption,
                                                    QWidget *value) {
        routingGrid->addWidget(makeFieldCaption(caption, routingCard, 66), row, 0,
                               Qt::AlignLeft | Qt::AlignVCenter);
        routingGrid->addWidget(value, row, 1);
    };

    auto *exitBox = new QWidget(routingCard);
    exitBox->setAttribute(Qt::WA_TranslucentBackground, true);
    auto *exitRow = new QHBoxLayout(exitBox);
    exitRow->setContentsMargins(0, 0, 0, 0);
    exitRow->setSpacing(4);
    m_cardExitIp = makeFieldValue(QStringLiteral("cardExitIp"), exitBox);
    m_cardExitIp->setFont(monoDataFont(12));
    m_cardExitIp->setWordWrap(true);
    m_cardExitIp->setToolTip(QStringLiteral("本地直连"));
    exitRow->addWidget(m_cardExitIp, 1);
    auto *refreshExit = makeIconButton(QStringLiteral("cardExitRefresh"),
                                       QStringLiteral(":/icons/refresh.svg"),
                                       QStringLiteral("重新探测出口 IP"), exitBox, 28);
    connect(refreshExit, &QPushButton::clicked, this,
            &BottomSheet::exitIpRefreshRequested);
    exitRow->addWidget(refreshExit, 0, Qt::AlignCenter);
    addRoutingRow(0, QStringLiteral("出口 IP"), exitBox);

    auto *locationBox = new QWidget(routingCard);
    locationBox->setAttribute(Qt::WA_TranslucentBackground, true);
    auto *locationColumn = new QVBoxLayout(locationBox);
    locationColumn->setContentsMargins(0, 0, 0, 0);
    locationColumn->setSpacing(1);
    m_cardExitLocation = makeFieldValue(QStringLiteral("cardExitLocation"), locationBox);
    m_cardExitLocation->setWordWrap(true);
    m_cardExitMethod = new QLabel(QStringLiteral("定位：—"), locationBox);
    m_cardExitMethod->setObjectName(QStringLiteral("cardExitMethod"));
    m_cardExitMethod->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
    m_cardExitMethod->setSizePolicy(QSizePolicy::Maximum, QSizePolicy::Preferred);
    locationColumn->addWidget(m_cardExitLocation);
    locationColumn->addWidget(m_cardExitMethod);
    addRoutingRow(1, QStringLiteral("归属地"), locationBox);

    m_summaryRouting = new QLabel(QStringLiteral("规则分流"), routingCard);
    m_summaryRouting->setObjectName(QStringLiteral("summaryRouting"));
    m_summaryRouting->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
    m_summaryRouting->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
    addRoutingRow(2, QStringLiteral("路由模式"), m_summaryRouting);
    routingLayout->addLayout(routingGrid);

    // ---- Live speed and traffic ----
    auto *speedCard = makeCardShell(QStringLiteral("infoCardSpeed"),
                                    QStringLiteral("实时速率与流量监控"), content);
    auto *speedLayout = qobject_cast<QVBoxLayout *>(speedCard->layout());
    auto *speedGrid = new QGridLayout;
    speedGrid->setContentsMargins(0, 0, 0, 0);
    speedGrid->setHorizontalSpacing(12);
    speedGrid->setVerticalSpacing(8);
    speedGrid->setColumnStretch(0, 1);
    speedGrid->setColumnStretch(1, 1);

    auto makeSpeedTile = [speedCard](const QString &caption, const QString &valueObjectName,
                                     QLabel **valueOut) {
        auto *tile = new QWidget(speedCard);
        tile->setAttribute(Qt::WA_TranslucentBackground, true);
        auto *tileLayout = new QVBoxLayout(tile);
        tileLayout->setContentsMargins(0, 0, 0, 0);
        tileLayout->setSpacing(1);

        auto *captionLabel = new QLabel(caption, tile);
        captionLabel->setObjectName(QStringLiteral("cardSpeedCaption"));
        captionLabel->setWordWrap(false);
        auto *valueLabel = new QLabel(QStringLiteral("—"), tile);
        valueLabel->setObjectName(valueObjectName);
        valueLabel->setWordWrap(false);
        valueLabel->setTextInteractionFlags(Qt::TextSelectableByMouse);
        const QFont mono = monoDataFont(13);
        valueLabel->setFont(mono);
        const int minimumWidth =
            QFontMetrics(mono).horizontalAdvance(QStringLiteral("2.00 MB/s")) + 4;
        valueLabel->setMinimumWidth(minimumWidth);
        valueLabel->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
        valueLabel->setToolTip(QStringLiteral("—"));

        tileLayout->addWidget(captionLabel);
        tileLayout->addWidget(valueLabel);
        *valueOut = valueLabel;
        return tile;
    };

    speedGrid->addWidget(makeSpeedTile(QStringLiteral("↓ 下行速率"),
                                       QStringLiteral("cardSpeedDown"),
                                       &m_cardSpeedDown), 0, 0);
    speedGrid->addWidget(makeSpeedTile(QStringLiteral("↑ 上行速率"),
                                       QStringLiteral("cardSpeedUp"),
                                       &m_cardSpeedUp), 0, 1);
    speedGrid->addWidget(makeSpeedTile(QStringLiteral("本轮峰值"),
                                       QStringLiteral("cardSpeedPeak"),
                                       &m_cardSpeedPeak), 1, 0);
    speedGrid->addWidget(makeSpeedTile(QStringLiteral("累计流量"),
                                       QStringLiteral("cardSpeedTotal"),
                                       &m_cardSpeedTotal), 1, 1);
    speedLayout->addLayout(speedGrid);

    m_cardSpeedSparkline = new SpeedSparkline(speedCard);
    m_cardSpeedSparkline->setObjectName(QStringLiteral("cardSpeedSparkline"));
    m_cardSpeedSparkline->setMinimumHeight(48);
    m_cardSpeedSparkline->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    m_cardSpeedSparkline->setDualSeries(true);
    m_cardSpeedSparkline->setGridVisible(true);
    m_cardSpeedSparkline->setSampleCapacity(60);
    m_cardSpeedSparkline->setAccentColor(Theme::palette().primary);
    speedLayout->addWidget(m_cardSpeedSparkline, 1);

    // ---- Local inbound and runtime diagnostics ----
    m_cardListenScope = new QLabel(QStringLiteral("仅本机"), content);
    m_cardListenScope->setObjectName(QStringLiteral("cardListenScope"));
    m_cardListenScope->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
    m_cardListenScope->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
    auto *localCard = makeCardShell(QStringLiteral("infoCardLocal"),
                                    QStringLiteral("本地入站与运行诊断"), content);
    auto *localLayout = qobject_cast<QVBoxLayout *>(localCard->layout());
    auto *localGrid = new QGridLayout;
    localGrid->setContentsMargins(0, 0, 0, 0);
    localGrid->setHorizontalSpacing(8);
    localGrid->setVerticalSpacing(6);
    localGrid->setColumnMinimumWidth(0, 54);
    localGrid->setColumnStretch(1, 1);

    m_cardSocks = new QLabel(QStringLiteral("127.0.0.1:10808"), localCard);
    m_cardSocks->setObjectName(QStringLiteral("cardInboundSocks"));
    m_cardSocks->setFont(monoDataFont(10));
    m_cardSocks->setTextInteractionFlags(Qt::TextSelectableByMouse);
    m_cardSocks->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
    m_cardSocks->setToolTip(m_cardSocks->text());
    auto *copySocks = makeIconButton(QStringLiteral("cardCopySocks"),
                                     QStringLiteral(":/icons/copy.svg"),
                                     QStringLiteral("复制 SOCKS5 地址"), localCard, 28);
    connect(copySocks, &QPushButton::clicked, this, [this] {
        const QString endpoint = m_cardSocks ? m_cardSocks->text().trimmed() : QString();
        if (endpoint.isEmpty() || endpoint == QStringLiteral("—"))
            return;
        QGuiApplication::clipboard()->setText(endpoint);
        emit copied(QStringLiteral("SOCKS5 地址"));
    });
    auto *socksBox = new QWidget(localCard);
    socksBox->setAttribute(Qt::WA_TranslucentBackground, true);
    auto *socksRow = new QHBoxLayout(socksBox);
    socksRow->setContentsMargins(0, 0, 0, 0);
    socksRow->setSpacing(4);
    socksRow->addWidget(m_cardSocks, 1);
    socksRow->addWidget(copySocks, 0, Qt::AlignCenter);
    localGrid->addWidget(makeFieldCaption(QStringLiteral("SOCKS5"), localCard, 54), 0, 0,
                         Qt::AlignLeft | Qt::AlignVCenter);
    localGrid->addWidget(socksBox, 0, 1);

    m_cardHttp = new QLabel(QStringLiteral("127.0.0.1:10809"), localCard);
    m_cardHttp->setObjectName(QStringLiteral("cardInboundHttp"));
    m_cardHttp->setFont(monoDataFont(10));
    m_cardHttp->setTextInteractionFlags(Qt::TextSelectableByMouse);
    m_cardHttp->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
    m_cardHttp->setToolTip(m_cardHttp->text());
    auto *copyHttp = makeIconButton(QStringLiteral("cardCopyHttp"),
                                    QStringLiteral(":/icons/copy.svg"),
                                    QStringLiteral("复制 HTTP 地址"), localCard, 28);
    connect(copyHttp, &QPushButton::clicked, this, [this] {
        const QString endpoint = m_cardHttp ? m_cardHttp->text().trimmed() : QString();
        if (endpoint.isEmpty() || endpoint == QStringLiteral("—"))
            return;
        QGuiApplication::clipboard()->setText(endpoint);
        emit copied(QStringLiteral("HTTP 地址"));
    });
    auto *httpBox = new QWidget(localCard);
    httpBox->setAttribute(Qt::WA_TranslucentBackground, true);
    auto *httpRow = new QHBoxLayout(httpBox);
    httpRow->setContentsMargins(0, 0, 0, 0);
    httpRow->setSpacing(4);
    httpRow->addWidget(m_cardHttp, 1);
    httpRow->addWidget(copyHttp, 0, Qt::AlignCenter);
    localGrid->addWidget(makeFieldCaption(QStringLiteral("HTTP"), localCard, 54), 1, 0,
                         Qt::AlignLeft | Qt::AlignVCenter);
    localGrid->addWidget(httpBox, 1, 1);
    localGrid->addWidget(makeFieldCaption(QStringLiteral("监听范围"), localCard, 54), 2, 0,
                         Qt::AlignLeft | Qt::AlignVCenter);
    localGrid->addWidget(m_cardListenScope, 2, 1);
    localLayout->addLayout(localGrid);

    auto *coreColumn = new QVBoxLayout;
    coreColumn->setContentsMargins(0, 0, 0, 0);
    coreColumn->setSpacing(2);
    m_cardCore = new QLabel(QStringLiteral("未检测到内核"), localCard);
    m_cardCore->setObjectName(QStringLiteral("cardCorePath"));
    m_cardCore->setFont(monoDataFont(11));
    m_cardCore->setWordWrap(false);
    m_cardCore->setTextInteractionFlags(Qt::TextSelectableByMouse);
    m_cardCore->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
    m_cardCoreRuntime = new QLabel(QStringLiteral("PID — · —"), localCard);
    m_cardCoreRuntime->setObjectName(QStringLiteral("cardCoreRuntime"));
    m_cardCoreRuntime->setFont(monoDataFont(10));
    m_cardCoreRuntime->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
    coreColumn->addWidget(m_cardCore);
    coreColumn->addWidget(m_cardCoreRuntime);
    localLayout->addLayout(coreColumn);

    m_runtimeHost = new QWidget(localCard);
    m_runtimeHost->setObjectName(QStringLiteral("runtimeHost"));
    m_runtimeHost->setAttribute(Qt::WA_TranslucentBackground, true);
    m_runtimeHost->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
    auto *runtimeLayout = new QHBoxLayout(m_runtimeHost);
    runtimeLayout->setContentsMargins(0, 0, 0, 0);
    runtimeLayout->setSpacing(10);
    runtimeLayout->setAlignment(Qt::AlignLeft | Qt::AlignVCenter);
    localLayout->addWidget(m_runtimeHost);

    auto *actionRow = new QHBoxLayout;
    actionRow->setContentsMargins(0, 0, 0, 0);
    actionRow->setSpacing(8);
    auto *copyEnv = new M3::PillButton(QStringLiteral("复制终端代理命令"), localCard);
    copyEnv->setObjectName(QStringLiteral("cardCopyTerminalProxy"));
    copyEnv->setButtonSize(M3::ButtonSize::Small);
    copyEnv->setVariant(M3::ButtonVariant::Outlined);
    copyEnv->setLeadingIcon(QStringLiteral(":/icons/terminal.svg"), 14);
    connect(copyEnv, &QPushButton::clicked, this, [this] {
        QGuiApplication::clipboard()->setText(m_terminalProxyCommand);
        emit copied(QStringLiteral("终端代理命令"));
    });
    auto *viewConfig = new M3::PillButton(QStringLiteral("查看配置"), localCard);
    viewConfig->setObjectName(QStringLiteral("cardViewConfig"));
    viewConfig->setButtonSize(M3::ButtonSize::Small);
    viewConfig->setVariant(M3::ButtonVariant::Text);
    viewConfig->setLeadingIcon(QStringLiteral(":/icons/database.svg"), 14);
    connect(viewConfig, &QPushButton::clicked, this, &BottomSheet::configPreviewRequested);
    actionRow->addWidget(copyEnv, 0, Qt::AlignVCenter);
    actionRow->addWidget(viewConfig, 0, Qt::AlignVCenter);
    actionRow->addStretch(1);
    localLayout->addLayout(actionRow);

    layout->addWidget(linkCard);
    layout->addWidget(routingCard);
    layout->addWidget(speedCard);
    layout->addWidget(localCard);
    layout->addStretch(1);

    scroll->setWidget(content);
    scroll->setVisible(false);
    m_overviewPage = scroll;
    return scroll;
}

void BottomSheet::setContentWidget(QWidget *widget)
{
    if (widget == nullptr || m_stack == nullptr)
        return;
    m_stack->addWidget(widget);
}

void BottomSheet::setContentIndex(int index)
{
    if (m_stack == nullptr || index < 0 || index >= m_stack->count())
        return;
    m_stack->setCurrentIndex(index);
}

int BottomSheet::contentCount() const
{
    return m_stack ? m_stack->count() : 0;
}

void BottomSheet::setSummaryText(const QString &text)
{
    if (m_summary == nullptr)
        return;
    m_summary->setText(text);
    m_summary->setToolTip(text);
}

void BottomSheet::setSummaryDetail(const QString &text)
{
    if (m_summaryMeta == nullptr)
        return;
    const QString shown = text.trimmed().isEmpty() ? QStringLiteral("—") : text;
    m_summaryMeta->setText(shown);
    m_summaryMeta->setToolTip(shown);
}

void BottomSheet::setProtocolText(const QString &protocol)
{
    if (m_protocol == nullptr)
        return;
    const QString shown = protocol.trimmed();
    m_protocol->setText(shown);
    m_protocol->setToolTip(shown);
    m_protocol->setVisible(!shown.isEmpty());
}

void BottomSheet::setSummaryRegion(const QString &regionCode)
{
    if (m_summaryFlag) {
        const QString flag = countryFlag(regionCode);
        m_summaryFlag->setText(flag);
        m_summaryFlag->setVisible(!flag.isEmpty());
    }
    if (m_ipBarRegion)
        m_ipBarRegion->setRegion(regionCode);
}

void BottomSheet::setSummaryExitInfo(const QString &ipOrEndpoint, const QString &routingMode,
                                     bool connected)
{
    if (m_connectionIp) {
        const QString shown = orDash(ipOrEndpoint);
        m_connectionIp->setText(shown);
        m_connectionIp->setToolTip(shown);
    }
    if (m_summaryStatus) {
        m_summaryStatus->setText(connected ? QStringLiteral("已连接")
                                           : QStringLiteral("未连接"));
        if (m_summaryStatus->property("connected").toBool() != connected) {
            m_summaryStatus->setProperty("connected", connected);
            m_summaryStatus->style()->unpolish(m_summaryStatus);
            m_summaryStatus->style()->polish(m_summaryStatus);
            m_summaryStatus->update();
        }
    }
    if (m_summaryRouting) {
        m_summaryRouting->setText(routingMode.trimmed().isEmpty()
                                      ? QStringLiteral("规则分流")
                                      : routingMode.trimmed());
    }
}

void BottomSheet::setConnectionInfo(const QString &ip, const QString &regionCode)
{
    const QString trimmed = ip.trimmed();
    if (m_connectionIp) {
        m_connectionIp->setText(trimmed.isEmpty() ? QStringLiteral("—") : trimmed);
        m_connectionIp->setToolTip(trimmed.isEmpty()
                                       ? QStringLiteral("尚未获得连接 IP")
                                       : QStringLiteral("当前连接使用的 IP：%1").arg(trimmed));
    }
    setSummaryRegion(regionCode);
}

void BottomSheet::clearConnectionInfo()
{
    if (m_connectionIp) {
        m_connectionIp->setText(QStringLiteral("—"));
        m_connectionIp->setToolTip(QStringLiteral("未连接"));
    }
    if (m_summaryStatus) {
        m_summaryStatus->setText(QStringLiteral("未连接"));
        if (m_summaryStatus->property("connected").toBool()) {
            m_summaryStatus->setProperty("connected", false);
            m_summaryStatus->style()->unpolish(m_summaryStatus);
            m_summaryStatus->style()->polish(m_summaryStatus);
            m_summaryStatus->update();
        }
    }
    if (m_connectionLatency) {
        m_connectionLatency->setText(QStringLiteral("—"));
        m_connectionLatency->setVisible(false);
    }
    if (m_ipBarRegion)
        m_ipBarRegion->setRegion(QString());
    if (m_ipBarLatency) {
        m_ipBarLatency->setText(QStringLiteral("—"));
        m_ipBarLatency->setProperty("available", false);
        m_ipBarLatency->style()->unpolish(m_ipBarLatency);
        m_ipBarLatency->style()->polish(m_ipBarLatency);
        m_ipBarLatency->update();
    }
    if (m_cardExitIp) {
        m_cardExitIp->setText(QStringLiteral("本地直连"));
        m_cardExitIp->setToolTip(QStringLiteral("本地直连"));
    }
    if (m_cardExitLocation) {
        m_cardExitLocation->setText(QStringLiteral("—"));
        m_cardExitLocation->setToolTip(QStringLiteral("—"));
    }
}

void BottomSheet::setLatencyText(const QString &text)
{
    const QString trimmed = text.trimmed();
    const QString shown = trimmed.isEmpty() ? QStringLiteral("—") : trimmed;
    if (m_connectionLatency) {
        m_connectionLatency->setText(shown);
        m_connectionLatency->setToolTip(shown);
    }
    if (m_ipBarLatency) {
        const bool available = shown != QStringLiteral("—");
        m_ipBarLatency->setText(shown);
        m_ipBarLatency->setToolTip(available ? QStringLiteral("当前延迟：%1").arg(shown)
                                             : QStringLiteral("尚未测速"));
        if (m_ipBarLatency->property("available").toBool() != available) {
            m_ipBarLatency->setProperty("available", available);
            m_ipBarLatency->style()->unpolish(m_ipBarLatency);
            m_ipBarLatency->style()->polish(m_ipBarLatency);
            m_ipBarLatency->update();
        }
    }
    if (m_detailLatency) {
        m_detailLatency->setText(shown);
        m_detailLatency->setToolTip(shown);
    }
}

void BottomSheet::setIpBarData(const QString &regionCode, const QString &ip,
                               const QString &location, const QString &latency)
{
    setSummaryRegion(regionCode);
    setLatencyText(latency);
    setExitInfo(ip, location,
                m_cardExitMethod ? m_cardExitMethod->text() : QString());
}

void BottomSheet::setOverviewNode(const QString &name, const QString &protocol)
{
    if (m_ipBarNode) {
        const QString shown = name.trimmed().isEmpty() ? QStringLiteral("未选择节点")
                                                       : name.trimmed();
        m_ipBarNode->setText(shown);
        m_ipBarNode->setToolTip(shown);
    }
    if (m_ipBarProtocol) {
        const QString shown = protocol.trimmed();
        m_ipBarProtocol->setText(shown);
        m_ipBarProtocol->setVisible(!shown.isEmpty());
    }
    if (m_ipBarProtocolSeparator)
        m_ipBarProtocolSeparator->setVisible(!protocol.trimmed().isEmpty());
}

void BottomSheet::setOverviewTransport(const QString &transport)
{
    if (m_ipBarTransport == nullptr)
        return;
    const QString shown = orDash(transport);
    m_ipBarTransport->setText(shown);
    m_ipBarTransport->setToolTip(shown);
}

void BottomSheet::setOverviewSecurity(const QString &security)
{
    if (m_ipBarSecurity == nullptr)
        return;
    const QString shown = orDash(security);
    m_ipBarSecurity->setText(shown);
    m_ipBarSecurity->setToolTip(shown);
}

void BottomSheet::setConnectionPhase(int phase)
{
    if (m_ipBarRegion)
        m_ipBarRegion->setPhase(phase);
}

void BottomSheet::setLinkDetails(const QString &server, const QString &port,
                                 const QString &flow, const QString &fingerprint,
                                 const QString &sni, const QString &path,
                                 const QString &host, bool mux, bool allowInsecure)
{
    m_serverFull = server.trimmed();
    if (m_cardLinkServer) {
        m_cardLinkServer->setText(m_serverFull.isEmpty() ? QStringLiteral("—")
                                                         : m_serverFull);
        m_cardLinkServer->setToolTip(m_serverFull.isEmpty()
                                         ? QStringLiteral("—")
                                         : QStringLiteral("%1\n点击复制服务器地址")
                                               .arg(m_serverFull));
    }

    const auto setValue = [](QLabel *label, const QString &value) {
        if (label == nullptr)
            return;
        const QString shown = orDash(value);
        label->setText(shown);
        label->setToolTip(shown);
    };
    setValue(m_cardLinkPort, port);
    setValue(m_cardLinkFlow, flow);
    setValue(m_cardLinkFingerprint, fingerprint);
    setValue(m_cardLinkSni, sni);
    setValue(m_cardLinkPath, path);
    setValue(m_cardLinkHost, host);
    if (m_cardLinkMux) {
        const QString shown = mux ? QStringLiteral("开启") : QStringLiteral("关闭");
        m_cardLinkMux->setText(shown);
        m_cardLinkMux->setToolTip(shown);
    }
    setValue(m_cardLinkTls,
             allowInsecure ? QStringLiteral("允许不安全（allowInsecure）")
                           : QStringLiteral("严格校验（allowInsecure 关）"));
}

void BottomSheet::setExitInfo(const QString &ip, const QString &location,
                              const QString &method)
{
    if (m_cardExitIp) {
        const QString trimmed = ip.trimmed();
        const QString shown = (trimmed.isEmpty() || trimmed == QStringLiteral("—"))
                                  ? QStringLiteral("本地直连")
                                  : trimmed;
        m_cardExitIp->setText(shown);
        m_cardExitIp->setToolTip(shown);
    }
    if (m_cardExitLocation) {
        const QString trimmed = location.trimmed();
        const QString shown = (trimmed.isEmpty() || trimmed == QStringLiteral("本地直连"))
                                  ? QStringLiteral("—")
                                  : trimmed;
        m_cardExitLocation->setText(shown);
        m_cardExitLocation->setToolTip(shown);
    }
    if (m_cardExitMethod) {
        QString methodText = method.trimmed();
        if (methodText.startsWith(QStringLiteral("定位：")))
            methodText = methodText.mid(3);
        if (methodText.isEmpty() || methodText == QStringLiteral("—"))
            methodText = QStringLiteral("—");
        const QString shown = QStringLiteral("定位：%1").arg(methodText);
        m_cardExitMethod->setText(shown);
        m_cardExitMethod->setToolTip(shown);
    }
}

void BottomSheet::setRoutingMode(int mode)
{
    if (m_routingControl == nullptr)
        return;
    const int clamped = qBound(0, mode, 3);
    if (clamped == 3) {
        m_routingControl->setEnabled(false);
        m_routingControl->setToolTip(
            QStringLiteral("当前为「纯自定义」路由，请在设置页或规则页调整"));
        return;
    }
    m_routingControl->setEnabled(true);
    m_routingControl->setToolTip(
        QStringLiteral("路由模式：规则分流 / 全局代理 / 全局直连"));
    const QSignalBlocker blocker(m_routingControl);
    m_routingControl->setCurrentIndex(clamped);
}

void BottomSheet::setInboundInfo(int socksPort, int httpPort, bool allowLan)
{
    if (m_cardSocks) {
        const QString address = QStringLiteral("127.0.0.1:%1").arg(socksPort);
        m_cardSocks->setText(address);
        m_cardSocks->setToolTip(address);
    }
    if (m_cardHttp) {
        const QString address = QStringLiteral("127.0.0.1:%1").arg(httpPort);
        m_cardHttp->setText(address);
        m_cardHttp->setToolTip(address);
    }
    if (m_cardListenScope) {
        const QString scope = allowLan ? QStringLiteral("局域网 0.0.0.0")
                                       : QStringLiteral("仅本机");
        m_cardListenScope->setText(scope);
        m_cardListenScope->setToolTip(scope);
    }
}

void BottomSheet::setCoreRuntime(const QString &corePath, const QString &version, int pid,
                                 const QString &uptime, bool proxyActive)
{
    Q_UNUSED(proxyActive);
    const QString path = corePath.trimmed();
    const QString rawVersion = version.trimmed();

    if (m_cardCore) {
        m_cardCore->setText(compactCoreVersion(path, rawVersion));
        const QString pathTip = path.isEmpty() ? QStringLiteral("—") : path;
        const QString versionTip = rawVersion.isEmpty() ? QStringLiteral("—") : rawVersion;
        m_cardCore->setToolTip(
            QStringLiteral("路径：%1\n版本：%2").arg(pathTip, versionTip));
    }
    if (m_cardCoreRuntime) {
        if (pid > 0) {
            const QString text = QStringLiteral("PID %1 · %2").arg(pid).arg(orDash(uptime));
            m_cardCoreRuntime->setText(text);
            m_cardCoreRuntime->setToolTip(text);
        } else {
            m_cardCoreRuntime->setText(QStringLiteral("PID — · —"));
            m_cardCoreRuntime->setToolTip(QString());
        }
    }
}

void BottomSheet::setTerminalProxyCommand(const QString &command)
{
    m_terminalProxyCommand = command;
}

void BottomSheet::setSpeedMetrics(const QString &down, const QString &up, const QString &peak,
                                  const QString &total)
{
    const auto setMetric = [](QLabel *label, const QString &value) {
        if (label == nullptr)
            return;
        const QString shown = orDash(value);
        label->setText(shown);
        label->setToolTip(shown);
    };
    setMetric(m_cardSpeedDown, down);
    setMetric(m_cardSpeedUp, up);
    setMetric(m_cardSpeedPeak, peak);
    setMetric(m_cardSpeedTotal, total);
}

void BottomSheet::setSpeedText(const QString &text)
{
    if (m_speed == nullptr)
        return;
    const QString shown = text.trimmed().isEmpty() ? QStringLiteral("—") : text;
    m_speed->setText(shown);
    m_speed->setToolTip(shown);
}

void BottomSheet::setSparklineAccent(const QColor &color)
{
    if (m_sparkline)
        m_sparkline->setAccentColor(color);
    if (m_cardSpeedSparkline)
        m_cardSpeedSparkline->setAccentColor(color);
}

void BottomSheet::setSparklineRunning(bool running)
{
    if (m_sparkline)
        m_sparkline->setRunning(running);
    if (m_cardSpeedSparkline)
        m_cardSpeedSparkline->setRunning(running);
}

void BottomSheet::pushSpeedSample(double bytesPerSecond)
{
    pushSpeedSamples(bytesPerSecond, 0.0);
}

void BottomSheet::pushSpeedSamples(double downBytesPerSecond, double upBytesPerSecond)
{
    if (m_sparkline)
        m_sparkline->pushSamples(downBytesPerSecond, upBytesPerSecond);
    if (m_cardSpeedSparkline)
        m_cardSpeedSparkline->pushSamples(downBytesPerSecond, upBytesPerSecond);
}

void BottomSheet::clearSpeedSamples()
{
    if (m_sparkline)
        m_sparkline->clearSamples();
    if (m_cardSpeedSparkline)
        m_cardSpeedSparkline->clearSamples();
}

QWidget *BottomSheet::sparkline() const
{
    return m_sparkline;
}

void BottomSheet::buildDetailPage()
{
    if (m_detailPage != nullptr)
        return;

    m_detailPage = new QWidget(this);
    m_detailPage->setObjectName(QStringLiteral("ipDetailPage"));
    m_detailPage->setAttribute(Qt::WA_TranslucentBackground, true);
    m_detailPage->setAutoFillBackground(false);

    auto *layout = new QVBoxLayout(m_detailPage);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(8);

    auto *head = new QHBoxLayout;
    head->setContentsMargins(0, 0, 0, 0);
    head->setSpacing(8);
    auto *back = makeIconButton(QStringLiteral("ipDetailBack"),
                                QStringLiteral(":/icons/arrow-back.svg"),
                                QStringLiteral("返回概览"), m_detailPage, 30, 16);
    connect(back, &QPushButton::clicked, this, &BottomSheet::showMainExpanded);
    head->addWidget(back, 0, Qt::AlignVCenter);

    auto *title = new QLabel(QStringLiteral("IP 详情"), m_detailPage);
    title->setObjectName(QStringLiteral("ipDetailTitle"));
    head->addWidget(title, 0, Qt::AlignVCenter);
    head->addStretch(1);
    layout->addLayout(head);

    auto makeDetailTile = [this](const QString &caption, const QString &valueObjectName,
                                 const QString &initial, QLabel **valueOut, bool mono,
                                 bool wrap, int pixelSize) {
        auto *field = new M3::Card(M3::CardRole::SurfaceLow, 8, m_detailPage);
        field->setObjectName(QStringLiteral("ipDetailField"));
        field->setHairline(true);
        field->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);

        auto *fieldLayout = new QVBoxLayout(field);
        fieldLayout->setContentsMargins(10, 8, 10, 8);
        fieldLayout->setSpacing(2);

        auto *captionLabel = new QLabel(caption, field);
        captionLabel->setObjectName(QStringLiteral("summaryCaption"));
        auto *value = new QLabel(initial, field);
        value->setObjectName(valueObjectName);
        value->setTextInteractionFlags(Qt::TextSelectableByMouse);
        value->setWordWrap(wrap);
        value->setAlignment(Qt::AlignLeft | Qt::AlignVCenter);
        value->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
        value->setMinimumWidth(0);
        value->setToolTip(initial);
        if (mono)
            value->setFont(monoDataFont(pixelSize));
        fieldLayout->addWidget(captionLabel);
        fieldLayout->addWidget(value, 1);
        if (valueOut != nullptr)
            *valueOut = value;
        return field;
    };

    auto *grid = new QGridLayout;
    grid->setContentsMargins(0, 0, 0, 0);
    grid->setHorizontalSpacing(8);
    grid->setVerticalSpacing(8);
    grid->setColumnStretch(0, 1);
    grid->setColumnStretch(1, 1);

    auto *ipTile = makeDetailTile(QStringLiteral("当前 IP"),
                                  QStringLiteral("ipDetailIp"), QStringLiteral("—"),
                                  &m_detailIp, true, true, 14);
    auto *locationTile = makeDetailTile(QStringLiteral("归属地"),
                                        QStringLiteral("ipDetailLocation"),
                                        QStringLiteral("未连接"), &m_detailLocation,
                                        false, true, 12);
    auto *ispTile = makeDetailTile(QStringLiteral("运营商 / ASN"),
                                   QStringLiteral("ipDetailIsp"), QStringLiteral("—"),
                                   &m_detailIsp, false, true, 12);
    auto *latencyTile = makeDetailTile(QStringLiteral("延迟"),
                                       QStringLiteral("ipDetailLatency"),
                                       QStringLiteral("—"), &m_detailLatency,
                                       true, false, 12);
    auto *hopTile = makeDetailTile(QStringLiteral("跳数"),
                                   QStringLiteral("ipDetailHopCount"),
                                   QStringLiteral("—"), &m_detailHopCount,
                                   true, false, 12);
    grid->addWidget(ipTile, 0, 0, 1, 2);
    grid->addWidget(locationTile, 1, 0);
    grid->addWidget(ispTile, 1, 1);
    grid->addWidget(latencyTile, 2, 0);
    grid->addWidget(hopTile, 2, 1);
    layout->addLayout(grid);

    auto *actions = new QHBoxLayout;
    actions->setContentsMargins(0, 0, 0, 0);
    actions->setSpacing(8);

    m_routeTestButton = new M3::PillButton(QStringLiteral("测试当前线路"), m_detailPage);
    m_routeTestButton->setObjectName(QStringLiteral("routeTestButton"));
    m_routeTestButton->setButtonSize(M3::ButtonSize::Medium);
    m_routeTestButton->setVariant(M3::ButtonVariant::Tonal);
    connect(m_routeTestButton, &QPushButton::clicked, this,
            &BottomSheet::routeTestRequested);
    actions->addWidget(m_routeTestButton, 0, Qt::AlignVCenter);
    actions->addStretch(1);

    auto *hopLabel = new QLabel(QStringLiteral("显示跳点连线"), m_detailPage);
    hopLabel->setObjectName(QStringLiteral("showHopRouteLabel"));
    hopLabel->setAttribute(Qt::WA_TransparentForMouseEvents, true);
    actions->addWidget(hopLabel, 0, Qt::AlignVCenter);

    m_showHopSwitch = new M3::Switch(m_detailPage);
    m_showHopSwitch->setObjectName(QStringLiteral("showHopRouteSwitch"));
    m_showHopSwitch->setChecked(false);
    connect(m_showHopSwitch, &QAbstractButton::toggled, this,
            &BottomSheet::showHopRouteChanged);
    actions->addWidget(m_showHopSwitch, 0, Qt::AlignVCenter);
    layout->addLayout(actions);

    m_routeStatus = new QLabel(QStringLiteral("尚未测试当前线路"), m_detailPage);
    m_routeStatus->setObjectName(QStringLiteral("routeStatusLabel"));
    m_routeStatus->setWordWrap(true);
    layout->addWidget(m_routeStatus);

    m_hopEmptyHint = new QLabel(QStringLiteral("测试当前线路后，跳点会显示在这里"),
                                m_detailPage);
    m_hopEmptyHint->setObjectName(QStringLiteral("hopEmptyHint"));
    m_hopEmptyHint->setAlignment(Qt::AlignCenter);
    m_hopEmptyHint->setWordWrap(true);
    layout->addWidget(m_hopEmptyHint, 1);

    m_hopList = new QListWidget(m_detailPage);
    m_hopList->setObjectName(QStringLiteral("hopList"));
    m_hopList->setFrameShape(QFrame::NoFrame);
    m_hopList->setSelectionMode(QAbstractItemView::NoSelection);
    m_hopList->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_hopList->setMinimumHeight(96);
    m_hopList->setItemDelegate(new M3::ListCardDelegate(m_hopList));
    m_hopList->setVisible(false);
    layout->addWidget(m_hopList, 1);

    m_detailPage->setVisible(false);
}

void BottomSheet::ensureDetailPageInstalled()
{
    if (m_detailPage == nullptr)
        buildDetailPage();
    if (m_stack == nullptr || m_stack->indexOf(m_detailPage) != -1)
        return;
    m_stack->addWidget(m_detailPage);
}

void BottomSheet::showIpDetail()
{
    ensureDetailPageInstalled();
    if (m_stack == nullptr || m_detailPage == nullptr)
        return;
    const int index = m_stack->indexOf(m_detailPage);
    if (index >= 0)
        setContentIndex(index);
}

void BottomSheet::showMainExpanded()
{
    if (m_stack != nullptr && m_stack->count() > 0)
        setContentIndex(0);
}

void BottomSheet::setIpDetailData(const QString &ip, const QString &location,
                                  const QString &isp, const QString &latency,
                                  const QString &hopCount)
{
    const auto dash = [](const QString &value) {
        return value.trimmed().isEmpty() ? QStringLiteral("—") : value.trimmed();
    };
    const auto apply = [](QLabel *label, const QString &value) {
        if (label == nullptr)
            return;
        label->setText(value);
        label->setToolTip(value);
    };
    const QString shownIp = dash(ip);
    apply(m_detailIp, shownIp);
    const QString shownLocation =
        location.trimmed().isEmpty() ? QStringLiteral("未连接") : location.trimmed();
    apply(m_detailLocation, shownLocation);
    apply(m_detailIsp, dash(isp));
    apply(m_detailLatency, dash(latency));
    apply(m_detailHopCount, dash(hopCount));
}

void BottomSheet::clearIpDetail()
{
    if (m_detailIp) {
        m_detailIp->setText(QStringLiteral("—"));
        m_detailIp->setToolTip(QStringLiteral("未连接"));
    }
    if (m_detailLocation) {
        m_detailLocation->setText(QStringLiteral("未连接"));
        m_detailLocation->setToolTip(QStringLiteral("未连接"));
    }
    if (m_detailIsp) {
        m_detailIsp->setText(QStringLiteral("—"));
        m_detailIsp->setToolTip(QStringLiteral("—"));
    }
    if (m_detailLatency) {
        m_detailLatency->setText(QStringLiteral("—"));
        m_detailLatency->setToolTip(QStringLiteral("—"));
    }
    if (m_detailHopCount) {
        m_detailHopCount->setText(QStringLiteral("—"));
        m_detailHopCount->setToolTip(QStringLiteral("—"));
    }
    clearRouteHops();
    setRouteStatus(QStringLiteral("尚未测试当前线路"), false);
    setRouteTestBusy(false);
}

void BottomSheet::setRouteTestBusy(bool busy)
{
    if (m_routeTestButton == nullptr)
        return;
    m_routeTestButton->setEnabled(!busy);
    m_routeTestButton->setText(busy ? QStringLiteral("正在测试…")
                                    : QStringLiteral("测试当前线路"));
}

void BottomSheet::setShowHopRoute(bool enabled)
{
    if (m_showHopSwitch == nullptr)
        return;
    const QSignalBlocker blocker(m_showHopSwitch);
    m_showHopSwitch->setChecked(enabled);
}

bool BottomSheet::showHopRoute() const
{
    return m_showHopSwitch != nullptr && m_showHopSwitch->isChecked();
}

void BottomSheet::setRouteStatus(const QString &text, bool error)
{
    if (m_routeStatus == nullptr)
        return;
    m_routeStatus->setText(text);
    const QVariant level = error ? QVariant(QStringLiteral("danger")) : QVariant();
    if (m_routeStatus->property("level") != level) {
        m_routeStatus->setProperty("level", level);
        m_routeStatus->style()->unpolish(m_routeStatus);
        m_routeStatus->style()->polish(m_routeStatus);
        m_routeStatus->update();
    }
}

void BottomSheet::setRouteHops(const QVector<RouteHopView> &hops)
{
    if (m_hopList == nullptr)
        return;
    m_hopList->clear();
    for (const RouteHopView &hop : hops) {
        QString line;
        if (hop.hasReply) {
            line = QStringLiteral("%1 · %2 · %3 · %4")
                       .arg(hop.ttl)
                       .arg(hop.address.isEmpty() ? QStringLiteral("—") : hop.address,
                            hop.location.isEmpty() ? QStringLiteral("—") : hop.location,
                            hop.rttText.isEmpty() ? QStringLiteral("—") : hop.rttText);
        } else {
            line = QStringLiteral("%1 · %2").arg(hop.ttl).arg(QStringLiteral("无应答"));
        }
        auto *item = new QListWidgetItem(line, m_hopList);
        item->setToolTip(line);
    }
    const bool hasHops = !hops.isEmpty();
    m_hopList->setVisible(hasHops);
    if (m_hopEmptyHint)
        m_hopEmptyHint->setVisible(!hasHops);
}

void BottomSheet::clearRouteHops()
{
    if (m_hopList) {
        m_hopList->clear();
        m_hopList->setVisible(false);
    }
    if (m_hopEmptyHint)
        m_hopEmptyHint->setVisible(true);
}

int BottomSheet::heightForSnap(Snap snap) const
{
    if (snap == Snap::Collapsed)
        return kDockHeight;
    int host = height();
    if (host <= 0 && parentWidget())
        host = parentWidget()->height();
    return qMax(0, host - (kInspectorTop + kInspectorDockGap
                           + kDockBottomMargin + kDockHeight));
}

void BottomSheet::setOverlayLeftInset(int pixels)
{
    const int bounded = qMax(0, pixels);
    if (m_overlayLeftInset == bounded)
        return;
    m_overlayLeftInset = bounded;
    relayout();
}

int BottomSheet::bottomInset() const
{
    return kBottomInset;
}

QRect BottomSheet::computedDockGeometry() const
{
    const int w = width();
    const int h = height();
    return QRect(m_overlayLeftInset + 16, h - kDockBottomMargin - kDockHeight,
                 qMax(0, w - m_overlayLeftInset - 32), kDockHeight);
}

QRect BottomSheet::computedInspectorGeometry() const
{
    const QRect dock = computedDockGeometry();
    const int inspectorHeight =
        qMax(0, dock.top() - kInspectorDockGap - kInspectorTop);
    return QRect(width() - kInspectorMargin - kInspectorWidth, kInspectorTop,
                 kInspectorWidth, inspectorHeight);
}

QRect BottomSheet::visualInspectorGeometry(qreal progress) const
{
    QRect target = computedInspectorGeometry();
    const qreal bounded = qBound(0.0, progress, 1.0);
    const int offset = qRound((1.0 - bounded) * (kInspectorWidth + 24));
    target.translate(offset, 0);
    return target;
}

QRect BottomSheet::inspectorGeometry() const
{
    return computedInspectorGeometry();
}

QRect BottomSheet::visibleInspectorGeometry() const
{
    if (m_inspectorWidget == nullptr || m_inspectorWidget->isHidden())
        return QRect();
    return m_inspectorWidget->geometry();
}

QRect BottomSheet::dockGeometry() const
{
    if (m_dockWidget && !m_dockWidget->geometry().isEmpty())
        return m_dockWidget->geometry();
    return computedDockGeometry();
}

void BottomSheet::setSnap(Snap snap, bool animate)
{
    const bool open = snap != Snap::Collapsed;
    m_snap = snap;
    m_inspectorShown = open;

    if (open) {
        if (m_inspectorWidget && m_inspectorWidget->isHidden()) {
            m_inspectorProgress = 0.0;
            m_inspectorWidget->setGeometry(visualInspectorGeometry(0.0));
            m_inspectorWidget->show();
            m_inspectorWidget->raise();
            updateInspectorGeometryAndMask();
        }
        if (m_collapseButton)
            m_collapseButton->setVisible(true);
    } else {
        if (m_collapseButton)
            m_collapseButton->setVisible(false);
    }
    updateInspectorIcons();

    if (animate && Motion::enabled() && m_inspectorAnim) {
        const qreal target = open ? 1.0 : 0.0;
        if (qFuzzyCompare(m_inspectorProgress + 1.0, target + 1.0)) {
            if (m_inspectorAnim->state() == QAbstractAnimation::Running)
                m_inspectorAnim->stop();
            if (!open && m_inspectorWidget)
                m_inspectorWidget->hide();
            updateInspectorGeometryAndMask();
        } else {
            animateInspectorTo(target);
        }
    } else {
        if (m_inspectorAnim)
            m_inspectorAnim->stop();
        m_inspectorProgress = open ? 1.0 : 0.0;
        if (m_inspectorWidget) {
            if (open) {
                m_inspectorWidget->show();
                m_inspectorWidget->raise();
            } else {
                m_inspectorWidget->hide();
            }
        }
        updateInspectorGeometryAndMask();
    }
    emit snapChanged(m_snap);
}

void BottomSheet::animateInspectorTo(qreal target)
{
    if (m_inspectorAnim == nullptr)
        return;
    m_inspectorAnim->stop();
    m_inspectorAnim->setDuration(Motion::duration(220));
    m_inspectorAnim->setEasingCurve(QEasingCurve::OutCubic);
    m_inspectorAnim->setStartValue(m_inspectorProgress);
    m_inspectorAnim->setEndValue(qBound(0.0, target, 1.0));
    m_inspectorAnim->start();
}

void BottomSheet::updateInspectorIcons()
{
    const bool open = m_snap != Snap::Collapsed;
    if (m_expandButton) {
        m_expandButton->setLeadingIcon(
            open ? QStringLiteral(":/icons/chevron-down.svg")
                 : QStringLiteral(":/icons/chevron-up.svg"),
            16);
        m_expandButton->setToolTip(open ? QStringLiteral("收起详情")
                                        : QStringLiteral("展开详情"));
        m_expandButton->setAccessibleName(m_expandButton->toolTip());
    }
    if (m_collapseButton)
        m_collapseButton->setVisible(open);
}

void BottomSheet::ensureActionOrder()
{
    if (m_actionHost == nullptr || m_expandButton == nullptr)
        return;
    auto *layout = qobject_cast<QHBoxLayout *>(m_actionHost->layout());
    if (layout == nullptr)
        return;
    const int index = layout->indexOf(m_expandButton);
    if (index >= 0 && index != layout->count() - 1) {
        layout->removeWidget(m_expandButton);
        layout->addWidget(m_expandButton, 0, Qt::AlignVCenter);
    }
}

void BottomSheet::relayout()
{
    if (m_dockWidget == nullptr || m_inspectorWidget == nullptr)
        return;
    ensureActionOrder();
    const QRect dock = computedDockGeometry();
    if (m_dockWidget->geometry() != dock)
        m_dockWidget->setGeometry(dock);
    updateInspectorGeometryAndMask();
}

void BottomSheet::updateInspectorGeometryAndMask()
{
    if (m_dockWidget == nullptr || m_inspectorWidget == nullptr)
        return;

    const QRect dock = computedDockGeometry();
    if (m_dockWidget->geometry() != dock)
        m_dockWidget->setGeometry(dock);

    const QRect target = computedInspectorGeometry();
    const bool includeInspector = !m_inspectorWidget->isHidden();
    QRect visual;
    if (includeInspector) {
        visual = visualInspectorGeometry(m_inspectorProgress);
        if (m_inspectorWidget->geometry() != visual)
            m_inspectorWidget->setGeometry(visual);
    } else if (m_inspectorWidget->geometry() != target) {
        m_inspectorWidget->setGeometry(target);
    }

    QRegion region(dock);
    if (includeInspector)
        region += visual;
    region = region.intersected(rect());
    if (this->mask() != region)
        setMask(region);

    const bool layoutChanged =
        dock != m_lastDockRect
        || target != m_lastInspectorTargetRect
        || includeInspector != m_lastInspectorVisible;
    const bool changed =
        layoutChanged
        || (includeInspector && visual != m_lastInspectorVisualRect)
        || region != m_lastMask;
    if (changed) {
        m_lastDockRect = dock;
        m_lastInspectorTargetRect = target;
        m_lastInspectorVisible = includeInspector;
        m_lastInspectorVisualRect = includeInspector ? visual : QRect();
        m_lastMask = region;
        emit overlayGeometryChanged();
    }

    if (layoutChanged || m_lastEmittedHeight != kBottomInset) {
        m_lastEmittedHeight = kBottomInset;
        emit heightChanged(kBottomInset);
    }
}

bool BottomSheet::clickHitsButton(QWidget *root, const QPoint &pos) const
{
    if (root == nullptr)
        return false;
    QWidget *child = root->childAt(pos);
    while (child != nullptr && child != root) {
        if (qobject_cast<QAbstractButton *>(child) != nullptr)
            return true;
        child = child->parentWidget();
    }
    return false;
}

void BottomSheet::copyServerAddress()
{
    if (m_serverFull.isEmpty())
        return;
    QGuiApplication::clipboard()->setText(m_serverFull);
    emit copied(QStringLiteral("服务器地址"));
}

void BottomSheet::paintEvent(QPaintEvent *event)
{
    Q_UNUSED(event);
}

void BottomSheet::resizeEvent(QResizeEvent *event)
{
    QWidget::resizeEvent(event);
    relayout();
}

void BottomSheet::keyPressEvent(QKeyEvent *event)
{
    if (event->key() == Qt::Key_Escape && m_snap != Snap::Collapsed) {
        setSnap(Snap::Collapsed, true);
        event->accept();
        return;
    }
    QWidget::keyPressEvent(event);
}

void BottomSheet::syncGeometry()
{
    if (m_inspectorWidget && m_inspectorShown && m_inspectorWidget->isHidden()) {
        m_inspectorWidget->setGeometry(visualInspectorGeometry(m_inspectorProgress));
        m_inspectorWidget->show();
        m_inspectorWidget->raise();
        if (m_collapseButton)
            m_collapseButton->setVisible(true);
    }
    relayout();
}

void BottomSheet::applyPanelAlpha(int alpha)
{
    m_panelAlpha = qBound(0, alpha, 255);
    if (auto *dock = static_cast<FloatingPanel *>(m_dockWidget))
        dock->setPanelAlpha(m_panelAlpha);
    if (auto *inspector = static_cast<FloatingPanel *>(m_inspectorWidget))
        inspector->setPanelAlpha(m_panelAlpha);
    update();
}

void BottomSheet::applyTheme()
{
    for (M3::PillButton *button : findChildren<M3::PillButton *>())
        button->refreshTheme();
    for (QWidget *widget : findChildren<QWidget *>())
        widget->update();
    if (m_ipBarRegion)
        m_ipBarRegion->update();
    update();
}

bool BottomSheet::eventFilter(QObject *watched, QEvent *event)
{
    if (watched == m_nodeBlock) {
        switch (event->type()) {
        case QEvent::MouseButtonPress: {
            auto *mouse = static_cast<QMouseEvent *>(event);
            if (mouse->button() != Qt::LeftButton)
                break;
            m_nodePressed = true;
            m_nodeDragging = false;
            m_nodePressGlobal = mouse->globalPosition().toPoint();
            event->accept();
            return true;
        }
        case QEvent::MouseMove: {
            if (!m_nodePressed)
                break;
            auto *mouse = static_cast<QMouseEvent *>(event);
            if (!m_nodeDragging
                && (mouse->globalPosition().toPoint() - m_nodePressGlobal)
                           .manhattanLength() >= 4) {
                m_nodeDragging = true;
            }
            event->accept();
            return true;
        }
        case QEvent::MouseButtonRelease: {
            if (!m_nodePressed)
                break;
            auto *mouse = static_cast<QMouseEvent *>(event);
            if (mouse->button() != Qt::LeftButton)
                break;
            const bool clicked = !m_nodeDragging;
            m_nodePressed = false;
            m_nodeDragging = false;
            if (clicked)
                emit summaryNodeClicked();
            event->accept();
            return true;
        }
        case QEvent::MouseButtonDblClick: {
            auto *mouse = static_cast<QMouseEvent *>(event);
            if (mouse->button() != Qt::LeftButton)
                break;
            m_nodePressed = false;
            m_nodeDragging = false;
            emit summaryNodeClicked();
            event->accept();
            return true;
        }
        default:
            break;
        }
    }

    if (watched == m_ipBar) {
        switch (event->type()) {
        case QEvent::MouseButtonPress: {
            auto *mouse = static_cast<QMouseEvent *>(event);
            if (mouse->button() != Qt::LeftButton
                || clickHitsButton(m_ipBar, mouse->position().toPoint())) {
                break;
            }
            m_ipBarPressed = true;
            m_ipBarPressGlobal = mouse->globalPosition().toPoint();
            event->accept();
            return true;
        }
        case QEvent::MouseMove: {
            if (!m_ipBarPressed)
                break;
            event->accept();
            return true;
        }
        case QEvent::MouseButtonRelease: {
            if (!m_ipBarPressed)
                break;
            auto *mouse = static_cast<QMouseEvent *>(event);
            if (mouse->button() != Qt::LeftButton)
                break;
            m_ipBarPressed = false;
            const QPoint moved = mouse->globalPosition().toPoint() - m_ipBarPressGlobal;
            if (!clickHitsButton(m_ipBar, mouse->position().toPoint())
                && moved.manhattanLength() < 6) {
                emit ipBarClicked();
            }
            event->accept();
            return true;
        }
        case QEvent::MouseButtonDblClick: {
            auto *mouse = static_cast<QMouseEvent *>(event);
            if (mouse->button() == Qt::LeftButton
                && !clickHitsButton(m_ipBar, mouse->position().toPoint())) {
                event->accept();
                return true;
            }
            break;
        }
        default:
            break;
        }
    }

    if (watched == m_cardLinkServer && event->type() == QEvent::MouseButtonRelease) {
        auto *mouse = static_cast<QMouseEvent *>(event);
        if (mouse->button() == Qt::LeftButton) {
            copyServerAddress();
            event->accept();
            return true;
        }
    }

    if (watched == m_actionHost && event->type() == QEvent::ChildAdded) {
        QMetaObject::invokeMethod(this, [this] {
            ensureActionOrder();
            if (m_actionHost)
                m_actionHost->updateGeometry();
            if (m_dockWidget && m_dockWidget->layout())
                m_dockWidget->layout()->activate();
            relayout();
        }, Qt::QueuedConnection);
        return false;
    }

    return QWidget::eventFilter(watched, event);
}
