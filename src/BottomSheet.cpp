#include "BottomSheet.h"

#include "SpeedSparkline.h"
#include "Theme.h"

#include <QCursor>
#include <QCheckBox>
#include <QEasingCurve>
#include <QEvent>
#include <QGridLayout>
#include <QHBoxLayout>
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

// 把 SVG 染成当前主题色（与 MainWindow / ProfilesPage 同一套 SourceIn 做法）。
// 详情页的 icon-only 返回按钮需要它：QIcon 不会跟随 QSS 的 color。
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

// 折叠态一行四块共用的底板：QSS 负责底色 / 描边 / 圆角，
// 这里只建立"小标题 + 内容行"的纵向骨架。
//
// 必须 setAttribute(WA_StyledBackground)：纯 QWidget 不设它时
// QSS 的 background / border 不生效（与 #infoCell / #settingsGroup 同一条坑）。
// WA_Hover：节点块需要 `:hover` 反馈，提示"这块可以点"。
QWidget *makeSummaryBlock(QWidget *parent, const QString &objectName, const QString &caption)
{
    auto *block = new QWidget(parent);
    block->setObjectName(objectName);
    block->setAttribute(Qt::WA_StyledBackground, true);
    block->setAttribute(Qt::WA_Hover, true);

    auto *layout = new QVBoxLayout(block);
    layout->setContentsMargins(12, 8, 12, 8);
    layout->setSpacing(2);

    if (!caption.isEmpty()) {
        auto *label = new QLabel(caption, block);
        label->setObjectName(QStringLiteral("summaryCaption"));
        label->setAttribute(Qt::WA_TransparentForMouseEvents, true);
        layout->addWidget(label);
    }
    return block;
}

// 详情页的字段卡：小标题 + 值。值标签通过 valueOut 交回给调用方更新。
// 与折叠态小块同一套骨架（WA_StyledBackground + summaryCaption），
// QSS 后续可以按 #ipDetailField 单独美化。
QWidget *makeDetailField(QWidget *parent, const QString &caption, const QString &valueObjectName,
                         const QString &initial, QLabel **valueOut)
{
    auto *field = new QWidget(parent);
    field->setObjectName(QStringLiteral("ipDetailField"));
    field->setAttribute(Qt::WA_StyledBackground, true);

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

// 隐藏控件不会收到 resize 事件，其子布局也就不会重算。
// 头部摘要行在 IP 栏模式下是不可见的，但既有测试仍会读它的标签坐标，
// 所以这里递归激活整棵布局树（父布局先把几何分给子块，再轮到子块自己的布局）。
void activateLayoutTree(QWidget *widget)
{
    if (widget == nullptr)
        return;
    // 用 setGeometry 而不是 activate()：隐藏控件的 activate() 可能直接返回，
    // 而 setGeometry 会立即把布局重新排一遍，不依赖控件的可见状态。
    if (QLayout *layout = widget->layout())
        layout->setGeometry(widget->contentsRect());
    const QList<QWidget *> children = widget->findChildren<QWidget *>(Qt::FindDirectChildrenOnly);
    for (QWidget *child : children)
        activateLayoutTree(child);
}

} // namespace

BottomSheet::BottomSheet(QWidget *parent)
    : QWidget(parent)
{
    setupUi();
    // 详情页在构造时就建好（不入内容栈），这样 setLatencyText 等
    // 在 MainWindow 接线之前调用也能落到字段上。
    buildDetailPage();

    // 动画驱动自定义属性 sheetHeight（见头文件 Q_PROPERTY）：
    // QPropertyAnimation 只能动 Qt 属性，所以把"高度"包装成一个属性，
    // 每帧写值时同步自身 geometry，视觉上就是面板平滑长高/变矮。
    m_animation = new QPropertyAnimation(this, "sheetHeight", this);
    m_animation->setDuration(200);
    m_animation->setEasingCurve(QEasingCurve::OutCubic);

    m_targetHeight = kCollapsedHeight;
    syncGeometry();
}

void BottomSheet::setupUi()
{
    setObjectName(QStringLiteral("bottomSheet"));
    // 抽屉是被父控件手工摆位的浮动面板：不参与布局，几何完全自己控制。
    setFocusPolicy(Qt::StrongFocus);
    setMouseTracking(true);

    auto *root = new QVBoxLayout(this);
    // 顶部留 26px：把手画在 10..14，摘要行从 26 开始，
    // 这样"把手 + 摘要行"都落在顶部 60px 的拖动带里（见 isInDragZone）。
    root->setContentsMargins(20, 26, 20, 12);
    root->setSpacing(10);

    // ---- 头部：双模式 ----
    //
    //   收起 / 贴折叠高度：一行三块摘要（节点+协议 | IP+地区+延迟 | 速度+折线）
    //   其余档位          ：一整条大型 IP 信息栏
    //
    // 两页共用一个 QStackedWidget；右侧 m_actionHost 常驻最右，
    // 「连接 / 断开」按钮实例始终复用，切模式时不重建。
    m_header = new QWidget(this);
    m_header->setObjectName(QStringLiteral("sheetHeader"));

    auto *headerRow = new QHBoxLayout(m_header);
    headerRow->setContentsMargins(0, 0, 0, 0);
    headerRow->setSpacing(10);

    m_headerStack = new QStackedWidget(m_header);
    m_headerStack->setObjectName(QStringLiteral("sheetHeaderStack"));

    // ---- 页 0：收起态一行三块（顺序固定，不允许换行 / 拆网格）----
    m_summaryRow = new QWidget(m_headerStack);
    m_summaryRow->setObjectName(QStringLiteral("summaryRow"));
    auto *summaryLayout = new QHBoxLayout(m_summaryRow);
    summaryLayout->setContentsMargins(0, 0, 0, 0);
    summaryLayout->setSpacing(10);

    // ---- ① 节点 + 协议（点击展开快捷切换）----
    m_nodeBlock = makeSummaryBlock(m_summaryRow, QStringLiteral("summaryNodeBlock"),
                                   QStringLiteral("当前节点"));
    m_nodeBlock->setMinimumWidth(160);
    m_nodeBlock->setCursor(Qt::PointingHandCursor);
    m_nodeBlock->setToolTip(QStringLiteral("点击展开节点快捷切换"));
    {
        auto *row = new QHBoxLayout;
        row->setContentsMargins(0, 0, 0, 0);
        row->setSpacing(8);

        m_summary = new QLabel(QStringLiteral("未选择节点"), m_nodeBlock);
        // 保留 sheetSummary 这个名字：既有 QSS 与 GUI 测试都按它找。
        m_summary->setObjectName(QStringLiteral("sheetSummary"));
        m_summary->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);

        m_protocol = new QLabel(QStringLiteral("—"), m_nodeBlock);
        m_protocol->setObjectName(QStringLiteral("sheetProtocol"));
        m_protocol->setSizePolicy(QSizePolicy::Maximum, QSizePolicy::Preferred);

        row->addWidget(m_summary, 1);
        row->addWidget(m_protocol, 0);
        static_cast<QVBoxLayout *>(m_nodeBlock->layout())->addLayout(row);
        // 多出来的高度留在底部：既保持收起态原样，也让各块内容行始终顶对齐
        // （IP 栏模式下摘要行会被撑到 96px，行被拉伸会把三格文字拉歪）。
        static_cast<QVBoxLayout *>(m_nodeBlock->layout())->addStretch(1);
    }

    // ---- ② 连接 IP + 地区代码 + 延迟（两行）----
    //   第一行：小标题「连接 IP」+ 地区代码 chip + 延迟
    //   第二行：IP 值（等宽、可压缩，完整值放 tooltip）
    m_ipBlock = makeSummaryBlock(m_summaryRow, QStringLiteral("summaryIpBlock"), QString());
    m_ipBlock->setMinimumWidth(130);
    {
        auto *topRow = new QHBoxLayout;
        topRow->setContentsMargins(0, 0, 0, 0);
        topRow->setSpacing(6);

        auto *ipCaption = new QLabel(QStringLiteral("连接 IP"), m_ipBlock);
        ipCaption->setObjectName(QStringLiteral("summaryCaption"));
        ipCaption->setAttribute(Qt::WA_TransparentForMouseEvents, true);

        m_regionCode = new QLabel(QStringLiteral("未连接"), m_ipBlock);
        m_regionCode->setObjectName(QStringLiteral("regionCode"));
        m_regionCode->setAlignment(Qt::AlignCenter);
        m_regionCode->setSizePolicy(QSizePolicy::Maximum, QSizePolicy::Preferred);

        m_connectionLatency = new QLabel(QStringLiteral("—"), m_ipBlock);
        m_connectionLatency->setObjectName(QStringLiteral("connectionLatency"));
        m_connectionLatency->setSizePolicy(QSizePolicy::Maximum, QSizePolicy::Preferred);

        topRow->addWidget(ipCaption, 0);
        topRow->addWidget(m_regionCode, 0);
        topRow->addStretch(1);
        topRow->addWidget(m_connectionLatency, 0);
        static_cast<QVBoxLayout *>(m_ipBlock->layout())->addLayout(topRow);

        auto *valueRow = new QHBoxLayout;
        valueRow->setContentsMargins(0, 0, 0, 0);
        valueRow->setSpacing(0);

        m_connectionIp = new QLabel(QStringLiteral("—"), m_ipBlock);
        m_connectionIp->setObjectName(QStringLiteral("connectionIp"));
        // Ignored 让长 IP / IPv6 能被压缩而不是把地区 chip 顶出块外。
        m_connectionIp->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
        valueRow->addWidget(m_connectionIp, 1);
        static_cast<QVBoxLayout *>(m_ipBlock->layout())->addLayout(valueRow);
        static_cast<QVBoxLayout *>(m_ipBlock->layout())->addStretch(1);
    }

    // ---- ③ 速度 + 折线图 ----
    m_speedBlock = makeSummaryBlock(m_summaryRow, QStringLiteral("summarySpeedBlock"),
                                    QStringLiteral("速度"));
    m_speedBlock->setMinimumWidth(120);
    {
        auto *row = new QHBoxLayout;
        row->setContentsMargins(0, 0, 0, 0);
        row->setSpacing(8);

        m_speed = new QLabel(QStringLiteral("—"), m_speedBlock);
        m_speed->setObjectName(QStringLiteral("sheetSpeed"));
        m_speed->setSizePolicy(QSizePolicy::Maximum, QSizePolicy::Preferred);

        // 小折线图：数据源接好之后往里 pushSpeedSample() 即可，
        // 界面不必再改一次布局（这正是"速度 (小折线图)"这一格的意义）。
        m_sparkline = new SpeedSparkline(m_speedBlock);
        m_sparkline->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);

        row->addWidget(m_speed, 0);
        row->addWidget(m_sparkline, 1);
        static_cast<QVBoxLayout *>(m_speedBlock->layout())->addLayout(row);
        static_cast<QVBoxLayout *>(m_speedBlock->layout())->addStretch(1);
    }

    summaryLayout->addWidget(m_nodeBlock, 3);
    summaryLayout->addWidget(m_ipBlock, 2);
    summaryLayout->addWidget(m_speedBlock, 2);

    // ---- 页 1：大型 IP 信息栏 ----
    // 整条可点（发 ipBarClicked），内部标签全部点穿到栏本身。
    m_ipBar = new QWidget(m_headerStack);
    m_ipBar->setObjectName(QStringLiteral("ipBar"));
    m_ipBar->setAttribute(Qt::WA_StyledBackground, true);
    m_ipBar->setAttribute(Qt::WA_Hover, true);
    m_ipBar->setCursor(Qt::PointingHandCursor);
    m_ipBar->setToolTip(QStringLiteral("点击查看 IP 详情"));
    {
        auto *barLayout = new QHBoxLayout(m_ipBar);
        barLayout->setContentsMargins(16, 10, 16, 10);
        barLayout->setSpacing(16);

        // 地区代码：视觉主体，字号由 QSS 后续放大（至少 28px）。
        m_ipBarRegion = new QLabel(QStringLiteral("—"), m_ipBar);
        m_ipBarRegion->setObjectName(QStringLiteral("ipBarRegion"));
        m_ipBarRegion->setAlignment(Qt::AlignCenter);
        m_ipBarRegion->setMinimumWidth(72);
        m_ipBarRegion->setSizePolicy(QSizePolicy::Maximum, QSizePolicy::Preferred);
        barLayout->addWidget(m_ipBarRegion, 0);

        // IP + 归属地整列居中在「地区代码」与「延迟」之间：
        //   region → stretch → [IP / 归属地] → stretch → latency
        // 两侧 stretch 等分剩余空间，长 IPv6 先把两侧留白吃掉，
        // 而不是把右侧延迟挤出栏外（标签另有 minimumWidth 兜底）。
        barLayout->addStretch(1);

        auto *textColumn = new QVBoxLayout;
        textColumn->setContentsMargins(0, 0, 0, 0);
        textColumn->setSpacing(2);

        m_ipBarIp = new QLabel(QStringLiteral("—"), m_ipBar);
        m_ipBarIp->setObjectName(QStringLiteral("ipBarIp"));
        m_ipBarIp->setAlignment(Qt::AlignCenter);
        // Preferred + minimumWidth：优先按自然宽度居中，空间不足时可压缩到
        // 140px（完整值在 tooltip 里），但不会塌成 0 把延迟顶出栏外。
        m_ipBarIp->setMinimumWidth(140);
        m_ipBarIp->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Preferred);

        m_ipBarLocation = new QLabel(QStringLiteral("未连接"), m_ipBar);
        m_ipBarLocation->setObjectName(QStringLiteral("ipBarLocation"));
        m_ipBarLocation->setAlignment(Qt::AlignCenter);
        m_ipBarLocation->setMinimumWidth(140);
        m_ipBarLocation->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Preferred);

        textColumn->addWidget(m_ipBarIp);
        textColumn->addWidget(m_ipBarLocation);
        barLayout->addLayout(textColumn, 0);
        barLayout->addStretch(1);

        m_ipBarLatency = new QLabel(QStringLiteral("—"), m_ipBar);
        m_ipBarLatency->setObjectName(QStringLiteral("ipBarLatency"));
        m_ipBarLatency->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
        m_ipBarLatency->setSizePolicy(QSizePolicy::Maximum, QSizePolicy::Preferred);
        barLayout->addWidget(m_ipBarLatency, 0);
    }

    // ---- ④ 连接 / 断开（按钮容器，由 MainWindow 塞同一个按钮）----
    m_actionHost = new QWidget(m_header);
    m_actionHost->setObjectName(QStringLiteral("sheetActions"));
    m_actionHost->setAttribute(Qt::WA_StyledBackground, true);
    m_actionHost->setMinimumWidth(116);
    auto *actionLayout = new QHBoxLayout(m_actionHost);
    actionLayout->setContentsMargins(8, 8, 8, 8);
    actionLayout->setSpacing(0);
    actionLayout->setAlignment(Qt::AlignCenter);

    // 标签一律"点穿"到块 / 栏上：块自己处理拖动 / 点击，标签不该截住事件。
    for (QLabel *label : {m_summary, m_protocol, m_connectionIp, m_regionCode,
                          m_connectionLatency, m_speed, m_ipBarRegion, m_ipBarIp,
                          m_ipBarLocation, m_ipBarLatency})
        label->setAttribute(Qt::WA_TransparentForMouseEvents, true);

    m_headerStack->addWidget(m_summaryRow);
    m_headerStack->addWidget(m_ipBar);
    headerRow->addWidget(m_headerStack, 1);
    headerRow->addWidget(m_actionHost, 0);
    root->addWidget(m_header);

    // 摘要行 / 四块都在顶部拖动带里：事件过滤负责把拖动转给抽屉，
    // 同时在"没有移动"的抬起里识别节点块 / IP 块点击。
    // IP 栏有自己的一套点击判定（见 eventFilter），不参与拖动。
    m_header->installEventFilter(this);
    m_headerStack->installEventFilter(this);
    m_summaryRow->installEventFilter(this);
    m_ipBar->installEventFilter(this);
    m_actionHost->installEventFilter(this);
    for (QWidget *block : {m_nodeBlock, m_ipBlock, m_speedBlock})
        block->installEventFilter(this);

    // ---- 内容区（两页：概览 / 节点快捷切换）----
    m_stack = new QStackedWidget(this);
    m_stack->setObjectName(QStringLiteral("sheetStack"));
    root->addWidget(m_stack, 1);

    syncStackVisibility();
    syncHeaderMode();
}

void BottomSheet::setContentWidget(QWidget *widget)
{
    if (!widget)
        return;
    m_stack->addWidget(widget);

    // 记下内容区的真实高度：展开档据此定高（见 heightForSnap 的说明）。
    //
    // 为什么用 QueuedConnection 而不是直接读 sizeHint：
    //   刚 addWidget 时布局还没跑，sizeHint 是 0 或极小值。排队到事件循环
    //   第一轮之后读才是真值（与 MapPane::setTopCard 处理同一类时序问题的
    //   做法一致）。
    QMetaObject::invokeMethod(this, [this] {
        refreshContentHeight();
    }, Qt::QueuedConnection);
}

void BottomSheet::refreshContentHeight()
{
    if (m_stack == nullptr)
        return;
    // 用 sizeHint 而不是 geometry().height()：后者要求控件当前可见且已布局，
    // 而展开档定高恰恰发生在它可见之前（heightForSnap 是"打算长多高"）。
    const int h = m_stack->sizeHint().height();
    if (h <= 0 || h == m_contentHeight)
        return;
    m_contentHeight = h;
    // 内容高度变了 → 展开档/半开档的目标高度也变 → 若当前正停在那两档，跟着调。
    // 不打断收起档（它与内容高度无关）。
    if ((m_snap == Snap::Expanded || m_snap == Snap::Half) && !m_dragging
        && m_animation->state() != QAbstractAnimation::Running) {
        applyPixelHeight(heightForSnap(m_snap));
    }
}

void BottomSheet::setContentIndex(int index)
{
    if (index >= 0 && index < m_stack->count())
        m_stack->setCurrentIndex(index);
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

void BottomSheet::setProtocolText(const QString &protocol)
{
    if (!m_protocol)
        return;
    // 空串按 "—" 显示：没选节点时留一片空白会让人以为界面没加载完。
    m_protocol->setText(protocol.trimmed().isEmpty() ? QStringLiteral("—") : protocol);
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
    const QString shownRegion = regionCode.trimmed().isEmpty()
                                    ? QStringLiteral("—")
                                    : regionCode.trimmed().toUpper();
    if (m_regionCode) {
        m_regionCode->setText(shownRegion);
    }
    // 大型 IP 栏同步同一份数据（完整归属地交给 setIpBarData 覆盖）。
    if (m_ipBarIp) {
        m_ipBarIp->setText(shownIp);
        m_ipBarIp->setToolTip(shownIp == QStringLiteral("—") ? QStringLiteral("尚未获得连接 IP")
                                                             : QStringLiteral("当前连接 IP：%1").arg(shownIp));
    }
    if (m_ipBarRegion)
        m_ipBarRegion->setText(shownRegion);
    if (m_ipBarLocation) {
        // setConnectionInfo 只拿到地区代码：在没有更完整的归属地之前，
        // 用它兜底，避免出现「IP 已显示、下面却写着未连接」的矛盾。
        const QString current = m_ipBarLocation->text();
        if (current.isEmpty() || current == QStringLiteral("未连接")
            || current == QStringLiteral("—")) {
            m_ipBarLocation->setText(shownRegion == QStringLiteral("—")
                                         ? QStringLiteral("未连接")
                                         : shownRegion);
        }
    }
}

void BottomSheet::clearConnectionInfo()
{
    if (m_connectionIp) {
        m_connectionIp->setText(QStringLiteral("—"));
        m_connectionIp->setToolTip(QStringLiteral("未连接"));
    }
    if (m_regionCode)
        m_regionCode->setText(QStringLiteral("未连接"));
    // 断开后延迟也失效，不能让上一个节点的读数留在那里。
    if (m_connectionLatency)
        m_connectionLatency->setText(QStringLiteral("—"));
    if (m_ipBarRegion)
        m_ipBarRegion->setText(QStringLiteral("—"));
    if (m_ipBarIp) {
        m_ipBarIp->setText(QStringLiteral("—"));
        m_ipBarIp->setToolTip(QStringLiteral("未连接"));
    }
    if (m_ipBarLocation)
        m_ipBarLocation->setText(QStringLiteral("未连接"));
    if (m_ipBarLatency)
        m_ipBarLatency->setText(QStringLiteral("—"));
}

void BottomSheet::setLatencyText(const QString &text)
{
    const QString shown = text.trimmed().isEmpty() ? QStringLiteral("—") : text.trimmed();
    if (m_connectionLatency)
        m_connectionLatency->setText(shown);
    if (m_ipBarLatency)
        m_ipBarLatency->setText(shown);
    if (m_detailLatency)
        m_detailLatency->setText(shown);
}

void BottomSheet::setIpBarData(const QString &regionCode, const QString &ip,
                               const QString &location, const QString &latency)
{
    if (m_ipBarRegion) {
        m_ipBarRegion->setText(regionCode.trimmed().isEmpty()
                                   ? QStringLiteral("—")
                                   : regionCode.trimmed().toUpper());
    }
    if (m_ipBarIp) {
        const QString shownIp = ip.trimmed().isEmpty() ? QStringLiteral("—") : ip;
        m_ipBarIp->setText(shownIp);
        m_ipBarIp->setToolTip(shownIp == QStringLiteral("—")
                                  ? QStringLiteral("尚未获得连接 IP")
                                  : QStringLiteral("当前连接 IP：%1").arg(shownIp));
    }
    if (m_ipBarLocation) {
        const QString shownLocation = location.trimmed().isEmpty() ? QStringLiteral("未连接")
                                                                  : location;
        m_ipBarLocation->setText(shownLocation);
        // 居中后长归属地可能被压缩：完整值始终可在 tooltip 里读到。
        m_ipBarLocation->setToolTip(shownLocation);
    }
    if (m_ipBarLatency) {
        m_ipBarLatency->setText(latency.trimmed().isEmpty() ? QStringLiteral("—")
                                                            : latency.trimmed());
    }
}

void BottomSheet::setSpeedText(const QString &text)
{
    if (!m_speed)
        return;
    // 同 setProtocolText：空串按 "—"。**不要**在这里兜底成 "0 B/s" ——
    // 那会把"没测过"伪装成"测出来是 0"。
    m_speed->setText(text.trimmed().isEmpty() ? QStringLiteral("—") : text);
}

void BottomSheet::setSparklineAccent(const QColor &color)
{
    if (auto *spark = qobject_cast<SpeedSparkline *>(m_sparkline))
        spark->setAccentColor(color);
}

void BottomSheet::setSparklineRunning(bool running)
{
    if (auto *spark = qobject_cast<SpeedSparkline *>(m_sparkline))
        spark->setRunning(running);
}

void BottomSheet::pushSpeedSample(double bytesPerSecond)
{
    if (auto *spark = qobject_cast<SpeedSparkline *>(m_sparkline))
        spark->pushSample(bytesPerSecond);
}

void BottomSheet::clearSpeedSamples()
{
    if (auto *spark = qobject_cast<SpeedSparkline *>(m_sparkline))
        spark->clearSamples();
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

    // ---- 顶部：返回 + 标题 ----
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

    // ---- 字段摘要区（两列，IP / 归属地 / 运营商 / 延迟 / 跳数）----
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

    // ---- 操作行：测试按钮 + 跳点连线开关 ----
    auto *actions = new QHBoxLayout;
    actions->setSpacing(10);

    m_routeTestButton = new QPushButton(QStringLiteral("测试当前线路"), m_detailPage);
    m_routeTestButton->setObjectName(QStringLiteral("routeTestButton"));
    m_routeTestButton->setCursor(Qt::PointingHandCursor);
    connect(m_routeTestButton, &QPushButton::clicked, this, &BottomSheet::routeTestRequested);
    actions->addWidget(m_routeTestButton, 0);

    m_showHopSwitch = new QCheckBox(QStringLiteral("显示跳点连线"), m_detailPage);
    m_showHopSwitch->setObjectName(QStringLiteral("showHopRouteSwitch"));
    m_showHopSwitch->setChecked(false);
    connect(m_showHopSwitch, &QCheckBox::toggled, this, &BottomSheet::showHopRouteChanged);
    actions->addWidget(m_showHopSwitch, 0);
    actions->addStretch(1);
    layout->addLayout(actions);

    // ---- 状态文案 ----
    m_routeStatus = new QLabel(QStringLiteral("尚未测试当前线路"), m_detailPage);
    m_routeStatus->setObjectName(QStringLiteral("routeStatusLabel"));
    m_routeStatus->setWordWrap(true);
    layout->addWidget(m_routeStatus);

    // ---- 跳点列表（自身可滚动，占满剩余高度）----
    m_hopList = new QListWidget(m_detailPage);
    m_hopList->setObjectName(QStringLiteral("hopList"));
    m_hopList->setFrameShape(QFrame::NoFrame);
    m_hopList->setSelectionMode(QAbstractItemView::NoSelection);
    m_hopList->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_hopList->setMinimumHeight(120);
    // 没有跳点时不显示空列表，让状态文案独自说明"还没测"。
    m_hopList->setVisible(false);
    layout->addWidget(m_hopList, 1);
}

void BottomSheet::ensureDetailPageInstalled()
{
    if (m_detailPage == nullptr)
        buildDetailPage();
    if (m_stack == nullptr || m_stack->indexOf(m_detailPage) != -1)
        return;

    // 惰性入栈：构造时不加，保证 MainWindow 注入的 0/1 顺序不被打乱。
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
    const auto orDash = [](const QString &value) {
        return value.trimmed().isEmpty() ? QStringLiteral("—") : value.trimmed();
    };
    if (m_detailIp) {
        m_detailIp->setText(orDash(ip));
        m_detailIp->setToolTip(orDash(ip));
    }
    if (m_detailLocation)
        m_detailLocation->setText(location.trimmed().isEmpty() ? QStringLiteral("未连接")
                                                               : location);
    if (m_detailIsp)
        m_detailIsp->setText(orDash(isp));
    if (m_detailLatency)
        m_detailLatency->setText(orDash(latency));
    if (m_detailHopCount)
        m_detailHopCount->setText(orDash(hopCount));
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
    // 外部同步状态时不能反过来再发一次 showHopRouteChanged。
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
        // 动态属性不会自动让 QSS 重新匹配，必须手动 unpolish/polish。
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
    // 宿主高度 ≤ 0 时（还没布局完）退化到折叠高度，避免算出负数。
    const int host = parentWidget() ? parentWidget()->height() : height();
    // Half / Expanded 的头部是 96px 的 IP 栏。抽屉要真正装下内容，
    // 需要的总高度 = 内容 + 头部 + 根布局上下边距 + 头部与内容区之间的间距。
    // 用布局的实际参数算，避免详情页的跳点列表底部被裁掉。
    const QMargins margins = layout() ? layout()->contentsMargins() : QMargins(20, 26, 20, 12);
    const int rootSpacing = layout() ? layout()->spacing() : 10;
    const int chrome = margins.top() + margins.bottom() + rootSpacing + kIpBarHeight;
    switch (snap) {
    case Snap::Collapsed:
        return kCollapsedHeight;
    case Snap::Half: {
        // 半开档 = max(宿主 40%, 内容实际高度 + 头部 + 根布局边距)。
        //
        // 为什么不是固定的 40%：抽屉内容（状态 + 六格信息卡 + 操作按钮）
        // 在 1280×800 下需要约 340px，而 40% 只有 311px —— 固定比例会把
        // 最后一排信息格裁掉半行（实测截图里值只剩半个字）。
        // 取"至少装得下内容"后，半开仍然比展开矮（展开多留 24px 呼吸），
        // 但不会再出现内容被切掉。
        const int contentH = m_contentHeight > 0 ? m_contentHeight
                                                 : qRound(host * 0.40);
        const int cap = qMax(kCollapsedHeight, qRound(host * 0.88));
        const int wanted = qMax(qRound(host * 0.40), contentH + chrome);
        return qBound(kCollapsedHeight, wanted, cap);
    }
    case Snap::Expanded:
        // 展开档按**内容实际高度**定，而不是按宿主比例。
        //
        // 2026-11-28 用户反馈"那么大一个抽屉只有那么一点东西"。实测原因
        // （@仓库管理 用真实控件 sizeHint 量，不是估算）：
        //   展开档 685px，真实内容 224px ⇒ **空白 64%**。
        // 原来写 host * 0.88 是"抽屉里装四页"时代的遗留（那时要占满整个
        // 下半屏），现在抽屉只装一页详情，留 64% 空白就是纯粹的视觉噪音。
        //
        // 新算法：内容高度 + 呼吸余量，并夹在合理区间内。
        //   · 内容之外还要加上 IP 栏头部与根布局的上下边距 / 间距（见 chrome），
        //     否则"内容高度"没算头部，详情页底部会被裁掉；
        //   · 用 m_contentHeight 缓存值，避免每次算高度都触发一次布局
        //     （heightForSnap 在动画每帧都会被调）。
        //   · 上界仍受 88% 约束：内容再多也不该盖住整屏地图。
        {
            const int contentH = m_contentHeight > 0 ? m_contentHeight : qRound(host * 0.40);
            const int wanted = contentH + chrome + kExpandedPadding;
            const int cap = qMax(kCollapsedHeight, qRound(host * 0.88));
            // 下界给 300：即使内容很少，也别让"展开"比"半开"还矮 ——
            // 那会让"往上拉"变成"变小"，违反直觉。
            return qBound(qMin(300, cap), wanted, cap);
        }
    }
    return kCollapsedHeight;
}

void BottomSheet::setSnap(Snap snap, bool animate)
{
    m_snap = snap;
    // 档位一确定就切头部：Collapsed 立即回摘要行，其余档位用 IP 栏。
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
    // 动画每一帧都会进这里：只改几何，不重算档位。
    applyPixelHeight(px);
}

void BottomSheet::applyPixelHeight(int px)
{
    const int host = parentWidget() ? parentWidget()->height() : height();
    // 边界：不低于折叠高，不高于宿主的 88%（始终留 12% 地图可见）。
    const int maxH = qMax(kCollapsedHeight, qRound(host * 0.88));
    const int h = qBound(kCollapsedHeight, px, maxH);
    m_targetHeight = h;

    // 拖动是逐帧改高度的：头部模式也必须逐帧判断，
    // 否则会出现"已经拉到半开，头部还停在收起态三块"。
    syncHeaderMode();

    // 只改自己的高度，y 坐标交给父控件（MapPane::positionSheet）去贴底 ——
    // 这样"抽屉贴底"的规则只存在一处，不会两边各算一遍算岔。
    resize(width(), h);

    // 每一帧都同步内容区可见性：动画过程中高度是连续变化的，
    // 只在 setSnap 时同步一次的话，会把"折叠时内容区还露着/展开时内容区不见了"
    // 这种错位留到动画结束。setVisible 只在状态真的变化时才做，开销可忽略。
    syncStackVisibility();

    emit heightChanged(h);
}

void BottomSheet::animateTo(int targetHeight)
{
    if (m_animation->state() == QAbstractAnimation::Running)
        m_animation->stop();

    // 拖动结束后立刻停掉跟手状态，否则动画帧会被误判成拖动输入。
    m_dragging = false;
    m_animation->setStartValue(height());
    m_animation->setEndValue(targetHeight);
    m_animation->start();
}

void BottomSheet::syncGeometry()
{
    if (m_inSyncGeometry)
        return;
    m_inSyncGeometry = true;

    // 宿主尺寸变了：Half / Expanded 是按百分比算的，必须重算并立即跟随，
    // 否则会停留在旧像素高度，出现"展开档只占 20%"的错位。
    // 拖动中不打断用户的手势（拖动时高度由手决定，松手才吸附）。
    if (!m_dragging && m_animation->state() != QAbstractAnimation::Running)
        applyPixelHeight(heightForSnap(m_snap));

    m_inSyncGeometry = false;
}

void BottomSheet::syncStackVisibility()
{
    if (!m_stack)
        return;
    // 折叠态只有 96px，塞不下内容区；藏起来避免它挤压缩略摘要行。
    const bool showContent = (m_targetHeight > kCollapsedHeight + 8);
    if (m_stack->isVisible() != showContent)
        m_stack->setVisible(showContent);
}

void BottomSheet::syncHeaderMode()
{
    if (m_headerStack == nullptr || m_summaryRow == nullptr || m_ipBar == nullptr)
        return;

    // 用高度阈值而不是只看档位：拖动过程中 m_snap 还停在上一个档位，
    // 高度却已经是连续的，必须跟着高度切。
    const bool showSummary = (m_snap == Snap::Collapsed)
                             || (m_targetHeight <= kCollapsedHeight + 8);
    QWidget *wanted = showSummary ? m_summaryRow : m_ipBar;
    if (m_headerShowsSummary == showSummary && m_headerStack->currentWidget() == wanted)
        return;

    m_headerShowsSummary = showSummary;
    m_headerStack->setCurrentWidget(wanted);

    if (m_header == nullptr)
        return;
    if (showSummary) {
        // 收起态只有 96px：头部必须回到内容自然高度，
        // 否则 IP 栏的 96px 会把摘要行顶出面板。
        m_header->setMinimumHeight(0);
        m_header->setMaximumHeight(QWIDGETSIZE_MAX);
    } else {
        m_header->setFixedHeight(kIpBarHeight);
    }
    // 非当前页（摘要行）的几何由头部栈的 Resize 事件补，见 eventFilter。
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
        // 向上拖动 → globalY 变小 → 高度变大，所以是「起点 - 当前」。
        const int delta = m_dragStartY - event->globalPosition().toPoint().y();
        applyPixelHeight(m_dragStartHeight + delta);
        setCursor(Qt::SizeVerCursor);
        event->accept();
        return;
    }

    // 悬停把手/摘要行时给上下箭头，提示"这里可以拖"。
    const bool hovered = isInDragZone(event->pos());
    if (hovered != m_handleHovered) {
        m_handleHovered = hovered;
        update();   // 把手颜色 0.28 → 0.42
    }
    updateCursorFor(event->pos());
    QWidget::mouseMoveEvent(event);
}

void BottomSheet::mouseReleaseEvent(QMouseEvent *event)
{
    if (m_dragging && event->button() == Qt::LeftButton) {
        m_dragging = false;
        updateCursorFor(event->pos());

        // 吸附到最近的一档：用距离而不是"拖动方向"判断，
        // 用户手上随意的抖动不会导致反向跳档。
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
    // 用户反馈："抽屉不能用鼠标滚轮拉出"。
    //
    // 设计取舍：
    //   · 滚轮在抽屉上是**切档**，不是"每转一格调 10px" —— 后者在触控板上
    //     会滑出去很远，很难停在想要的高度；而抽屉只有三档，切档语义更清楚。
    //   · 向下滚（值为负）→ 收起一档；向上滚（值为正）→ 展开一档。
    //   · 已到边界时不吞事件（event->ignore()），让事件继续向上传，
    //     避免"滚到顶了但页面也滚不动"的死锁感。
    //
    // 为什么用 angleDelta 而不是 pixelDelta：angleDelta 在高精度触控板下
    // 也是离散的 15° 倍数，天然适合"一格一档"；pixelDelta 是连续值，
    // 需要额外累积才不至于一次跳两档。

    const int delta = event->angleDelta().y();
    if (delta == 0) {
        event->ignore();
        return;
    }

    const Snap current = m_snap;
    Snap next = current;

    if (delta < 0) {
        // 向下滚：收起
        if (current == Snap::Expanded)
            next = Snap::Half;
        else if (current == Snap::Half)
            next = Snap::Collapsed;
    } else {
        // 向上滚：展开
        if (current == Snap::Collapsed)
            next = Snap::Half;
        else if (current == Snap::Half)
            next = Snap::Expanded;
    }

    if (next == current) {
        // 已经在边界：不消费事件，让下面的滚动区（日志/节点列表）自己处理
        event->ignore();
        return;
    }

    setSnap(next, true);
    event->accept();
}

void BottomSheet::mouseDoubleClickEvent(QMouseEvent *event)
{
    if (event->button() == Qt::LeftButton && isInDragZone(event->pos())) {
        // 双击把手：三档循环 Collapsed → Half → Expanded → Collapsed。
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
        // Esc 折叠：给了键盘用户一个明确的"退出"手势，
        // 也是抽屉这种"临时浮层"的通行约定。
        setSnap(Snap::Collapsed);
        event->accept();
        return;
    }
    QWidget::keyPressEvent(event);
}

void BottomSheet::leaveEvent(QEvent *event)
{
    // 鼠标离开时清掉上下箭头，避免光标"卡"在别处。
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
    // 注意：**不要**在这里重排几何 —— 几何是我们自己 setGeometry 写进来的，
    // 在这里回写会形成"setGeometry → resizeEvent → setGeometry"的循环。
    // 宿主尺寸变化由 MapPane::resizeEvent → syncGeometry() 统一处理。
    syncStackVisibility();
}

bool BottomSheet::eventFilter(QObject *watched, QEvent *event)
{
    // ---- 头部栈尺寸变化：给隐藏页补几何 ----
    // QStackedLayout 默认（StackOne）只把当前页摆进栈的矩形，非当前页会永远
    // 停在旧几何。这里显式把摘要行同步到栈大小并强制重排其布局树，保证
    // IP 栏模式下摘要行（此刻不可见）的标签坐标依然正确。
    if (watched == m_headerStack && event->type() == QEvent::Resize) {
        // 事件过滤器在 QStackedLayout 处理 resize 之前执行，此刻栈还是旧尺寸；
        // 排到下一轮，等栈真正变到新尺寸后再补摘要行的几何。
        QMetaObject::invokeMethod(this, [this] {
            if (m_headerStack == nullptr || m_summaryRow == nullptr)
                return;
            m_summaryRow->setGeometry(QRect(QPoint(0, 0), m_headerStack->size()));
            activateLayoutTree(m_summaryRow);
        }, Qt::QueuedConnection);
        return false;
    }

    // ---- 大型 IP 栏：只判定点击，不参与拖动 ----
    // 展开态下仍可从把手 / 空白处拖动抽屉；点这条栏就是"看详情"。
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
            // 明确吞掉：即使手抖也不要把点击升级成抽屉拖动。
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

    // ---- 折叠态四块：拖动 + 节点块 / IP 块点击 ----
    //
    // 节点块（当前节点 + 协议）既是"点击展开快捷切换"的热区，也处在抽屉的
    // 拖动带里。两者用一个 4px 阈值区分：
    //   · 按下后移动 < 4px 就抬起 → 点击；
    //   · 超过 4px                → 进入拖动，跟手升降抽屉。
    // 这样既不会"点一下节点块结果抽屉抖了一下"，也不会"想拖抽屉却弹出列表"。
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
                // 真正开始拖动：此时才停动画 / 记起点，避免轻点也打断吸附动画。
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
                // 复用松手吸附逻辑（按离最近一档的距离），不另写一份阈值。
                QMouseEvent translated(QEvent::MouseButtonRelease,
                                       mapFromGlobal(source->globalPosition()),
                                       source->globalPosition(),
                                       source->button(), source->buttons(), source->modifiers());
                mouseReleaseEvent(&translated);
            } else if (watched == m_nodeBlock) {
                emit summaryNodeClicked();
            } else if (watched == m_ipBlock) {
                // 收起态 IP 块：没有移动就是"想看/展开"，移动了则已由上面的
                // 拖动分支处理，不会在这里误触发。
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

    // 摘要行 / 按钮容器的空白区域：继续沿用"整行都能拖"的旧行为。
    // 注意：落在**子按钮**上的事件根本不会进到这里（Qt 只把"目标对象就是
    // 被监视对象"的事件送给 filter），所以「连接 / 断开」按钮仍然可以正常点击。
    // 事件里的 pos() 是被监视对象的局部坐标，不是抽屉的局部坐标；
    // 统一用 mapFromGlobal 换算。
    if (watched == m_header || watched == m_headerStack || watched == m_summaryRow
        || watched == m_actionHost) {
        switch (event->type()) {
        case QEvent::MouseButtonPress:
        case QEvent::MouseMove:
        case QEvent::MouseButtonRelease:
        case QEvent::MouseButtonDblClick: {
            auto *source = static_cast<QMouseEvent *>(event);
            // 用同一份按键状态/按钮/全局坐标构造一个"以抽屉为坐标系"的事件。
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
            // 滚轮在摘要行 / 按钮容器上也要能驱动抽屉升降。
            // 否则鼠标悬停在摘要条上滚动时，事件被 QLabel 吃掉，
            // 用户会觉得"滚轮没反应"（这正是最初报的问题之一）。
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

    // ---- 顶部压暗：让抽屉看起来"压"在地图上 ----
    // 不用 QGraphicsDropShadowEffect：它会把整个抽屉（含列表面板）离屏渲染，
    // 拖动时肉眼可见卡顿。这里画一块 20px 渐变，成本近乎为零。
    const int shadowHeight = 20;
    QLinearGradient shadow(0, 0, 0, shadowHeight);
    shadow.setColorAt(0.0, QColor(0, 0, 0, Theme::isDark() ? 90 : 28));
    shadow.setColorAt(1.0, QColor(0, 0, 0, 0));
    painter.fillRect(QRect(0, 0, width(), shadowHeight), shadow);

    // ---- 面板底板 ----
    // 圆角只有「上方两个角」：贴底的面板不能四角全圆，否则底部会露出缺口。
    // 颜色来自 Theme::palette()，切主题 / 调 uiOpacity 都实时跟随。
    const qreal radius = 24.0;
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

    // 顶部 1px 高光，强化"面板边界"而不需要重边框。
    const QColor topLine = Theme::isDark() ? QColor(255, 255, 255, 18)
                                           : theme.outlineVariant;
    painter.setPen(QPen(topLine, 1.0));
    painter.drawLine(QPointF(radius, 0.5), QPointF(width() - radius, 0.5));

    // ---- 把手：40x4 圆角横条，水平居中 ----
    const QRectF handleRect((width() - kHandleWidth) / 2.0, kHandleTopMargin,
                            kHandleWidth, kHandleHeight);
    const bool hovered = m_handleHovered;
    QColor handle = theme.onSurfaceVariant;
    handle.setAlpha(hovered ? 130 : 80);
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
    // icon-only 按钮的图标是预先染色的位图，换主题后必须重建。
    if (auto *back = findChild<QPushButton *>(QStringLiteral("ipDetailBack"))) {
        back->setIcon(themedIcon(QStringLiteral(":/icons/arrow-back.svg"),
                                 Theme::palette().onSurfaceVariant, 20));
    }
    update();
}
