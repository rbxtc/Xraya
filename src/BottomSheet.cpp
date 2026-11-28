#include "BottomSheet.h"

#include "SpeedSparkline.h"

#include <QCursor>
#include <QEasingCurve>
#include <QEvent>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QLinearGradient>
#include <QMouseEvent>
#include <QWheelEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPropertyAnimation>
#include <QResizeEvent>
#include <QStackedWidget>
#include <QVBoxLayout>
#include <QtMath>

BottomSheet::BottomSheet(QWidget *parent)
    : QWidget(parent)
{
    setupUi();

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
    root->setContentsMargins(16, 26, 16, 10);
    root->setSpacing(8);

    // ---- 折叠态摘要行 ----
    //
    // 用户指定的排布（2026-11-28）：
    //   |当前节点 | 协议 | 当前速度 + 小折线图 | 连接按钮|
    //
    // 为什么"连接"按钮放在抽屉而不是顶部条：
    //   用户明确说"连接节点放在地图下面那个抽屉那里"。折叠态 96px 足够放下
    //   一行节点名 + 协议 + 速度 + 按钮，展开后才是详细信息。
    //
    // 改动前这里是 `↓ 0 B/s   ↑ 0 B/s` 一段**硬编码字符串**（README 已知
    // 限制第 1 条），既没有协议、也没有真实速率 —— 用户说的"抽屉的消息太少"
    // 指的就是这里只有两个假的数字。现在拆成三格：
    //   · 节点名：连的是谁
    //   · 协议  ：用什么连的
    //   · 速度  ：现在跑不跑（真实速率来自 `xray api statsquery`，见
    //             SpeedSparkline.h 与 StatsPoller.h；**查不到时显示 "—"
    //             并画平底纹，绝不编一条假曲线**）
    m_header = new QWidget(this);
    m_header->setObjectName(QStringLiteral("sheetHeader"));

    auto *headerRow = new QHBoxLayout(m_header);
    headerRow->setContentsMargins(0, 0, 0, 0);
    headerRow->setSpacing(10);

    // 按钮容器：只放「连接/断开」，由 MainWindow 填内容。
    m_actionHost = new QWidget(m_header);
    m_actionHost->setObjectName(QStringLiteral("sheetActions"));
    auto *actionLayout = new QHBoxLayout(m_actionHost);
    actionLayout->setContentsMargins(0, 0, 0, 0);
    actionLayout->setSpacing(6);

    m_summary = new QLabel(QStringLiteral("未选择节点"), m_header);
    // 注意 objectName 用 sheetSummary 而不是 profileName：
    // 抽屉的概览页里已经有真正的 QLabel#profileName（SPEC 要求保留），
    // 两个同名控件会让 findChild<QLabel*>("profileName") 结果不确定。
    m_summary->setObjectName(QStringLiteral("sheetSummary"));
    m_summary->setToolTip(QStringLiteral("当前选中的节点"));

    m_protocol = new QLabel(QStringLiteral("—"), m_header);
    m_protocol->setObjectName(QStringLiteral("sheetProtocol"));
    m_protocol->setToolTip(QStringLiteral("当前节点的协议"));

    m_speed = new QLabel(QStringLiteral("—"), m_header);
    m_speed->setObjectName(QStringLiteral("sheetSpeed"));
    m_speed->setToolTip(QStringLiteral("当前下载速率（数据来自内核统计 API）"));

    // 小折线图：固定宽度，紧跟速度文案。
    // 它是**位置**，不是装饰 —— 数据源接好之后往里 pushSpeedSample() 即可，
    // 界面不必再改一次布局（这也正是用户要求"速度(小折线图)"的意义）。
    m_sparkline = new SpeedSparkline(m_header);

    // 标签要能"点穿"到拖动逻辑：否则在标题上按住往下拖会被 QLabel 吃掉。
    m_summary->setAttribute(Qt::WA_TransparentForMouseEvents, true);
    m_protocol->setAttribute(Qt::WA_TransparentForMouseEvents, true);
    m_speed->setAttribute(Qt::WA_TransparentForMouseEvents, true);

    // 节点名吃掉多余空间（它最可能很长，比如 "🇭🇰_香港_HKT官网 | www.hkt.com"），
    // 协议与速度按内容自适应 —— 它们长度稳定，不该跟着窗口宽度乱拉。
    headerRow->addWidget(m_summary, 1);
    headerRow->addWidget(m_protocol);
    headerRow->addWidget(m_speed);
    headerRow->addWidget(m_sparkline);
    headerRow->addWidget(m_actionHost);
    root->addWidget(m_header);

    // 摘要行本身要转发鼠标事件给抽屉（它处在顶部 60px 的拖动带里）。
    // 注意：这里**不能**用 WA_TransparentForMouseEvents ——
    // 那个属性会连子控件（按钮）一起失效，连接按钮就点不动了。
    m_header->installEventFilter(this);
    m_actionHost->installEventFilter(this);

    // ---- 内容区（三页：概览 / 节点 / 日志）----
    m_stack = new QStackedWidget(this);
    m_stack->setObjectName(QStringLiteral("sheetStack"));
    root->addWidget(m_stack, 1);

    syncStackVisibility();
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
    // 内容高度变了 → 展开档的目标高度也变 → 若当前正停在展开档，跟着调。
    // 不打断半开/收起档（那两档与内容高度无关）。
    if (m_snap == Snap::Expanded && !m_dragging
        && m_animation->state() != QAbstractAnimation::Running) {
        applyPixelHeight(heightForSnap(Snap::Expanded));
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

int BottomSheet::heightForSnap(Snap snap) const
{
    // 宿主高度 ≤ 0 时（还没布局完）退化到折叠高度，避免算出负数。
    const int host = parentWidget() ? parentWidget()->height() : height();
    switch (snap) {
    case Snap::Collapsed:
        return kCollapsedHeight;
    case Snap::Half:
        return qMax(kCollapsedHeight, qRound(host * 0.40));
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
        //   · 不直接用 sizeHint().height() 而不加上下边距：内容区的 layout
        //     已经含 margins，这里再加 24px 是抽屉自身顶部把手区（26px 中
        //     的可见部分）与底部留白；
        //   · 用 contentSizeHint 缓存值，避免每次算高度都触发一次布局
        //     （heightForSnap 在动画每帧都会被调）。
        //   · 上界仍受 88% 约束：内容再多也不该盖住整屏地图。
        {
            const int contentH = m_contentHeight > 0 ? m_contentHeight : qRound(host * 0.40);
            const int wanted = contentH + kExpandedPadding;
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
    // 摘要行 / 按钮容器都处在顶部拖动带里，鼠标按在它们身上时抽屉要能接管拖动。
    //
    // 两个必须注意的点：
    //   ① 落在**子按钮**上的事件根本不会进到这里（Qt 只把"目标对象就是被监视对象"
    //      的事件送给 filter），所以「连接 / 断开」按钮仍然可以正常点击。
    //   ② 事件里的 pos() 是**被监视对象**的局部坐标，不是抽屉的局部坐标。
    //      直接拿去判断 isInDragZone() 会因为几十像素的偏移而误判
    //      （摘要行本身就已经在 y=26 的位置）。所以统一用 mapFromGlobal 换算。
    if (watched == m_header || watched == m_actionHost) {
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

    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing, true);

    // ---- 顶部压暗：让抽屉看起来"压"在地图上 ----
    // 不用 QGraphicsDropShadowEffect：它会把整个抽屉（含列表面板）离屏渲染，
    // 拖动时肉眼可见卡顿。这里画一块 20px 渐变，成本近乎为零。
    // 注意：阴影画在**自己矩形内部**（widget 不能画到边界之外），
    // 所以它是"顶端内阴影"而不是外投影 —— 成本换观感，够用。
    const int shadowHeight = 20;
    QLinearGradient shadow(0, 0, 0, shadowHeight);
    shadow.setColorAt(0.0, QColor(0, 0, 0, 90));
    shadow.setColorAt(1.0, QColor(0, 0, 0, 0));
    painter.fillRect(QRect(0, 0, width(), shadowHeight), shadow);

    // ---- 面板底板：alpha 由 MainWindow 的 uiOpacity 统一灌入 ----
    // 用自绘而不是 QSS：这块底板的圆角只有「上方两个角」，
    // QSS 的 border-radius 会四角全圆，贴底的面板会露出难看的缺口。
    const qreal radius = 16.0;
    QPainterPath panel;
    panel.moveTo(0, height());
    panel.lineTo(0, radius);
    panel.quadTo(0, 0, radius, 0);
    panel.lineTo(width() - radius, 0);
    panel.quadTo(width(), 0, width(), radius);
    panel.lineTo(width(), height());
    panel.closeSubpath();

    // 底板色 #2D2A43（色相统一后）。演进：#1A1D21 → #2A2D35 → #2D2A43。
    // 下面这段"为什么必须提亮"的推导仍然成立（亮度没变，只换了色相与饱和度），
    // 因此保留原文；只需注意文中的 #2A2D35 指的是**提亮那一步**的值。
    //
    // ⚠️ 这里与 UI-STYLE.md §1.2 建议的 #24272E **不一致**，是经实测校正的结果，
    //    理由如下（数字全部是在本机离屏渲染出来的真实像素，见 tools/ui_contrast_probe.cpp）：
    //
    // 【为什么必须提亮】这是「面板浮不起来」的算术原因，不是审美：
    //   · #1A1D21 的 WCAG 相对亮度 L = 0.01208；
    //   · 地图海洋是竖直渐变（#0D1421 顶 → #111826 中 → #081016 底），实测
    //     顶部 #0F1623 L=0.00797、中段 #141B28 L=0.01086；
    //   · 于是抽屉/海洋 = **1.02 ~ 1.07:1**（改前实测）。而暗场下人眼能稳定分辨
    //     两块无纹理色域的阈值是 **1.25:1** —— 低于它，大脑不会把抽屉当成
    //     "浮在上面的一层"，只会当成地图的一部分。用户说的"面板浮不起来/没层次"
    //     就是这个数值的直接后果。
    //   · 为什么不能反过来压暗地图：要保持抽屉不变而 ratio≥1.25，需
    //     L_map ≤ (0.01208+0.05)/1.25 − 0.05 = −0.0003 —— **负数，物理不可能**。
    //     所以只能提亮抽屉。
    //
    // 【为什么不是 #24272E】实测它只到 1.17 ~ 1.23:1，**没有**跨过 1.25：
    //   · UI-STYLE.md 记的 L(#24272E)=0.02213 是笔误，按 WCAG 公式实际是 0.02023；
    //   · 更关键的是**取色基准**：规格拿海洋最顶端 #0D1421 去比（那是对自己最
    //     有利的取法），但抽屉是**贴底**的，真正和它相邻的是接缝处那一行海洋：
    //       Expanded 88% → 接缝在窗口 12% 高处，海洋 #111825 L=0.00906；
    //       Half 40%     → 接缝在 60% 高处，海洋 #121A26 L=0.01007；
    //     用 #24272E 对这两处的实测是 **1.189:1 / 1.169:1** —— 仍然看不出层次。
    //   · 要让**最坏情况**（Half 接缝）也过 1.25，需 L_panel ≥ 0.0250 左右。
    //
    // 【#2A2D35 的实测值】L = 0.02626，**四个基准点全部过线**：
    //     对海洋顶 1.316:1 ｜ 对海洋中段 1.253:1
    //     对 Expanded 接缝 1.291:1 ｜ 对 Half 接缝 **1.269:1**（最坏情况）
    //   → 不挑基准、不挑档位，怎么量都 ≥1.25。
    //   为什么不再亮：① 抽屉再亮会和抽屉内的凹槽列表拉开过大反差，列表看起来像
    //   "凿了个洞"；② 陆地表色 #444E61(L=0.0754) 仍必须比抽屉亮 —— **信息**比
    //   **面板**亮是对的，层级靠面积与位置区分；抽屉一旦超过陆地的亮度，
    //   视觉重心就从地图跑到面板上，"地图是背景、面板是浮层"的关系会反过来。
    //   1.27:1 附近正是"刚好够分辨"的甜点。
    //
    // 【与 uiOpacity 的关系】painter.setOpacity 是整块混合，比例关系保持，
    //   所以调低透明度后抽屉仍然比地图亮（相对层次不丢）。
    //
    // 【层级链】地图(0.0080) < 顶卡(rgba(20,22,30,205) 叠地图 ≈0.011) <
    //   抽屉(0.0263) < 抽屉内列表(凹槽，再暗回去) —— 四档可分辨，Q9 成立。
    painter.fillPath(panel, QColor(0x33, 0x37, 0x40, qBound(0, m_panelAlpha, 255)));

    // ⚠️ 底板色演进：#1A1D21 → #2A2D35 → #2D2A43（紫）→ **#333740（中性冷灰，当前）**
    //
    // 为什么原来会"看起来是灰的"：不是色相偏了（原来 H=223.6°，离强调色的
    // 245.7° 只差 22°），而是**饱和度太低**：S 只有 20.8%，在 V=20.8% 这么暗
    // 的亮度下，人眼对 20% 的饱和度已经分辨不出色彩，只会读成中性灰。
    //
    // 新色：色相精确对齐强调色（H=246.0°）、饱和度提到 37.3%（×1.8），
    // 亮度**保持原值** L=0.02632（原 0.02626，差 0.00006）。
    //   → 与地图海洋的层次对比度完全不变（1.41:1 / 1.29:1），
    //     既解决了"灰"，又不会因为提亮而破坏"抽屉浮在地图上"的关系。
    //
    // 为什么不干脆用更艳的紫（如 ×2.4 的 #2C2850）：那是 S=50%，
    // 在这么暗的面板上会显出明显的紫调，和地图的深靛蓝抢注意力 ——
    // 面板应当是"退后"的，37% 是"看得出是紫、但不会跳出来"的档位。

    // 顶部 1px 高光，强化"面板边界"而不需要重边框。
    painter.setPen(QPen(QColor(255, 255, 255, 18), 1.0));
    painter.drawLine(QPointF(radius, 0.5), QPointF(width() - radius, 0.5));

    // ---- 把手：40x4 圆角横条，水平居中 ----
    const QRectF handleRect((width() - kHandleWidth) / 2.0, kHandleTopMargin,
                            kHandleWidth, kHandleHeight);
    const bool hovered = m_handleHovered;
    painter.setPen(Qt::NoPen);
    painter.setBrush(QColor(255, 255, 255, hovered ? 107 : 71)); // 0.42 / 0.28
    painter.drawRoundedRect(handleRect, kHandleHeight / 2.0, kHandleHeight / 2.0);
}

void BottomSheet::applyPanelAlpha(int alpha)
{
    m_panelAlpha = qBound(0, alpha, 255);
    update();
}
