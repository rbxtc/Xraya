#include "BottomSheet.h"

#include "SpeedSparkline.h"
#include "Theme.h"
#include "ui/M3.h"
#include "support/Motion.h"

#include <QCursor>
#include <QEasingCurve>
#include <QEvent>
#include <QFont>
#include <QFontDatabase>
#include <QGraphicsOpacityEffect>
#include <QVariantAnimation>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QGuiApplication>
#include <QClipboard>
#include <QIcon>
#include <QKeyEvent>
#include <QLabel>
#include <QLayout>
#include <QLinearGradient>
#include <QListWidget>
#include <QMouseEvent>
#include <QPushButton>
#include <QSignalBlocker>
#include <QStyle>

#include <QWheelEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPropertyAnimation>
#include <QResizeEvent>
#include <QStackedWidget>
#include <QVBoxLayout>
#include <QtMath>

namespace {

QFont monoDataFont(int pixelSize)
{
    QFont font = QFontDatabase::systemFont(QFontDatabase::FixedFont);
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

M3::Card *makeSummaryBlock(QWidget *parent, const QString &objectName, const QString &caption)
{
    auto *block = new M3::Card(M3::CardRole::SurfaceHigh, 20, parent);
    block->setObjectName(objectName);
    block->setInteractive(true);

    auto *layout = new QVBoxLayout(block);
    layout->setContentsMargins(14, 10, 14, 10);
    layout->setSpacing(3);

    if (!caption.isEmpty()) {
        auto *label = new QLabel(caption, block);
        label->setObjectName(QStringLiteral("summaryCaption"));
        label->setAttribute(Qt::WA_TransparentForMouseEvents, true);
        layout->addWidget(label);
    }
    return block;
}

QWidget *makeDetailField(QWidget *parent, const QString &caption, const QString &valueObjectName,
                         const QString &initial, QLabel **valueOut)
{
    auto *field = new M3::Card(M3::CardRole::SurfaceLow, M3::Shape::Md, parent);
    field->setObjectName(QStringLiteral("ipDetailField"));

    auto *layout = new QVBoxLayout(field);
    layout->setContentsMargins(12, 8, 12, 8);
    layout->setSpacing(2);

    auto *captionLabel = new QLabel(caption, field);
    captionLabel->setObjectName(QStringLiteral("summaryCaption"));

    auto *value = new QLabel(initial, field);
    value->setObjectName(valueObjectName);
    value->setTextInteractionFlags(Qt::TextSelectableByMouse);
    value->setWordWrap(true);

    layout->addWidget(captionLabel);
    layout->addWidget(value);
    if (valueOut != nullptr)
        *valueOut = value;
    return field;
}

M3::Card *makeInfoCard(const QString &objectName, const QString &title, QWidget *parent)
{
    auto *card = new M3::Card(M3::CardRole::SurfaceHigh, M3::Shape::Lg, parent);
    card->setObjectName(objectName);
    card->setMinimumHeight(108);

    auto *layout = new QVBoxLayout(card);
    layout->setContentsMargins(16, 12, 16, 12);
    layout->setSpacing(6);

    auto *titleLabel = new QLabel(title, card);
    titleLabel->setObjectName(QStringLiteral("cardTitle"));
    layout->addWidget(titleLabel);
    return card;
}

QLabel *makeFieldCaption(const QString &text, QWidget *parent)
{
    auto *label = new QLabel(text, parent);
    label->setObjectName(QStringLiteral("cardFieldCaption"));
    return label;
}

QLabel *makeFieldValue(const QString &objectName, QWidget *parent)
{
    auto *label = new M3::ElidedLabel(QStringLiteral("—"), parent);
    label->setObjectName(objectName);
    label->setTextInteractionFlags(Qt::TextSelectableByMouse);
    label->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    return label;
}

QWidget *makeMetric(const QString &caption, const QString &valueObjectName, QLabel **valueOut,
                    QWidget *parent)
{
    auto *box = new QWidget(parent);
    auto *layout = new QVBoxLayout(box);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);

    auto *captionLabel = new QLabel(caption, box);
    captionLabel->setObjectName(QStringLiteral("cardSpeedCaption"));
    auto *valueLabel = new QLabel(QStringLiteral("—"), box);
    valueLabel->setObjectName(valueObjectName);
    valueLabel->setTextInteractionFlags(Qt::TextSelectableByMouse);

    layout->addWidget(captionLabel);
    layout->addWidget(valueLabel);
    *valueOut = valueLabel;
    return box;
}

M3::PillButton *makeIconButton(const QString &objectName, const QString &icon,
                               const QString &tooltip, QWidget *parent)
{
    auto *button = new M3::PillButton(QString(), parent);
    button->setObjectName(objectName);
    button->setButtonSize(M3::ButtonSize::Small);
    button->setVariant(M3::ButtonVariant::Text);
    button->setIconOnly(true);
    button->setLeadingIcon(icon, 14);
    button->setFixedSize(28, 28);
    button->setToolTip(tooltip);
    return button;
}

void activateLayoutTree(QWidget *widget)
{
    if (widget == nullptr)
        return;
    if (QLayout *layout = widget->layout())
        layout->setGeometry(widget->contentsRect());
    const QList<QWidget *> children = widget->findChildren<QWidget *>(Qt::FindDirectChildrenOnly);
    for (QWidget *child : children)
        activateLayoutTree(child);
}

} // namespace

// Region badge used by the expanded banner. It renders a two-letter ISO code
// or a globe glyph, plus a state dot driven by the connection state machine.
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

        // A visible outline makes the idle badge read as a deliberate control
        // rather than an empty placeholder.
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

    m_animation = new QPropertyAnimation(this, "sheetHeight", this);
    m_animation->setDuration(Motion::duration(320));
    m_animation->setEasingCurve(QEasingCurve::OutCubic);

    m_targetHeight = kCollapsedHeight;
    syncGeometry();
}

void BottomSheet::setupUi()
{
    setObjectName(QStringLiteral("bottomSheet"));
    setFocusPolicy(Qt::StrongFocus);
    setMouseTracking(true);

    auto *root = new QVBoxLayout(this);
    root->setContentsMargins(24, 16, 24, 8);
    root->setSpacing(8);

    m_header = new QWidget(this);
    m_header->setObjectName(QStringLiteral("sheetHeader"));

    auto *headerRow = new QHBoxLayout(m_header);
    headerRow->setContentsMargins(0, 0, 0, 0);
    headerRow->setSpacing(10);

    m_headerStack = new QStackedWidget(m_header);
    m_headerStack->setObjectName(QStringLiteral("sheetHeaderStack"));

    // ---- Page 0: collapsed summary row ----
    m_summaryRow = new QWidget(m_headerStack);
    m_summaryRow->setObjectName(QStringLiteral("summaryRow"));
    auto *summaryLayout = new QHBoxLayout(m_summaryRow);
    summaryLayout->setContentsMargins(0, 0, 0, 0);
    summaryLayout->setSpacing(10);

    // Node block: flag + name + protocol tag + secondary meta line.
    m_nodeBlock = makeSummaryBlock(m_summaryRow, QStringLiteral("summaryNodeBlock"),
                                   QStringLiteral("节点"));
    m_nodeBlock->setMinimumWidth(180);
    m_nodeBlock->setCursor(Qt::PointingHandCursor);
    m_nodeBlock->setToolTip(QStringLiteral("点击展开节点快捷切换"));
    {
        auto *row = new QHBoxLayout;
        row->setContentsMargins(0, 0, 0, 0);
        row->setSpacing(6);

        m_summaryFlag = new QLabel(m_nodeBlock);
        m_summaryFlag->setObjectName(QStringLiteral("summaryFlag"));
        m_summaryFlag->setSizePolicy(QSizePolicy::Maximum, QSizePolicy::Preferred);

        m_summary = new QLabel(QStringLiteral("未选择节点"), m_nodeBlock);
        m_summary->setObjectName(QStringLiteral("sheetSummary"));
        m_summary->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);

        // Kept for object-name compatibility; the protocol is part of the
        // secondary meta line and must not wrap the row.
        m_protocol = new QLabel(QStringLiteral("—"), m_nodeBlock);
        m_protocol->setObjectName(QStringLiteral("sheetProtocol"));
        m_protocol->setSizePolicy(QSizePolicy::Maximum, QSizePolicy::Preferred);
        m_protocol->setVisible(false);

        row->addWidget(m_summaryFlag, 0);
        row->addWidget(m_summary, 1);
        row->addWidget(m_protocol, 0);
        static_cast<QVBoxLayout *>(m_nodeBlock->layout())->addLayout(row);

        m_summaryMeta = new QLabel(QStringLiteral("—"), m_nodeBlock);
        m_summaryMeta->setObjectName(QStringLiteral("sheetSummaryMeta"));
        m_summaryMeta->setFont(monoDataFont(10));
        QPalette metaPalette = m_summaryMeta->palette();
        metaPalette.setColor(QPalette::WindowText, Theme::palette().textTertiary);
        m_summaryMeta->setPalette(metaPalette);
        m_summaryMeta->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
        m_summaryMeta->setAttribute(Qt::WA_TransparentForMouseEvents, true);
        static_cast<QVBoxLayout *>(m_nodeBlock->layout())->addWidget(m_summaryMeta);
        static_cast<QVBoxLayout *>(m_nodeBlock->layout())->addStretch(1);
    }

    // Exit block: state chip plus current exit endpoint and routing mode.
    m_ipBlock = makeSummaryBlock(m_summaryRow, QStringLiteral("summaryIpBlock"), QString());
    m_ipBlock->setMinimumWidth(170);
    {
        auto *topRow = new QHBoxLayout;
        topRow->setContentsMargins(0, 0, 0, 0);
        topRow->setSpacing(6);

        auto *caption = new QLabel(QStringLiteral("出口与路由"), m_ipBlock);
        caption->setObjectName(QStringLiteral("summaryCaption"));
        caption->setAttribute(Qt::WA_TransparentForMouseEvents, true);

        m_summaryStatus = new QLabel(QStringLiteral("未连接"), m_ipBlock);
        m_summaryStatus->setObjectName(QStringLiteral("summaryStatus"));
        m_summaryStatus->setProperty("connected", false);
        m_summaryStatus->setSizePolicy(QSizePolicy::Maximum, QSizePolicy::Preferred);

        topRow->addWidget(caption, 0);
        topRow->addStretch(1);
        topRow->addWidget(m_summaryStatus, 0);
        static_cast<QVBoxLayout *>(m_ipBlock->layout())->addLayout(topRow);

        auto *valueRow = new QHBoxLayout;
        valueRow->setContentsMargins(0, 0, 0, 0);
        valueRow->setSpacing(6);

        m_connectionIp = new QLabel(QStringLiteral("—"), m_ipBlock);
        m_connectionIp->setFont(monoDataFont(11));
        m_connectionIp->setObjectName(QStringLiteral("connectionIp"));
        m_connectionIp->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);

        m_summaryRouting = new QLabel(QStringLiteral("规则分流"), m_ipBlock);
        m_summaryRouting->setObjectName(QStringLiteral("summaryRouting"));
        m_summaryRouting->setSizePolicy(QSizePolicy::Maximum, QSizePolicy::Preferred);

        valueRow->addWidget(m_connectionIp, 1);
        valueRow->addWidget(m_summaryRouting, 0);
        static_cast<QVBoxLayout *>(m_ipBlock->layout())->addLayout(valueRow);

        // Hidden compatibility label; latency is shown in the node meta line.
        m_connectionLatency = new QLabel(QStringLiteral("—"), m_ipBlock);
        m_connectionLatency->setObjectName(QStringLiteral("connectionLatency"));
        m_connectionLatency->setVisible(false);

        static_cast<QVBoxLayout *>(m_ipBlock->layout())->addStretch(1);
    }

    // Speed block: one-line rates plus a compact dual-series sparkline.
    m_speedBlock = makeSummaryBlock(m_summaryRow, QStringLiteral("summarySpeedBlock"),
                                    QStringLiteral("实时速率"));
    m_speedBlock->setMinimumWidth(180);
    {
        m_speed = new QLabel(QStringLiteral("—"), m_speedBlock);
        m_speed->setFont(monoDataFont(10));
        m_speed->setObjectName(QStringLiteral("sheetSpeed"));
        m_speed->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);

        m_sparkline = new SpeedSparkline(m_speedBlock);
        m_sparkline->setObjectName(QStringLiteral("speedSparkline"));
        m_sparkline->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
        m_sparkline->setFixedHeight(20);
        static_cast<SpeedSparkline *>(m_sparkline)->setDualSeries(true);

        static_cast<QVBoxLayout *>(m_speedBlock->layout())->addWidget(m_speed);
        static_cast<QVBoxLayout *>(m_speedBlock->layout())->addWidget(m_sparkline);
        static_cast<QVBoxLayout *>(m_speedBlock->layout())->addStretch(1);
    }

    summaryLayout->addWidget(m_nodeBlock, 3);
    summaryLayout->addWidget(m_ipBlock, 2);
    summaryLayout->addWidget(m_speedBlock, 2);

    // ---- Page 1: expanded banner ----
    auto *ipBarCard = new M3::Card(M3::CardRole::SurfaceHigh, M3::Shape::Xl, m_headerStack);
    m_ipBar = ipBarCard;
    m_ipBar->setObjectName(QStringLiteral("ipBar"));
    ipBarCard->setInteractive(true);
    m_ipBar->setCursor(Qt::PointingHandCursor);
    m_ipBar->setToolTip(QStringLiteral("点击查看 IP 详情"));
    {
        auto *barLayout = new QHBoxLayout(m_ipBar);
        barLayout->setContentsMargins(14, 8, 14, 8);
        barLayout->setSpacing(12);

        m_ipBarRegion = new NodeBadge(m_ipBar);
        m_ipBarRegion->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
        barLayout->addWidget(m_ipBarRegion, 0, Qt::AlignVCenter);

        auto *textColumn = new QVBoxLayout;
        textColumn->setContentsMargins(0, 0, 0, 0);
        textColumn->setSpacing(4);

        m_ipBarNode = new M3::ElidedLabel(QStringLiteral("未选择节点"), m_ipBar);
        m_ipBarNode->setObjectName(QStringLiteral("ipBarNode"));
        m_ipBarNode->setAlignment(Qt::AlignLeft | Qt::AlignVCenter);
        m_ipBarNode->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);

        auto *metaRow = new QHBoxLayout;
        metaRow->setContentsMargins(0, 0, 0, 0);
        metaRow->setSpacing(6);

        m_ipBarProtocol = new M3::Badge(QString(), M3::Badge::Tone::Primary, m_ipBar);
        m_ipBarProtocol->setObjectName(QStringLiteral("ipBarProtocol"));
        m_ipBarProtocol->setSizePolicy(QSizePolicy::Maximum, QSizePolicy::Fixed);

        auto makeSeparator = [this] {
            auto *separator = new QLabel(QStringLiteral("·"), m_ipBar);
            separator->setObjectName(QStringLiteral("ipBarSeparator"));
            separator->setAttribute(Qt::WA_TransparentForMouseEvents, true);
            return separator;
        };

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
        m_ipBarLatency->setAlignment(Qt::AlignCenter);
        m_ipBarLatency->setSizePolicy(QSizePolicy::Maximum, QSizePolicy::Preferred);
        m_ipBarLatency->setProperty("available", false);

        metaRow->addWidget(m_ipBarProtocol, 0);
        metaRow->addWidget(makeSeparator(), 0);
        metaRow->addWidget(m_ipBarTransport, 0);
        metaRow->addWidget(makeSeparator(), 0);
        metaRow->addWidget(m_ipBarSecurity, 0);
        metaRow->addWidget(makeSeparator(), 0);
        metaRow->addWidget(m_ipBarLatency, 0);
        metaRow->addStretch(1);

        textColumn->addWidget(m_ipBarNode);
        textColumn->addLayout(metaRow);
        barLayout->addLayout(textColumn, 1);

        m_ipBarTestButton = new M3::PillButton(QString(), m_ipBar);
        m_ipBarTestButton->setObjectName(QStringLiteral("ipBarTestButton"));
        m_ipBarTestButton->setButtonSize(M3::ButtonSize::Small);
        m_ipBarTestButton->setVariant(M3::ButtonVariant::Tonal);
        m_ipBarTestButton->setIconOnly(true);
        m_ipBarTestButton->setLeadingIcon(QStringLiteral(":/icons/signal.svg"), 16);
        m_ipBarTestButton->setFixedSize(34, 34);
        m_ipBarTestButton->setToolTip(QStringLiteral("测速当前节点"));
        connect(m_ipBarTestButton, &QPushButton::clicked, this,
                &BottomSheet::ipBarLatencyTestRequested);
        barLayout->addWidget(m_ipBarTestButton, 0, Qt::AlignVCenter);

        m_ipBarSwitchButton = new M3::PillButton(QString(), m_ipBar);
        m_ipBarSwitchButton->setObjectName(QStringLiteral("ipBarSwitchButton"));
        m_ipBarSwitchButton->setButtonSize(M3::ButtonSize::Small);
        m_ipBarSwitchButton->setVariant(M3::ButtonVariant::Text);
        m_ipBarSwitchButton->setIconOnly(true);
        m_ipBarSwitchButton->setLeadingIcon(QStringLiteral(":/icons/layers.svg"), 16);
        m_ipBarSwitchButton->setFixedSize(34, 34);
        m_ipBarSwitchButton->setToolTip(QStringLiteral("打开节点页切换节点"));
        connect(m_ipBarSwitchButton, &QPushButton::clicked, this,
                &BottomSheet::switchNodeRequested);
        barLayout->addWidget(m_ipBarSwitchButton, 0, Qt::AlignVCenter);
    }

    m_collapseButton = new M3::PillButton(QString(), m_header);
    m_collapseButton->setObjectName(QStringLiteral("sheetCollapseButton"));
    m_collapseButton->setButtonSize(M3::ButtonSize::Small);
    m_collapseButton->setVariant(M3::ButtonVariant::Tonal);
    m_collapseButton->setIconOnly(true);
    m_collapseButton->setLeadingIcon(QStringLiteral(":/icons/chevron-down.svg"), 18);
    m_collapseButton->setFixedSize(34, 34);
    m_collapseButton->setToolTip(QStringLiteral("收起抽屉"));
    m_collapseButton->setVisible(false);
    connect(m_collapseButton, &QPushButton::clicked, this, [this] {
        setSnap(Snap::Collapsed, /*animate=*/true);
    });

    m_actionHost = new QWidget(m_header);
    m_actionHost->setObjectName(QStringLiteral("sheetActions"));
    m_actionHost->setAttribute(Qt::WA_StyledBackground, true);
    m_actionHost->setMinimumWidth(156);
    m_actionHost->setFixedHeight(64);
    auto *actionLayout = new QHBoxLayout(m_actionHost);
    actionLayout->setContentsMargins(4, 4, 4, 4);
    actionLayout->setSpacing(0);
    actionLayout->setAlignment(Qt::AlignCenter);

    for (QLabel *label : {m_summary, m_summaryMeta, m_summaryFlag, m_protocol,
                          m_summaryStatus, m_summaryRouting, m_connectionIp,
                          m_connectionLatency, m_speed, m_ipBarNode, m_ipBarLatency})
        label->setAttribute(Qt::WA_TransparentForMouseEvents, true);

    m_headerStack->addWidget(m_summaryRow);
    m_headerStack->addWidget(m_ipBar);
    headerRow->addWidget(m_headerStack, 1);
    headerRow->addWidget(m_actionHost, 0);
    headerRow->addWidget(m_collapseButton, 0, Qt::AlignTop);
    headerRow->setAlignment(m_actionHost, Qt::AlignVCenter);
    root->addWidget(m_header);

    m_controlHost = new QWidget(this);
    m_controlHost->setObjectName(QStringLiteral("sheetDockControls"));
    m_controlHost->setFixedHeight(kControlStripHeight);
    auto *controlLayout = new QHBoxLayout(m_controlHost);
    controlLayout->setContentsMargins(0, 0, 0, 0);
    controlLayout->setSpacing(8);
    root->addWidget(m_controlHost);

    m_header->installEventFilter(this);
    m_headerStack->installEventFilter(this);
    m_summaryRow->installEventFilter(this);
    m_ipBar->installEventFilter(this);
    m_actionHost->installEventFilter(this);
    for (QWidget *block : {m_nodeBlock, m_ipBlock, m_speedBlock})
        block->installEventFilter(this);

    m_stack = new QStackedWidget(this);
    m_stack->setObjectName(QStringLiteral("sheetStack"));
    root->addWidget(m_stack, 1);

    syncStackVisibility();
    syncHeaderMode();
}

QWidget *BottomSheet::createOverviewPage()
{
    auto *page = new QWidget;
    page->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
    auto *layout = new QVBoxLayout(page);
    layout->setContentsMargins(0, 4, 0, 0);
    layout->setSpacing(12);

    // Retained for compatibility with existing UI tests; the node name lives
    // in the banner and summary row.
    auto *profileName = new QLabel(QStringLiteral("未选择节点"), page);
    profileName->setObjectName(QStringLiteral("profileName"));
    profileName->setVisible(false);
    layout->addWidget(profileName);

    auto *grid = new QGridLayout;
    grid->setHorizontalSpacing(12);
    grid->setVerticalSpacing(12);
    grid->setColumnStretch(0, 1);
    grid->setColumnStretch(1, 1);

    // ---- Top-left: link and security parameters ----
    auto *linkCard = makeInfoCard(QStringLiteral("infoCardLink"),
                                  QStringLiteral("节点链路与安全参数"), page);
    auto *linkLayout = static_cast<QVBoxLayout *>(linkCard->layout());
    auto *linkGrid = new QGridLayout;
    linkGrid->setHorizontalSpacing(10);
    linkGrid->setVerticalSpacing(4);
    linkGrid->setColumnStretch(1, 1);
    linkGrid->setColumnStretch(3, 1);

    auto addLinkField = [linkCard, linkGrid](int row, int column, const QString &caption,
                                             const QString &objectName) {
        auto *captionLabel = makeFieldCaption(caption, linkCard);
        auto *valueLabel = makeFieldValue(objectName, linkCard);
        linkGrid->addWidget(captionLabel, row, column * 2, Qt::AlignLeft | Qt::AlignVCenter);
        linkGrid->addWidget(valueLabel, row, column * 2 + 1);
        return valueLabel;
    };

    auto *serverCaption = makeFieldCaption(QStringLiteral("服务器"), linkCard);
    auto *serverBox = new QWidget(linkCard);
    auto *serverRow = new QHBoxLayout(serverBox);
    serverRow->setContentsMargins(0, 0, 0, 0);
    serverRow->setSpacing(2);
    m_cardLinkServer = makeFieldValue(QStringLiteral("cardLinkServer"), serverBox);
    m_cardLinkServer->setCursor(Qt::PointingHandCursor);
    m_cardLinkServer->setToolTip(QStringLiteral("点击切换掩码，右侧按钮复制完整地址"));
    m_cardLinkServer->installEventFilter(this);
    auto *copyServer = makeIconButton(QStringLiteral("cardCopyServer"), QStringLiteral(":/icons/copy.svg"),
                                      QStringLiteral("复制服务器地址"), serverBox);
    connect(copyServer, &QPushButton::clicked, this, [this] {
        if (m_serverFull.isEmpty())
            return;
        QGuiApplication::clipboard()->setText(m_serverFull);
        emit copied(QStringLiteral("服务器地址"));
    });
    serverRow->addWidget(m_cardLinkServer, 1);
    serverRow->addWidget(copyServer, 0);
    linkGrid->addWidget(serverCaption, 0, 0, Qt::AlignLeft | Qt::AlignVCenter);
    linkGrid->addWidget(serverBox, 0, 1);

    auto *portCaption = makeFieldCaption(QStringLiteral("端口"), linkCard);
    m_cardLinkPort = makeFieldValue(QStringLiteral("cardLinkPort"), linkCard);
    linkGrid->addWidget(portCaption, 0, 2, Qt::AlignLeft | Qt::AlignVCenter);
    linkGrid->addWidget(m_cardLinkPort, 0, 3);

    m_cardLinkFlow = addLinkField(1, 0, QStringLiteral("流控"), QStringLiteral("cardLinkFlow"));
    m_cardLinkFingerprint = addLinkField(1, 1, QStringLiteral("指纹"),
                                         QStringLiteral("cardLinkFingerprint"));
    m_cardLinkSni = addLinkField(2, 0, QStringLiteral("SNI"), QStringLiteral("cardLinkSni"));
    m_cardLinkPath = addLinkField(2, 1, QStringLiteral("传输路径"),
                                  QStringLiteral("cardLinkPath"));
    m_cardLinkHost = addLinkField(3, 0, QStringLiteral("Host"), QStringLiteral("cardLinkHost"));
    m_cardLinkMux = addLinkField(3, 1, QStringLiteral("Mux"), QStringLiteral("cardLinkMux"));
    m_cardLinkTls = addLinkField(4, 0, QStringLiteral("安全策略"),
                                 QStringLiteral("cardLinkTls"));
    linkGrid->addWidget(m_cardLinkTls, 4, 1, 1, 3);
    linkLayout->addLayout(linkGrid);
    linkLayout->addStretch(1);

    // ---- Top-right: exit network and routing ----
    auto *routingCard = makeInfoCard(QStringLiteral("infoCardRouting"),
                                     QStringLiteral("出口网络与路由分流"), page);
    auto *routingLayout = static_cast<QVBoxLayout *>(routingCard->layout());

    auto *exitRow = new QHBoxLayout;
    exitRow->setSpacing(6);
    auto *exitCaption = makeFieldCaption(QStringLiteral("出口 IP"), routingCard);
    m_cardExitIp = makeFieldValue(QStringLiteral("cardExitIp"), routingCard);
    m_cardExitIp->setFont(monoDataFont(12));
    auto *refreshExit = makeIconButton(QStringLiteral("cardExitRefresh"),
                                       QStringLiteral(":/icons/refresh.svg"),
                                       QStringLiteral("重新探测出口 IP"), routingCard);
    connect(refreshExit, &QPushButton::clicked, this, &BottomSheet::exitIpRefreshRequested);
    exitRow->addWidget(exitCaption, 0);
    exitRow->addWidget(m_cardExitIp, 1);
    exitRow->addWidget(refreshExit, 0);
    routingLayout->addLayout(exitRow);

    auto *locationRow = new QHBoxLayout;
    locationRow->setSpacing(6);
    m_cardExitLocation = makeFieldValue(QStringLiteral("cardExitLocation"), routingCard);
    m_cardExitMethod = new QLabel(QStringLiteral("定位：—"), routingCard);
    m_cardExitMethod->setObjectName(QStringLiteral("cardExitMethod"));
    m_cardExitMethod->setSizePolicy(QSizePolicy::Maximum, QSizePolicy::Preferred);
    locationRow->addWidget(m_cardExitLocation, 1);
    locationRow->addWidget(m_cardExitMethod, 0);
    routingLayout->addLayout(locationRow);

    m_cardRoutingControl = new M3::SegmentedControl(routingCard);
    m_cardRoutingControl->setObjectName(QStringLiteral("sheetRoutingControl"));
    m_cardRoutingControl->addOption(QStringLiteral("规则分流"));
    m_cardRoutingControl->addOption(QStringLiteral("全局代理"));
    m_cardRoutingControl->addOption(QStringLiteral("全局直连"));
    m_cardRoutingControl->setCurrentIndex(qBound(0, 0, 2));
    connect(m_cardRoutingControl, &M3::SegmentedControl::currentChanged, this,
            [this](int mode) { emit routingModeChangeRequested(mode); });
    routingLayout->addWidget(m_cardRoutingControl, 0, Qt::AlignLeft);
    routingLayout->addStretch(1);

    // ---- Bottom-left: live rate and traffic ----
    auto *speedCard = makeInfoCard(QStringLiteral("infoCardSpeed"),
                                   QStringLiteral("实时速率与流量监控"), page);
    auto *speedLayout = static_cast<QVBoxLayout *>(speedCard->layout());
    auto *speedMetrics = new QHBoxLayout;
    speedMetrics->setSpacing(18);
    speedMetrics->addWidget(makeMetric(QStringLiteral("↓ 下行速率"),
                                       QStringLiteral("cardSpeedDown"),
                                       &m_cardSpeedDown, speedCard));
    speedMetrics->addWidget(makeMetric(QStringLiteral("↑ 上行速率"),
                                       QStringLiteral("cardSpeedUp"),
                                       &m_cardSpeedUp, speedCard));

    auto *peakColumn = new QWidget(speedCard);
    auto *peakLayout = new QVBoxLayout(peakColumn);
    peakLayout->setContentsMargins(0, 0, 0, 0);
    peakLayout->setSpacing(0);
    auto *peakCaption = new QLabel(QStringLiteral("本轮峰值"), peakColumn);
    peakCaption->setObjectName(QStringLiteral("cardSpeedCaption"));
    m_cardSpeedPeak = new QLabel(QStringLiteral("—"), peakColumn);
    m_cardSpeedPeak->setObjectName(QStringLiteral("cardSpeedPeak"));
    auto *totalCaption = new QLabel(QStringLiteral("累计流量"), peakColumn);
    totalCaption->setObjectName(QStringLiteral("cardSpeedCaption"));
    m_cardSpeedTotal = new QLabel(QStringLiteral("—"), peakColumn);
    m_cardSpeedTotal->setObjectName(QStringLiteral("cardSpeedTotal"));
    peakLayout->addWidget(peakCaption);
    peakLayout->addWidget(m_cardSpeedPeak);
    peakLayout->addWidget(totalCaption);
    peakLayout->addWidget(m_cardSpeedTotal);
    speedMetrics->addWidget(peakColumn);
    speedMetrics->addStretch(1);
    speedLayout->addLayout(speedMetrics);
    for (QLabel *metric : {m_cardSpeedDown, m_cardSpeedUp, m_cardSpeedPeak, m_cardSpeedTotal}) {
        if (metric)
            metric->setFont(monoDataFont(13));
    }

    m_cardSpeedSparkline = new SpeedSparkline(speedCard);
    m_cardSpeedSparkline->setObjectName(QStringLiteral("cardSpeedSparkline"));
    m_cardSpeedSparkline->setMinimumHeight(56);
    m_cardSpeedSparkline->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    m_cardSpeedSparkline->setDualSeries(true);
    m_cardSpeedSparkline->setGridVisible(true);
    m_cardSpeedSparkline->setSampleCapacity(60);
    m_cardSpeedSparkline->setAccentColor(QColor(0x4C, 0x8D, 0xF6));
    speedLayout->addWidget(m_cardSpeedSparkline, 1);

    // ---- Bottom-right: local inbound and runtime diagnostics ----
    auto *localCard = makeInfoCard(QStringLiteral("infoCardLocal"),
                                   QStringLiteral("本地入站与运行诊断"), page);
    auto *localLayout = static_cast<QVBoxLayout *>(localCard->layout());

    auto *inboundRow = new QHBoxLayout;
    inboundRow->setSpacing(4);
    m_cardSocks = new QLabel(QStringLiteral("SOCKS5 127.0.0.1:10808"), localCard);
    m_cardSocks->setObjectName(QStringLiteral("cardInboundSocks"));
    m_cardSocks->setFont(monoDataFont(10));
    m_cardSocks->setTextInteractionFlags(Qt::TextSelectableByMouse);
    auto *copySocks = makeIconButton(QStringLiteral("cardCopySocks"),
                                     QStringLiteral(":/icons/copy.svg"),
                                     QStringLiteral("复制 SOCKS5 地址"), localCard);
    connect(copySocks, &QPushButton::clicked, this, [this] {
        const QString endpoint = m_cardSocks->text().section(QLatin1Char(' '), -1);
        QGuiApplication::clipboard()->setText(endpoint);
        emit copied(QStringLiteral("SOCKS5 地址"));
    });
    m_cardHttp = new QLabel(QStringLiteral("HTTP 127.0.0.1:10809"), localCard);
    m_cardHttp->setObjectName(QStringLiteral("cardInboundHttp"));
    m_cardHttp->setFont(monoDataFont(10));
    m_cardHttp->setTextInteractionFlags(Qt::TextSelectableByMouse);
    auto *copyHttp = makeIconButton(QStringLiteral("cardCopyHttp"),
                                    QStringLiteral(":/icons/copy.svg"),
                                    QStringLiteral("复制 HTTP 地址"), localCard);
    connect(copyHttp, &QPushButton::clicked, this, [this] {
        const QString endpoint = m_cardHttp->text().section(QLatin1Char(' '), -1);
        QGuiApplication::clipboard()->setText(endpoint);
        emit copied(QStringLiteral("HTTP 地址"));
    });
    m_cardListenScope = new QLabel(QStringLiteral("仅本机"), localCard);
    m_cardListenScope->setObjectName(QStringLiteral("cardListenScope"));
    m_cardListenScope->setSizePolicy(QSizePolicy::Maximum, QSizePolicy::Preferred);

    inboundRow->addWidget(m_cardSocks, 0);
    inboundRow->addWidget(copySocks, 0);
    inboundRow->addSpacing(8);
    inboundRow->addWidget(m_cardHttp, 0);
    inboundRow->addWidget(copyHttp, 0);
    inboundRow->addStretch(1);
    inboundRow->addWidget(m_cardListenScope, 0);
    localLayout->addLayout(inboundRow);

    auto *coreRow = new QHBoxLayout;
    coreRow->setSpacing(6);
    m_cardCore = new M3::ElidedLabel(QStringLiteral("核心：未检测到"), localCard);
    m_cardCore->setObjectName(QStringLiteral("cardCorePath"));
    m_cardCore->setFont(monoDataFont(10));
    m_cardCoreRuntime = new QLabel(QStringLiteral("PID — · —"), localCard);
    m_cardCoreRuntime->setObjectName(QStringLiteral("cardCoreRuntime"));
    m_cardCoreRuntime->setFont(monoDataFont(10));
    m_cardCoreRuntime->setSizePolicy(QSizePolicy::Maximum, QSizePolicy::Preferred);
    m_cardProxyState = new QLabel(QStringLiteral("系统代理：未接管"), localCard);
    m_cardProxyState->setObjectName(QStringLiteral("cardProxyState"));
    m_cardProxyState->setSizePolicy(QSizePolicy::Maximum, QSizePolicy::Preferred);
    coreRow->addWidget(m_cardCore, 1);
    coreRow->addWidget(m_cardCoreRuntime, 0);
    coreRow->addSpacing(6);
    coreRow->addWidget(m_cardProxyState, 0);
    localLayout->addLayout(coreRow);

    auto *actionRow = new QHBoxLayout;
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
    actionRow->addWidget(copyEnv, 0);
    actionRow->addWidget(viewConfig, 0);
    actionRow->addStretch(1);
    localLayout->addLayout(actionRow);

    grid->addWidget(linkCard, 0, 0);
    grid->addWidget(routingCard, 0, 1);
    grid->addWidget(speedCard, 1, 0);
    grid->addWidget(localCard, 1, 1);
    grid->setRowStretch(0, 1);
    grid->setRowStretch(1, 1);
    layout->addLayout(grid, 1);

    return page;
}

void BottomSheet::setContentWidget(QWidget *widget)
{
    if (!widget)
        return;
    m_stack->addWidget(widget);

    // Measure the real content height after the first layout pass. Reading
    // sizeHint() immediately after addWidget() returns a stale value.
    QMetaObject::invokeMethod(this, [this] {
        refreshContentHeight();
    }, Qt::QueuedConnection);
}

void BottomSheet::refreshContentHeight()
{
    if (m_stack == nullptr)
        return;
    const int h = m_stack->sizeHint().height();
    if (h <= 0 || h == m_contentHeight)
        return;
    m_contentHeight = h;
    if ((m_snap == Snap::Expanded || m_snap == Snap::Half) && !m_dragging
        && m_animation->state() != QAbstractAnimation::Running) {
        applyPixelHeight(heightForSnap(m_snap));
    }
}

void BottomSheet::setContentIndex(int index)
{
    if (index < 0 || index >= m_stack->count())
        return;
    const int previous = m_stack->currentIndex();
    m_stack->setCurrentIndex(index);
    if (previous != index) {
        fadeInContent();
        QMetaObject::invokeMethod(this, [this] {
            if (!m_stack || m_dragging)
                return;
            m_contentHeight = qMax(0, m_stack->sizeHint().height());
            if (m_snap != Snap::Collapsed
                && m_animation->state() != QAbstractAnimation::Running) {
                applyPixelHeight(heightForSnap(m_snap));
            }
        }, Qt::QueuedConnection);
    }
}

int BottomSheet::contentCount() const
{
    return m_stack->count();
}

void BottomSheet::setSummaryText(const QString &text)
{
    if (m_summary)
        m_summary->setText(text);
}

void BottomSheet::setSummaryDetail(const QString &text)
{
    if (m_summaryMeta)
        m_summaryMeta->setText(text.isEmpty() ? QStringLiteral("—") : text);
}

void BottomSheet::setProtocolText(const QString &protocol)
{
    if (m_protocol)
        m_protocol->setText(protocol.trimmed());
}

void BottomSheet::setSummaryRegion(const QString &regionCode)
{
    if (m_summaryFlag)
        m_summaryFlag->setText(countryFlag(regionCode));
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
        }
    }
    if (m_summaryRouting)
        m_summaryRouting->setText(routingMode.isEmpty() ? QStringLiteral("规则分流")
                                                        : routingMode);
}

void BottomSheet::setConnectionInfo(const QString &ip, const QString &regionCode)
{
    const QString shownIp = ip.trimmed().isEmpty() ? QStringLiteral("—") : ip;
    if (m_connectionIp) {
        m_connectionIp->setText(shownIp);
        m_connectionIp->setToolTip(ip.trimmed().isEmpty()
                                       ? QStringLiteral("尚未获得连接 IP")
                                       : QStringLiteral("当前连接使用的 IP：%1").arg(ip));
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
        m_summaryStatus->setProperty("connected", false);
        m_summaryStatus->style()->unpolish(m_summaryStatus);
        m_summaryStatus->style()->polish(m_summaryStatus);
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
    }
    if (m_cardExitIp)
        m_cardExitIp->setText(QStringLiteral("本地直连"));
    if (m_cardExitLocation)
        m_cardExitLocation->setText(QStringLiteral("—"));
}

void BottomSheet::setLatencyText(const QString &text)
{
    const QString shown = text.trimmed().isEmpty() ? QStringLiteral("—") : text.trimmed();
    if (m_connectionLatency)
        m_connectionLatency->setText(shown);
    if (m_ipBarLatency) {
        const bool available = shown != QStringLiteral("—");
        m_ipBarLatency->setText(shown);
        m_ipBarLatency->setProperty("available", available);
        m_ipBarLatency->style()->unpolish(m_ipBarLatency);
        m_ipBarLatency->style()->polish(m_ipBarLatency);
    }
    if (m_detailLatency)
        m_detailLatency->setText(shown);
}

void BottomSheet::setIpBarData(const QString &regionCode, const QString &ip,
                               const QString &location, const QString &latency)
{
    if (m_ipBarRegion)
        m_ipBarRegion->setRegion(regionCode);
    setSummaryRegion(regionCode);
    setLatencyText(latency);
    setExitInfo(ip, location, m_cardExitMethod ? m_cardExitMethod->text() : QString());
}

void BottomSheet::setOverviewNode(const QString &name, const QString &protocol)
{
    if (m_ipBarNode)
        m_ipBarNode->setText(name.trimmed().isEmpty() ? QStringLiteral("未选择节点")
                                                       : name.trimmed());
    if (m_ipBarProtocol) {
        const QString shown = protocol.trimmed().toUpper();
        m_ipBarProtocol->setText(shown);
        m_ipBarProtocol->setVisible(!shown.isEmpty());
    }
}

void BottomSheet::setOverviewTransport(const QString &transport)
{
    if (m_ipBarTransport)
        m_ipBarTransport->setText(orDash(transport));
}

void BottomSheet::setOverviewSecurity(const QString &security)
{
    if (m_ipBarSecurity)
        m_ipBarSecurity->setText(orDash(security));
}

void BottomSheet::setConnectionPhase(int phase)
{
    if (m_ipBarRegion)
        m_ipBarRegion->setPhase(phase);
}

void BottomSheet::setLinkDetails(const QString &server, const QString &port, const QString &flow,
                                 const QString &fingerprint, const QString &sni,
                                 const QString &path, const QString &host, bool mux,
                                 bool allowInsecure)
{
    m_serverFull = server.trimmed();
    m_serverMasked = m_serverFull;
    if (m_serverFull.size() > 8) {
        const int keep = qMax(3, m_serverFull.size() / 3);
        m_serverMasked = m_serverFull.left(keep) + QStringLiteral("***")
                         + m_serverFull.right(keep);
    }
    if (m_cardLinkServer) {
        m_cardLinkServer->setText(m_serverMaskedState ? m_serverMasked : m_serverFull);
        m_cardLinkServer->setToolTip(m_serverFull);
    }
    if (m_cardLinkPort)
        m_cardLinkPort->setText(orDash(port));
    if (m_cardLinkFlow)
        m_cardLinkFlow->setText(orDash(flow));
    if (m_cardLinkFingerprint)
        m_cardLinkFingerprint->setText(orDash(fingerprint));
    if (m_cardLinkSni)
        m_cardLinkSni->setText(orDash(sni));
    if (m_cardLinkPath)
        m_cardLinkPath->setText(orDash(path));
    if (m_cardLinkHost)
        m_cardLinkHost->setText(orDash(host));
    if (m_cardLinkMux)
        m_cardLinkMux->setText(mux ? QStringLiteral("开启") : QStringLiteral("关闭"));
    if (m_cardLinkTls)
        m_cardLinkTls->setText(allowInsecure ? QStringLiteral("允许不安全（allowInsecure）")
                                             : QStringLiteral("严格校验（allowInsecure 关）"));
}

void BottomSheet::setExitInfo(const QString &ip, const QString &location,
                              const QString &method)
{
    if (m_cardExitIp) {
        const QString shown = (ip.trimmed().isEmpty() || ip.trimmed() == QStringLiteral("—"))
                                  ? QStringLiteral("本地直连")
                                  : ip.trimmed();
        m_cardExitIp->setText(shown);
        m_cardExitIp->setToolTip(shown);
    }
    if (m_cardExitLocation) {
        const QString shown = (location.trimmed().isEmpty()
                               || location.trimmed() == QStringLiteral("本地直连"))
                                  ? QStringLiteral("—")
                                  : location.trimmed();
        m_cardExitLocation->setText(shown);
        m_cardExitLocation->setToolTip(shown);
    }
    if (m_cardExitMethod) {
        QString methodText = method.trimmed();
        if (methodText.startsWith(QStringLiteral("定位：")))
            methodText = methodText.mid(3);
        if (methodText.isEmpty() || methodText == QStringLiteral("—"))
            methodText = QStringLiteral("—");
        m_cardExitMethod->setText(QStringLiteral("定位：%1").arg(methodText));
    }
}

void BottomSheet::setRoutingMode(int mode)
{
    if (m_cardRoutingControl)
        m_cardRoutingControl->setCurrentIndex(qBound(0, mode, 2));
}

void BottomSheet::setInboundInfo(int socksPort, int httpPort, bool allowLan)
{
    if (m_cardSocks)
        m_cardSocks->setText(QStringLiteral("SOCKS5 127.0.0.1:%1").arg(socksPort));
    if (m_cardHttp)
        m_cardHttp->setText(QStringLiteral("HTTP 127.0.0.1:%1").arg(httpPort));
    if (m_cardListenScope) {
        m_cardListenScope->setText(allowLan ? QStringLiteral("局域网 0.0.0.0")
                                            : QStringLiteral("仅本机"));
    }
}

void BottomSheet::setCoreRuntime(const QString &corePath, const QString &version, int pid,
                                 const QString &uptime, bool proxyActive)
{
    if (m_cardCore) {
        if (corePath.trimmed().isEmpty()) {
            m_cardCore->setText(QStringLiteral("核心：未检测到"));
            m_cardCore->setToolTip(QString());
        } else {
            const QString versionText = version.trimmed().isEmpty()
                                            ? QString()
                                            : QStringLiteral(" · %1").arg(version.trimmed());
            m_cardCore->setText(QStringLiteral("核心：%1%2").arg(corePath, versionText));
            m_cardCore->setToolTip(corePath);
        }
    }
    if (m_cardCoreRuntime) {
        if (pid > 0)
            m_cardCoreRuntime->setText(QStringLiteral("PID %1 · %2").arg(pid).arg(orDash(uptime)));
        else
            m_cardCoreRuntime->setText(QStringLiteral("PID — · —"));
    }
    if (m_cardProxyState) {
        m_cardProxyState->setText(proxyActive ? QStringLiteral("系统代理：已接管")
                                              : QStringLiteral("系统代理：未接管"));
    }
}

void BottomSheet::setTerminalProxyCommand(const QString &command)
{
    m_terminalProxyCommand = command;
}

void BottomSheet::setSpeedMetrics(const QString &down, const QString &up, const QString &peak,
                                  const QString &total)
{
    if (m_cardSpeedDown)
        m_cardSpeedDown->setText(orDash(down));
    if (m_cardSpeedUp)
        m_cardSpeedUp->setText(orDash(up));
    if (m_cardSpeedPeak)
        m_cardSpeedPeak->setText(orDash(peak));
    if (m_cardSpeedTotal)
        m_cardSpeedTotal->setText(orDash(total));
}

void BottomSheet::setSpeedText(const QString &text)
{
    if (m_speed)
        m_speed->setText(text.trimmed().isEmpty() ? QStringLiteral("—") : text);
}

void BottomSheet::setSparklineAccent(const QColor &color)
{
    if (auto *spark = qobject_cast<SpeedSparkline *>(m_sparkline))
        spark->setAccentColor(color);
    if (m_cardSpeedSparkline)
        m_cardSpeedSparkline->setAccentColor(color);
}

void BottomSheet::setSparklineRunning(bool running)
{
    if (auto *spark = qobject_cast<SpeedSparkline *>(m_sparkline))
        spark->setRunning(running);
    if (m_cardSpeedSparkline)
        m_cardSpeedSparkline->setRunning(running);
}

void BottomSheet::pushSpeedSample(double bytesPerSecond)
{
    pushSpeedSamples(bytesPerSecond, 0.0);
}

void BottomSheet::pushSpeedSamples(double downBytesPerSecond, double upBytesPerSecond)
{
    if (auto *spark = qobject_cast<SpeedSparkline *>(m_sparkline))
        spark->pushSamples(downBytesPerSecond, upBytesPerSecond);
    if (m_cardSpeedSparkline)
        m_cardSpeedSparkline->pushSamples(downBytesPerSecond, upBytesPerSecond);
}

void BottomSheet::clearSpeedSamples()
{
    if (auto *spark = qobject_cast<SpeedSparkline *>(m_sparkline))
        spark->clearSamples();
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

    auto *layout = new QVBoxLayout(m_detailPage);
    layout->setContentsMargins(0, 4, 0, 0);
    layout->setSpacing(10);

    auto *head = new QHBoxLayout;
    head->setSpacing(8);

    auto *back = new QPushButton(m_detailPage);
    back->setObjectName(QStringLiteral("ipDetailBack"));
    back->setText(QString());
    back->setToolTip(QStringLiteral("返回概览"));
    back->setProperty("iconOnly", true);
    back->setFixedSize(40, 40);
    back->setCursor(Qt::PointingHandCursor);
    back->setIcon(themedIcon(QStringLiteral(":/icons/arrow-back.svg"),
                             Theme::palette().onSurfaceVariant, 20));
    back->setIconSize(QSize(20, 20));
    connect(back, &QPushButton::clicked, this, &BottomSheet::showMainExpanded);
    head->addWidget(back);

    auto *title = new QLabel(QStringLiteral("IP 详情"), m_detailPage);
    title->setObjectName(QStringLiteral("ipDetailTitle"));
    head->addWidget(title);
    head->addStretch(1);
    layout->addLayout(head);

    auto *grid = new QGridLayout;
    grid->setHorizontalSpacing(12);
    grid->setVerticalSpacing(8);
    grid->setColumnStretch(0, 1);
    grid->setColumnStretch(1, 1);
    grid->addWidget(makeDetailField(m_detailPage, QStringLiteral("当前 IP"),
                                    QStringLiteral("ipDetailIp"), QStringLiteral("—"),
                                    &m_detailIp), 0, 0);
    grid->addWidget(makeDetailField(m_detailPage, QStringLiteral("归属地"),
                                    QStringLiteral("ipDetailLocation"), QStringLiteral("未连接"),
                                    &m_detailLocation), 0, 1);
    grid->addWidget(makeDetailField(m_detailPage, QStringLiteral("运营商 / ASN"),
                                    QStringLiteral("ipDetailIsp"), QStringLiteral("—"),
                                    &m_detailIsp), 1, 0);
    grid->addWidget(makeDetailField(m_detailPage, QStringLiteral("延迟"),
                                    QStringLiteral("ipDetailLatency"), QStringLiteral("—"),
                                    &m_detailLatency), 1, 1);
    grid->addWidget(makeDetailField(m_detailPage, QStringLiteral("跳数"),
                                    QStringLiteral("ipDetailHopCount"), QStringLiteral("—"),
                                    &m_detailHopCount), 2, 0);
    layout->addLayout(grid);

    auto *actions = new QHBoxLayout;
    actions->setSpacing(10);

    m_routeTestButton = new M3::PillButton(QStringLiteral("测试当前线路"), m_detailPage);
    m_routeTestButton->setObjectName(QStringLiteral("routeTestButton"));
    m_routeTestButton->setButtonSize(M3::ButtonSize::Medium);
    m_routeTestButton->setVariant(M3::ButtonVariant::Tonal);
    connect(m_routeTestButton, &QPushButton::clicked, this, &BottomSheet::routeTestRequested);
    actions->addWidget(m_routeTestButton, 0);

    auto *hopSwitchLabel = new QLabel(QStringLiteral("显示跳点连线"), m_detailPage);
    hopSwitchLabel->setObjectName(QStringLiteral("showHopRouteLabel"));
    hopSwitchLabel->setAttribute(Qt::WA_TransparentForMouseEvents, true);
    actions->addWidget(hopSwitchLabel, 0);

    m_showHopSwitch = new M3::Switch(m_detailPage);
    m_showHopSwitch->setObjectName(QStringLiteral("showHopRouteSwitch"));
    m_showHopSwitch->setChecked(false);
    connect(m_showHopSwitch, &QAbstractButton::toggled, this, &BottomSheet::showHopRouteChanged);
    actions->addWidget(m_showHopSwitch, 0);
    actions->addStretch(1);
    layout->addLayout(actions);

    m_routeStatus = new QLabel(QStringLiteral("尚未测试当前线路"), m_detailPage);
    m_routeStatus->setObjectName(QStringLiteral("routeStatusLabel"));
    m_routeStatus->setWordWrap(true);
    layout->addWidget(m_routeStatus);

    m_hopList = new QListWidget(m_detailPage);
    m_hopList->setObjectName(QStringLiteral("hopList"));
    m_hopList->setFrameShape(QFrame::NoFrame);
    m_hopList->setSelectionMode(QAbstractItemView::NoSelection);
    m_hopList->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_hopList->setMinimumHeight(120);
    m_hopList->setItemDelegate(new M3::ListCardDelegate(m_hopList));
    m_hopList->setVisible(false);
    layout->addWidget(m_hopList, 1);
}

void BottomSheet::ensureDetailPageInstalled()
{
    if (m_detailPage == nullptr)
        buildDetailPage();
    if (m_stack == nullptr || m_stack->indexOf(m_detailPage) != -1)
        return;

    m_stack->addWidget(m_detailPage);
    QMetaObject::invokeMethod(this, [this] {
        refreshContentHeight();
    }, Qt::QueuedConnection);
}

void BottomSheet::showIpDetail()
{
    ensureDetailPageInstalled();
    if (m_stack == nullptr || m_detailPage == nullptr)
        return;
    const int index = m_stack->indexOf(m_detailPage);
    if (index >= 0)
        m_stack->setCurrentIndex(index);
}

void BottomSheet::showMainExpanded()
{
    if (m_stack != nullptr && m_stack->count() > 0)
        m_stack->setCurrentIndex(0);
}

void BottomSheet::setIpDetailData(const QString &ip, const QString &location, const QString &isp,
                                  const QString &latency, const QString &hopCount)
{
    const auto dash = [](const QString &value) {
        return value.trimmed().isEmpty() ? QStringLiteral("—") : value.trimmed();
    };
    if (m_detailIp) {
        m_detailIp->setText(dash(ip));
        m_detailIp->setToolTip(dash(ip));
    }
    if (m_detailLocation)
        m_detailLocation->setText(location.trimmed().isEmpty() ? QStringLiteral("未连接")
                                                               : location);
    if (m_detailIsp)
        m_detailIsp->setText(dash(isp));
    if (m_detailLatency)
        m_detailLatency->setText(dash(latency));
    if (m_detailHopCount)
        m_detailHopCount->setText(dash(hopCount));
}

void BottomSheet::clearIpDetail()
{
    if (m_detailIp) {
        m_detailIp->setText(QStringLiteral("—"));
        m_detailIp->setToolTip(QStringLiteral("未连接"));
    }
    if (m_detailLocation)
        m_detailLocation->setText(QStringLiteral("未连接"));
    if (m_detailIsp)
        m_detailIsp->setText(QStringLiteral("—"));
    if (m_detailLatency)
        m_detailLatency->setText(QStringLiteral("—"));
    if (m_detailHopCount)
        m_detailHopCount->setText(QStringLiteral("—"));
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
    QSignalBlocker blocker(m_showHopSwitch);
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
        m_hopList->addItem(line);
    }
    m_hopList->setVisible(!hops.isEmpty());
}

void BottomSheet::clearRouteHops()
{
    if (m_hopList == nullptr)
        return;
    m_hopList->clear();
    m_hopList->setVisible(false);
}

int BottomSheet::heightForSnap(Snap snap) const
{
    const int host = parentWidget() ? parentWidget()->height() : height();
    const QMargins margins = layout() ? layout()->contentsMargins() : QMargins(24, 26, 24, 12);
    const int rootSpacing = layout() ? layout()->spacing() : 8;
    const int chrome = margins.top() + margins.bottom() + rootSpacing * 2
                       + kIpBarHeight + kControlStripHeight;
    switch (snap) {
    case Snap::Collapsed:
        return kCollapsedHeight;
    case Snap::Half: {
        const int contentH = m_contentHeight > 0 ? m_contentHeight : qRound(host * 0.40);
        const int cap = qMax(kCollapsedHeight, qRound(host * 0.55));
        const int wanted = qMax(qRound(host * 0.40), contentH + chrome);
        return qBound(kCollapsedHeight, wanted, cap);
    }
    case Snap::Expanded: {
        const int contentH = m_contentHeight > 0 ? m_contentHeight : qRound(host * 0.40);
        const int wanted = contentH + chrome + kExpandedPadding;
        const int cap = qMax(kCollapsedHeight, qRound(host * 0.65));
        return qBound(qMin(300, cap), wanted, cap);
    }
    }
    return kCollapsedHeight;
}

void BottomSheet::setSnap(Snap snap, bool animate)
{
    m_snap = snap;
    syncHeaderMode();
    const int target = heightForSnap(snap);
    if (animate) {
        animateTo(target);
    } else {
        applyPixelHeight(target);
    }
    emit snapChanged(snap);
}

void BottomSheet::setSheetHeight(int px)
{
    applyPixelHeight(px);
}

void BottomSheet::applyPixelHeight(int px)
{
    const int host = parentWidget() ? parentWidget()->height() : height();
    const int maxH = qMax(kCollapsedHeight, qRound(host * 0.65));
    const int h = qBound(kCollapsedHeight, px, maxH);
    m_targetHeight = h;

    syncHeaderMode();
    resize(width(), h);
    syncStackVisibility();

    if (m_controlHost)
        m_controlHost->setVisible(h > kCollapsedHeight + 8);

    emit heightChanged(h);
}

void BottomSheet::animateTo(int targetHeight)
{
    if (m_animation->state() == QAbstractAnimation::Running)
        m_animation->stop();

    m_dragging = false;
    m_animation->setDuration(Motion::duration(320));
    m_animation->setEasingCurve(QEasingCurve::OutCubic);
    m_animation->setStartValue(height());
    m_animation->setEndValue(targetHeight);
    m_animation->start();
}

void BottomSheet::syncGeometry()
{
    if (m_inSyncGeometry)
        return;
    m_inSyncGeometry = true;

    if (!m_dragging && m_animation->state() != QAbstractAnimation::Running)
        applyPixelHeight(heightForSnap(m_snap));

    m_inSyncGeometry = false;
}

void BottomSheet::syncStackVisibility()
{
    if (!m_stack)
        return;
    const bool showContent = (m_targetHeight > kCollapsedHeight + 8);
    if (showContent) {
        m_stack->setMaximumHeight(QWIDGETSIZE_MAX);
        const bool justShown = !m_stack->isVisible();
        if (justShown)
            m_stack->setVisible(true);
        if (justShown || m_fadingOutContent) {
            m_fadingOutContent = false;
            fadeInContent();
        }
        return;
    }

    // Collapsing must release the layout space before the fade completes;
    // otherwise the content's minimum height squeezes the summary row.
    m_stack->setMaximumHeight(0);
    if (!m_stack->isHidden() && !m_fadingOutContent)
        fadeOutContent();
}

void BottomSheet::clearContentFade()
{
    if (m_contentFadeAnim) {
        m_contentFadeAnim->stop();
        m_contentFadeAnim->deleteLater();
        m_contentFadeAnim = nullptr;
    }
    if (m_contentFadeEffect && m_stack && m_stack->graphicsEffect() == m_contentFadeEffect)
        m_stack->setGraphicsEffect(nullptr);
    m_contentFadeEffect = nullptr;
}

void BottomSheet::fadeInContent()
{
    m_fadingOutContent = false;
    clearContentFade();

    if (!m_stack || !m_stack->isVisible() || !Motion::enabled())
        return;

    auto *effect = new QGraphicsOpacityEffect(m_stack);
    effect->setOpacity(0.0);
    m_stack->setGraphicsEffect(effect);

    auto *anim = new QVariantAnimation(this);
    anim->setStartValue(0.0);
    anim->setEndValue(1.0);
    anim->setDuration(Motion::duration(180));
    anim->setEasingCurve(QEasingCurve::OutCubic);

    m_contentFadeEffect = effect;
    m_contentFadeAnim = anim;

    connect(anim, &QVariantAnimation::valueChanged, this, [this](const QVariant &v) {
        if (m_contentFadeEffect)
            m_contentFadeEffect->setOpacity(v.toReal());
    });
    connect(anim, &QVariantAnimation::finished, this, [this] {
        if (m_contentFadeEffect && m_stack->graphicsEffect() == m_contentFadeEffect)
            m_stack->setGraphicsEffect(nullptr);
        m_contentFadeEffect = nullptr;
        if (m_contentFadeAnim) {
            m_contentFadeAnim->deleteLater();
            m_contentFadeAnim = nullptr;
        }
    });
    anim->start();
}

void BottomSheet::fadeOutContent()
{
    if (!m_stack)
        return;
    m_fadingOutContent = true;
    clearContentFade();

    if (!m_stack->isVisible() || !Motion::enabled()) {
        m_stack->setVisible(false);
        m_fadingOutContent = false;
        return;
    }

    auto *effect = new QGraphicsOpacityEffect(m_stack);
    effect->setOpacity(1.0);
    m_stack->setGraphicsEffect(effect);

    auto *anim = new QVariantAnimation(this);
    anim->setStartValue(1.0);
    anim->setEndValue(0.0);
    anim->setDuration(Motion::duration(150));
    anim->setEasingCurve(QEasingCurve::OutCubic);

    m_contentFadeEffect = effect;
    m_contentFadeAnim = anim;

    connect(anim, &QVariantAnimation::valueChanged, this, [this](const QVariant &v) {
        if (m_contentFadeEffect)
            m_contentFadeEffect->setOpacity(v.toReal());
    });
    connect(anim, &QVariantAnimation::finished, this, [this] {
        if (m_contentFadeEffect && m_stack->graphicsEffect() == m_contentFadeEffect)
            m_stack->setGraphicsEffect(nullptr);
        m_contentFadeEffect = nullptr;
        if (m_contentFadeAnim) {
            m_contentFadeAnim->deleteLater();
            m_contentFadeAnim = nullptr;
        }
        m_fadingOutContent = false;
        m_stack->setVisible(false);
    });
    anim->start();
}

void BottomSheet::syncHeaderMode()
{
    if (m_headerStack == nullptr || m_summaryRow == nullptr || m_ipBar == nullptr)
        return;

    const bool showSummary = (m_snap == Snap::Collapsed)
                             || (m_targetHeight <= kCollapsedHeight + 8);
    QWidget *wanted = showSummary ? m_summaryRow : m_ipBar;
    if (m_headerShowsSummary == showSummary && m_headerStack->currentWidget() == wanted)
        return;

    m_headerShowsSummary = showSummary;
    m_headerStack->setCurrentWidget(wanted);
    if (m_collapseButton)
        m_collapseButton->setVisible(!showSummary);

    if (m_header == nullptr)
        return;
    if (showSummary) {
        m_headerStack->setFixedHeight(64);
        m_header->setMinimumHeight(0);
        m_header->setMaximumHeight(QWIDGETSIZE_MAX);
    } else {
        m_headerStack->setFixedHeight(kIpBarHeight);
        m_header->setFixedHeight(kIpBarHeight);
    }
}

bool BottomSheet::isInDragZone(const QPoint &pos) const
{
    return pos.y() >= 0 && pos.y() <= kDragZoneHeight;
}

void BottomSheet::updateCursorFor(const QPoint &pos)
{
    setCursor(isInDragZone(pos) ? Qt::SizeVerCursor : Qt::ArrowCursor);
}

void BottomSheet::mousePressEvent(QMouseEvent *event)
{
    if (event->button() == Qt::LeftButton && isInDragZone(event->pos())) {
        m_dragging = true;
        m_dragMoved = false;
        m_dragStartY = event->globalPosition().toPoint().y();
        m_dragStartHeight = height();
        if (m_animation->state() == QAbstractAnimation::Running)
            m_animation->stop();
        setCursor(Qt::SizeVerCursor);
        emit dragStarted();
        event->accept();
        return;
    }
    QWidget::mousePressEvent(event);
}

void BottomSheet::mouseMoveEvent(QMouseEvent *event)
{
    if (m_dragging) {
        const int delta = m_dragStartY - event->globalPosition().toPoint().y();
        if (qAbs(delta) > 4)
            m_dragMoved = true;
        applyPixelHeight(m_dragStartHeight + delta);
        setCursor(Qt::SizeVerCursor);
        event->accept();
        return;
    }

    const bool hovered = isInDragZone(event->pos());
    if (hovered != m_handleHovered) {
        m_handleHovered = hovered;
        update();
    }
    updateCursorFor(event->pos());
    QWidget::mouseMoveEvent(event);
}

void BottomSheet::mouseReleaseEvent(QMouseEvent *event)
{
    if (m_dragging && event->button() == Qt::LeftButton) {
        m_dragging = false;
        updateCursorFor(event->pos());

        if (!m_dragMoved) {
            setSnap(m_snap == Snap::Collapsed ? Snap::Half : Snap::Collapsed, /*animate=*/true);
            emit dragFinished();
            event->accept();
            return;
        }

        const int current = height();
        Snap best = Snap::Collapsed;
        int bestDist = qAbs(current - heightForSnap(Snap::Collapsed));
        for (Snap candidate : {Snap::Half, Snap::Expanded}) {
            const int dist = qAbs(current - heightForSnap(candidate));
            if (dist < bestDist) {
                best = candidate;
                bestDist = dist;
            }
        }

        m_snap = best;
        animateTo(heightForSnap(best));
        emit dragFinished();
        emit snapChanged(best);
        event->accept();
        return;
    }
    QWidget::mouseReleaseEvent(event);
}

void BottomSheet::wheelEvent(QWheelEvent *event)
{
    const int delta = event->angleDelta().y();
    if (delta == 0) {
        event->ignore();
        return;
    }

    const Snap current = m_snap;
    Snap next = current;

    if (delta < 0) {
        if (current == Snap::Expanded)
            next = Snap::Half;
        else if (current == Snap::Half)
            next = Snap::Collapsed;
    } else {
        if (current == Snap::Collapsed)
            next = Snap::Half;
        else if (current == Snap::Half)
            next = Snap::Expanded;
    }

    if (next == current) {
        event->ignore();
        return;
    }

    setSnap(next, true);
    event->accept();
}

void BottomSheet::mouseDoubleClickEvent(QMouseEvent *event)
{
    if (event->button() == Qt::LeftButton && isInDragZone(event->pos())) {
        Snap next = Snap::Half;
        switch (m_snap) {
        case Snap::Collapsed:
            next = Snap::Half;
            break;
        case Snap::Half:
            next = Snap::Expanded;
            break;
        case Snap::Expanded:
            next = Snap::Collapsed;
            break;
        }
        setSnap(next);
        event->accept();
        return;
    }
    QWidget::mouseDoubleClickEvent(event);
}

void BottomSheet::keyPressEvent(QKeyEvent *event)
{
    if (event->key() == Qt::Key_Escape) {
        setSnap(Snap::Collapsed);
        event->accept();
        return;
    }
    QWidget::keyPressEvent(event);
}

void BottomSheet::leaveEvent(QEvent *event)
{
    if (!m_dragging)
        setCursor(Qt::ArrowCursor);
    if (m_handleHovered) {
        m_handleHovered = false;
        update();
    }
    QWidget::leaveEvent(event);
}

void BottomSheet::resizeEvent(QResizeEvent *event)
{
    QWidget::resizeEvent(event);
    // Geometry is written by applyPixelHeight(); do not re-enter it here.
    syncStackVisibility();
}

bool BottomSheet::eventFilter(QObject *watched, QEvent *event)
{
    // Server value: click toggles between masked and full text.
    if (watched == m_cardLinkServer && event->type() == QEvent::MouseButtonRelease) {
        auto *source = static_cast<QMouseEvent *>(event);
        if (source->button() == Qt::LeftButton && !m_serverFull.isEmpty()) {
            m_serverMaskedState = !m_serverMaskedState;
            m_cardLinkServer->setText(m_serverMaskedState ? m_serverMasked : m_serverFull);
            event->accept();
            return true;
        }
    }

    if (watched == m_headerStack && event->type() == QEvent::Resize) {
        QMetaObject::invokeMethod(this, [this] {
            if (m_headerStack == nullptr || m_summaryRow == nullptr)
                return;
            m_summaryRow->setGeometry(QRect(QPoint(0, 0), m_headerStack->size()));
            activateLayoutTree(m_summaryRow);
        }, Qt::QueuedConnection);
        return false;
    }

    if (watched == m_ipBar) {
        switch (event->type()) {
        case QEvent::MouseButtonPress: {
            auto *source = static_cast<QMouseEvent *>(event);
            if (source->button() != Qt::LeftButton)
                break;
            m_ipBarPressed = true;
            m_ipBarPressGlobal = source->globalPosition().toPoint();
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
            auto *source = static_cast<QMouseEvent *>(event);
            if (!m_ipBarPressed || source->button() != Qt::LeftButton)
                break;
            m_ipBarPressed = false;
            const QPoint moved = source->globalPosition().toPoint() - m_ipBarPressGlobal;
            if (moved.manhattanLength() < 6)
                emit ipBarClicked();
            event->accept();
            return true;
        }
        case QEvent::MouseButtonDblClick:
            event->accept();
            return true;
        case QEvent::Wheel: {
            auto *source = static_cast<QWheelEvent *>(event);
            QWheelEvent translated(source->position(),
                                   source->globalPosition(),
                                   source->pixelDelta(),
                                   source->angleDelta(),
                                   source->buttons(),
                                   source->modifiers(),
                                   source->phase(),
                                   source->inverted());
            wheelEvent(&translated);
            return translated.isAccepted();
        }
        default:
            break;
        }
    }

    const bool isSummaryBlock = (watched == m_nodeBlock || watched == m_ipBlock
                                 || watched == m_speedBlock);
    if (isSummaryBlock) {
        switch (event->type()) {
        case QEvent::MouseButtonPress: {
            auto *source = static_cast<QMouseEvent *>(event);
            if (source->button() != Qt::LeftButton)
                break;
            m_blockPressed = true;
            m_blockDragging = false;
            m_blockPressGlobal = source->globalPosition().toPoint();
            event->accept();
            return true;
        }
        case QEvent::MouseMove: {
            if (!m_blockPressed)
                break;
            auto *source = static_cast<QMouseEvent *>(event);
            const QPoint now = source->globalPosition().toPoint();
            if (!m_blockDragging) {
                if ((now - m_blockPressGlobal).manhattanLength() < 4) {
                    event->accept();
                    return true;
                }
                m_blockDragging = true;
                m_dragging = true;
                m_dragStartY = m_blockPressGlobal.y();
                m_dragStartHeight = height();
                if (m_animation->state() == QAbstractAnimation::Running)
                    m_animation->stop();
                setCursor(Qt::SizeVerCursor);
                emit dragStarted();
            }
            applyPixelHeight(m_dragStartHeight + (m_dragStartY - now.y()));
            event->accept();
            return true;
        }
        case QEvent::MouseButtonRelease: {
            if (!m_blockPressed)
                break;
            auto *source = static_cast<QMouseEvent *>(event);
            const bool wasDragging = m_blockDragging;
            m_blockPressed = false;
            m_blockDragging = false;
            if (wasDragging) {
                QMouseEvent translated(QEvent::MouseButtonRelease,
                                       mapFromGlobal(source->globalPosition()),
                                       source->globalPosition(),
                                       source->button(), source->buttons(), source->modifiers());
                mouseReleaseEvent(&translated);
            } else if (watched == m_nodeBlock) {
                emit summaryNodeClicked();
            } else if (watched == m_ipBlock) {
                emit summaryIpBlockClicked();
            }
            event->accept();
            return true;
        }
        case QEvent::MouseButtonDblClick:
            if (watched == m_nodeBlock) {
                emit summaryNodeClicked();
                event->accept();
                return true;
            }
            if (watched == m_ipBlock) {
                emit summaryIpBlockClicked();
                event->accept();
                return true;
            }
            break;
        case QEvent::Wheel: {
            auto *source = static_cast<QWheelEvent *>(event);
            QWheelEvent translated(source->position(),
                                   source->globalPosition(),
                                   source->pixelDelta(),
                                   source->angleDelta(),
                                   source->buttons(),
                                   source->modifiers(),
                                   source->phase(),
                                   source->inverted());
            wheelEvent(&translated);
            return translated.isAccepted();
        }
        default:
            break;
        }
    }

    if (watched == m_header || watched == m_headerStack || watched == m_summaryRow
        || watched == m_actionHost) {
        switch (event->type()) {
        case QEvent::MouseButtonPress:
        case QEvent::MouseMove:
        case QEvent::MouseButtonRelease:
        case QEvent::MouseButtonDblClick: {
            auto *source = static_cast<QMouseEvent *>(event);
            QMouseEvent translated(source->type(),
                                   mapFromGlobal(source->globalPosition()),
                                   source->globalPosition(),
                                   source->button(), source->buttons(), source->modifiers());
            switch (translated.type()) {
            case QEvent::MouseButtonPress:
                mousePressEvent(&translated);
                break;
            case QEvent::MouseMove:
                mouseMoveEvent(&translated);
                break;
            case QEvent::MouseButtonRelease:
                mouseReleaseEvent(&translated);
                break;
            default:
                mouseDoubleClickEvent(&translated);
                break;
            }
            return translated.isAccepted();
        }
        case QEvent::Wheel: {
            auto *source = static_cast<QWheelEvent *>(event);
            QWheelEvent translated(source->position(),
                                   source->globalPosition(),
                                   source->pixelDelta(),
                                   source->angleDelta(),
                                   source->buttons(),
                                   source->modifiers(),
                                   source->phase(),
                                   source->inverted());
            wheelEvent(&translated);
            return translated.isAccepted();
        }
        default:
            break;
        }
    }
    return QWidget::eventFilter(watched, event);
}

void BottomSheet::paintEvent(QPaintEvent *event)
{
    Q_UNUSED(event)

    const Theme::Palette &theme = Theme::palette();

    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing, true);

    const int shadowHeight = 20;
    QLinearGradient shadow(0, 0, 0, shadowHeight);
    shadow.setColorAt(0.0, QColor(0, 0, 0, Theme::isDark() ? 90 : 28));
    shadow.setColorAt(1.0, QColor(0, 0, 0, 0));
    painter.fillRect(QRect(0, 0, width(), shadowHeight), shadow);

    const qreal radius = 32.0;
    QPainterPath panel;
    panel.moveTo(0, height());
    panel.lineTo(0, radius);
    panel.quadTo(0, 0, radius, 0);
    panel.lineTo(width() - radius, 0);
    panel.quadTo(width(), 0, width(), radius);
    panel.lineTo(width(), height());
    panel.closeSubpath();

    QColor panelColor = theme.panel;
    panelColor.setAlpha(qBound(0, m_panelAlpha, 255));
    painter.fillPath(panel, panelColor);

    const QColor topLine = Theme::isDark() ? QColor(255, 255, 255, 18)
                                           : theme.outlineVariant;
    painter.setPen(QPen(topLine, 1.0));
    painter.drawLine(QPointF(radius, 0.5), QPointF(width() - radius, 0.5));

    const QRectF handleRect((width() - kHandleWidth) / 2.0, kHandleTopMargin,
                            kHandleWidth, kHandleHeight);
    QColor handle = theme.onSurfaceVariant;
    handle.setAlpha(m_handleHovered ? 130 : 80);
    painter.setPen(Qt::NoPen);
    painter.setBrush(handle);
    painter.drawRoundedRect(handleRect, kHandleHeight / 2.0, kHandleHeight / 2.0);
}

void BottomSheet::applyPanelAlpha(int alpha)
{
    m_panelAlpha = qBound(0, alpha, 255);
    update();
}

void BottomSheet::applyTheme()
{
    if (auto *back = findChild<QPushButton *>(QStringLiteral("ipDetailBack"))) {
        back->setIcon(themedIcon(QStringLiteral(":/icons/arrow-back.svg"),
                                 Theme::palette().onSurfaceVariant, 20));
    }
    update();
}
