#include "ProfilesPage.h"
#include "SubscriptionDialog.h"

#include "ConfigBuilder.h"
#include "NodeEditorDialog.h"
#include "Profile.h"
#include "ProfileStore.h"
#include "QrCode.h"
#include "Redact.h"
#include "Settings.h"
#include "ShareUri.h"
#include "Subscription.h"
#include "Theme.h"
#include "UriParser.h"

#include <QAction>
#include <QApplication>
#include <QClipboard>
#include <QColor>
#include <QCursor>
#include <QDate>
#include <QDateTime>
#include <QFileDialog>
#include <QFont>
#include <QFontDatabase>
#include <QSaveFile>
#include <QFontMetrics>
#include <QFrame>
#include <QHash>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QIcon>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QItemSelectionModel>
#include <QPainter>
#include <QPainterPath>
#include <QPersistentModelIndex>
#include <QScreen>
#include <QPixmap>
#include <QPushButton>
#include <QScrollArea>
#include <QScrollBar>
#include <QSet>
#include <QStackedWidget>
#include <QStyle>
#include <QStyleOptionViewItem>
#include <QWheelEvent>
#include <QStyledItemDelegate>
#include <QTreeWidget>
#include <QTimer>
#include <QTreeWidgetItem>
#include <QUrl>
#include <QVBoxLayout>

#include <algorithm>
#include <limits>

namespace {

constexpr int kRoleKind = Qt::UserRole;          // "group" | "profile"
constexpr int kRoleId = Qt::UserRole + 1;        // subscriptionId / profileId
constexpr int kRoleLatencyText = Qt::UserRole + 2;
constexpr int kRoleLatencyLevel = Qt::UserRole + 3;
constexpr int kRoleConnected = Qt::UserRole + 4;
constexpr int kRoleLatencySort = Qt::UserRole + 5;
constexpr int kRoleBaseToolTip = Qt::UserRole + 6;

constexpr const char *kKindGroup = "group";
constexpr const char *kKindProfile = "profile";

constexpr int kIconPixels = 16;

QIcon themedIcon(const QString &resourcePath, const QColor &color, int pixels = kIconPixels)
{
    const QIcon source(resourcePath);
    if (source.isNull())
        return source;

    QPixmap glyph = source.pixmap(QSize(pixels, pixels), QIcon::Normal, QIcon::Off);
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

QString quotaBytes(qint64 bytes)
{
    const double value = static_cast<double>(qMax<qint64>(0, bytes));
    if (value < 1024.0)
        return QStringLiteral("%1 B").arg(qRound64(value));
    if (value < 1024.0 * 1024.0)
        return QStringLiteral("%1 KB").arg(value / 1024.0, 0, 'f', 1);
    if (value < 1024.0 * 1024.0 * 1024.0)
        return QStringLiteral("%1 MB").arg(value / (1024.0 * 1024.0), 0, 'f', 1);
    return QStringLiteral("%1 GB").arg(value / (1024.0 * 1024.0 * 1024.0), 0, 'f', 2);
}

QString shortTime(const QDateTime &utc)
{
    if (!utc.isValid())
        return QString();
    const QDateTime local = utc.toLocalTime();
    if (local.date() == QDate::currentDate())
        return local.time().toString(QStringLiteral("HH:mm"));
    return local.toString(QStringLiteral("MM-dd"));
}

QColor disabledText() { return Theme::palette().textDisabled; }
QColor profileText() { return Theme::palette().onSurfaceVariant; }
QColor groupText() { return Theme::palette().onSurface; }
QColor metaText() { return Theme::palette().textTertiary; }

enum class RowAction {
    Connect = 0,
    Latency = 1,
    Copy = 2,
    Edit = 3,
    Delete = 4,
};

constexpr int kRowActionCount = 5;
constexpr int kRowActionSize = 26;
constexpr int kRowActionGap = 4;
constexpr int kRowActionMargin = 10;

QRect rowActionRect(const QRect &cell, int index)
{
    const int total = kRowActionCount * kRowActionSize + (kRowActionCount - 1) * kRowActionGap;
    const int left = cell.right() - kRowActionMargin - total + 1;
    return QRect(left + index * (kRowActionSize + kRowActionGap),
                 cell.center().y() - kRowActionSize / 2, kRowActionSize, kRowActionSize);
}

int rowActionAt(const QRect &cell, const QPoint &pos)
{
    for (int i = 0; i < kRowActionCount; ++i) {
        if (rowActionRect(cell, i).contains(pos))
            return i;
    }
    return -1;
}

class MorePopup : public QWidget
{
public:
    explicit MorePopup(QWidget *parent)
        : QWidget(parent, Qt::Popup | Qt::FramelessWindowHint)
    {
        setAttribute(Qt::WA_TranslucentBackground, true);
    }

protected:
    void paintEvent(QPaintEvent *) override
    {
        const Theme::Palette &p = Theme::palette();
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing, true);
        const QRectF box = QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5);
        painter.setPen(QPen(p.outlineVariant, 1.0));
        painter.setBrush(p.surfaceHigh);
        painter.drawRoundedRect(box, 16, 16);
    }
};

class ChipScrollArea : public QScrollArea
{
public:
    explicit ChipScrollArea(QWidget *parent = nullptr)
        : QScrollArea(parent)
    {
    }

protected:
    void wheelEvent(QWheelEvent *event) override
    {
        QScrollBar *bar = horizontalScrollBar();
        if (bar && bar->maximum() > 0) {
            bar->setValue(bar->value() - event->angleDelta().y());
            event->accept();
            return;
        }
        QScrollArea::wheelEvent(event);
    }
};

class ProfileTree : public QTreeWidget
{
public:
    explicit ProfileTree(QWidget *parent = nullptr)
        : QTreeWidget(parent)
    {
        setMouseTracking(true);
        viewport()->setAttribute(Qt::WA_Hover, true);
    }

    std::function<void(const QString &, RowAction)> rowActionHandler;

protected:
    void keyPressEvent(QKeyEvent *event) override
    {
        if ((event->key() == Qt::Key_Return || event->key() == Qt::Key_Enter)
            && event->modifiers().testAnyFlags(Qt::ControlModifier | Qt::AltModifier
                                               | Qt::ShiftModifier | Qt::MetaModifier) == false
            && currentIndex().data(kRoleKind).toString() == QLatin1String(kKindProfile)
            && (currentIndex().flags() & Qt::ItemIsEnabled)) {
            if (!event->isAutoRepeat() && rowActionHandler)
                rowActionHandler(currentIndex().data(kRoleId).toString(), RowAction::Connect);
            event->accept();
            return;
        }
        QTreeWidget::keyPressEvent(event);
    }

    void drawRow(QPainter *painter, const QStyleOptionViewItem &option,
                 const QModelIndex &index) const override
    {
        if (index.data(kRoleKind).toString() != QLatin1String(kKindProfile)) {
            const bool groupSelected = selectionModel() && selectionModel()->isSelected(index);
            if (groupSelected) {
                painter->save();
                painter->setRenderHint(QPainter::Antialiasing, true);
                painter->setPen(Qt::NoPen);
                painter->setBrush(Theme::palette().secondaryContainer);
                painter->drawRoundedRect(option.rect.adjusted(8, 3, -8, -3), 14, 14);
                painter->restore();
            }
            QStyleOptionViewItem groupOption(option);
            if (groupSelected)
                groupOption.state &= ~QStyle::State_Selected;
            QTreeView::drawRow(painter, groupOption, index);
            return;
        }

        const Theme::Palette &p = Theme::palette();
        const bool selected = selectionModel() && selectionModel()->isSelected(index);
        const bool connected = index.data(kRoleConnected).toBool();

        const QRect rowRect = option.rect.adjusted(8, 3, -8, -3);
        QColor background = Qt::transparent;
        if (selected)
            background = p.secondaryContainer;
        else if (connected)
            background = p.successContainer;
        else if (option.state & QStyle::State_MouseOver)
            background = p.surfaceHigh;

        if (background.alpha() > 0) {
            painter->save();
            painter->setRenderHint(QPainter::Antialiasing, true);
            painter->setPen(Qt::NoPen);
            painter->setBrush(background);
            painter->drawRoundedRect(rowRect, 14, 14);
            painter->restore();
        }
        if (connected) {
            painter->save();
            painter->setRenderHint(QPainter::Antialiasing, true);
            painter->setPen(Qt::NoPen);
            painter->setBrush(p.success);
            painter->drawRoundedRect(QRect(rowRect.left() + 4, rowRect.top() + 8, 3,
                                           rowRect.height() - 16),
                                     1.5, 1.5);
            painter->restore();
        }

        QTreeView::drawRow(painter, option, index);
    }

    void drawBranches(QPainter *painter, const QRect &rect,
                      const QModelIndex &index) const override
    {
        if (index.data(kRoleKind).toString() == QLatin1String(kKindProfile))
            return;
        QTreeView::drawBranches(painter, rect, index);
    }

    void mouseMoveEvent(QMouseEvent *event) override
    {
        QTreeWidget::mouseMoveEvent(event);
        const QModelIndex index = indexAt(event->position().toPoint());
        const bool onAction =
            index.isValid() && index.column() == 1
            && index.data(kRoleKind).toString() == QLatin1String(kKindProfile)
            && rowActionAt(visualRect(index), event->position().toPoint()) >= 0;
        viewport()->setCursor(onAction ? Qt::PointingHandCursor : Qt::ArrowCursor);
        viewport()->update();
    }

    void leaveEvent(QEvent *event) override
    {
        viewport()->setCursor(Qt::ArrowCursor);
        viewport()->update();
        QTreeWidget::leaveEvent(event);
    }

    void mousePressEvent(QMouseEvent *event) override
    {
        m_pressedAction = -1;
        m_pressedIndex = QPersistentModelIndex();
        if (event->button() == Qt::LeftButton) {
            const QModelIndex index = indexAt(event->position().toPoint());
            if (index.isValid() && index.column() == 1
                && index.data(kRoleKind).toString() == QLatin1String(kKindProfile)
                && (index.flags() & Qt::ItemIsEnabled)) {
                m_pressedAction = rowActionAt(visualRect(index), event->position().toPoint());
                if (m_pressedAction >= 0) {
                    m_pressedIndex = index;
                    event->accept();
                    return;
                }
            }
            if (index.isValid() && index.column() == 0
                && index.data(kRoleKind).toString() == QLatin1String(kKindProfile)
                && (index.flags() & Qt::ItemIsEnabled)) {
                const QRect cell = visualRect(index);
                const int x = event->position().toPoint().x();
                if (x >= cell.left() + 14 && x <= cell.left() + 38) {
                    const QModelIndex rowIndex = index.sibling(index.row(), 0);
                    const auto command = selectionModel()->isSelected(rowIndex)
                        ? QItemSelectionModel::Deselect
                        : (selectionMode() == QAbstractItemView::SingleSelection
                               ? QItemSelectionModel::ClearAndSelect
                               : QItemSelectionModel::Select);
                    selectionModel()->setCurrentIndex(rowIndex, QItemSelectionModel::NoUpdate);
                    selectionModel()->select(rowIndex, command | QItemSelectionModel::Rows);
                    event->accept();
                    return;
                }
            }
        }
        QTreeWidget::mousePressEvent(event);
    }

    void mouseReleaseEvent(QMouseEvent *event) override
    {
        const QPersistentModelIndex pressed = m_pressedIndex;
        const int pressedAction = m_pressedAction;
        m_pressedIndex = QPersistentModelIndex();
        m_pressedAction = -1;
        if (event->button() == Qt::LeftButton && pressed.isValid() && pressedAction >= 0) {
            const QModelIndex index = indexAt(event->position().toPoint());
            if (index == pressed && (index.flags() & Qt::ItemIsEnabled)
                && rowActionAt(visualRect(index), event->position().toPoint()) == pressedAction
                && rowActionHandler) {
                rowActionHandler(index.data(kRoleId).toString(),
                                 static_cast<RowAction>(pressedAction));
            }
            event->accept();
            return;
        }
        QTreeWidget::mouseReleaseEvent(event);
    }

private:
    QPersistentModelIndex m_pressedIndex;
    int m_pressedAction = -1;
};

class ProfileTreeItem : public QTreeWidgetItem
{
public:
    using QTreeWidgetItem::QTreeWidgetItem;

    bool operator<(const QTreeWidgetItem &other) const override
    {
        const int left = data(0, kRoleLatencySort).toInt();
        const int right = other.data(0, kRoleLatencySort).toInt();
        return left != right ? left < right : text(0).localeAwareCompare(other.text(0)) < 0;
    }
};

class ProfileItemDelegate : public QStyledItemDelegate
{
public:
    explicit ProfileItemDelegate(QObject *parent = nullptr)
        : QStyledItemDelegate(parent)
    {
    }

    QSize sizeHint(const QStyleOptionViewItem &option, const QModelIndex &index) const override
    {
        if (index.data(kRoleKind).toString() == QLatin1String(kKindProfile))
            return QSize(option.rect.width(), 54);
        return QStyledItemDelegate::sizeHint(option, index);
    }

    void paint(QPainter *painter, const QStyleOptionViewItem &option,
               const QModelIndex &index) const override
    {
        if (index.data(kRoleKind).toString() != QLatin1String(kKindProfile)) {
            QStyledItemDelegate::paint(painter, option, index);
            return;
        }

        const Theme::Palette &p = Theme::palette();
        const bool selected = selectionModelSelected(option);
        const bool connected = index.data(kRoleConnected).toBool();
        const bool enabled = index.flags() & Qt::ItemIsEnabled;

        QColor textColor = enabled ? (selected ? p.onSecondaryContainer : p.onSurface)
                                   : p.textDisabled;
        if (connected && !selected)
            textColor = p.onSurface;
        if (!enabled)
            textColor = p.textDisabled;

        painter->save();
        painter->setRenderHint(QPainter::Antialiasing, true);

        if (index.column() == 0) {
            const QRectF checkRect(option.rect.left() + 18,
                                   option.rect.center().y() - 7.0, 14.0, 14.0);
            if (selected) {
                painter->setPen(Qt::NoPen);
                painter->setBrush(p.primary);
                painter->drawRoundedRect(checkRect, 4, 4);
                QPainterPath tick;
                tick.moveTo(checkRect.left() + 3.5, checkRect.center().y());
                tick.lineTo(checkRect.center().x() - 0.5, checkRect.bottom() - 4.0);
                tick.lineTo(checkRect.right() - 3.0, checkRect.top() + 4.0);
                painter->setPen(QPen(p.onPrimary, 1.8, Qt::SolidLine, Qt::RoundCap,
                                     Qt::RoundJoin));
                painter->setBrush(Qt::NoBrush);
                painter->drawPath(tick);
            } else {
                painter->setPen(QPen(enabled ? p.outline : p.textDisabled, 1.3));
                painter->setBrush(Qt::NoBrush);
                painter->drawRoundedRect(checkRect, 4, 4);
            }

            QFont font = option.font;
            font.setPixelSize(13);
            font.setWeight(QFont::Medium);
            painter->setFont(font);
            painter->setPen(textColor);
            const int left = option.rect.left() + 40;
            int badgeWidth = 0;
            if (connected) {
                QFont badgeFont = font;
                badgeFont.setPixelSize(10);
                badgeFont.setWeight(QFont::DemiBold);
                const QFontMetrics badgeMetrics(badgeFont);
                badgeWidth = badgeMetrics.horizontalAdvance(QStringLiteral("使用中")) + 12;
                const QRect badgeRect(option.rect.right() - badgeWidth - 8,
                                      option.rect.center().y() - 9, badgeWidth, 18);
                QColor badgeBg = p.success;
                badgeBg.setAlpha(36);
                painter->setPen(Qt::NoPen);
                painter->setBrush(badgeBg);
                painter->drawRoundedRect(badgeRect, 9, 9);
                painter->setPen(p.success);
                painter->setFont(badgeFont);
                painter->drawText(badgeRect, Qt::AlignCenter, QStringLiteral("使用中"));
                painter->setFont(font);
                painter->setPen(textColor);
            }
            const QRect textRect(left, option.rect.top(),
                                 qMax(0, option.rect.right() - left - 8
                                            - (badgeWidth > 0 ? badgeWidth + 6 : 0)),
                                 option.rect.height());
            const QFontMetrics metrics(font);
            const QString name = metrics.elidedText(index.data(Qt::DisplayRole).toString(),
                                                    Qt::ElideRight, textRect.width());
            painter->drawText(textRect, Qt::AlignLeft | Qt::AlignVCenter, name);
        } else {
            QFont font = option.font;
            font.setPixelSize(11);
            painter->setFont(font);
            const QFontMetrics metrics(font);
            const QString meta = index.data(Qt::DisplayRole).toString();
            const QString latency = index.data(kRoleLatencyText).toString();
            const int level = index.data(kRoleLatencyLevel).toInt();

            const bool hovered = enabled && (option.state & QStyle::State_MouseOver);
            if (hovered) {
                const QColor glyphColor = selected ? p.onSecondaryContainer : p.primary;
                const struct
                {
                    const char *icon;
                    QColor color;
                    int diameter;
                } actions[kRowActionCount] = {
                    {":/icons/power.svg", glyphColor, kRowActionSize},
                    {":/icons/signal.svg", glyphColor, kRowActionSize},
                    {":/icons/copy.svg", glyphColor, kRowActionSize},
                    {":/icons/edit.svg", glyphColor, kRowActionSize},
                    {":/icons/trash.svg", p.danger, kRowActionSize},
                };
                for (int i = 0; i < kRowActionCount; ++i) {
                    const QRect circle = rowActionRect(option.rect, i);
                    QColor bubble = actions[i].color;
                    bubble.setAlpha(selected ? 24 : 18);
                    painter->setPen(Qt::NoPen);
                    painter->setBrush(bubble);
                    painter->drawEllipse(circle);
                    const QIcon icon = themedIcon(QString::fromLatin1(actions[i].icon),
                                                  actions[i].color, 14);
                    if (!icon.isNull()) {
                        icon.paint(painter, circle, Qt::AlignCenter, QIcon::Normal,
                                   QIcon::Off);
                    }
                }
            } else {
                int badgeWidth = 0;
                if (!latency.isEmpty()) {
                    QFont badgeFont = QFontDatabase::systemFont(QFontDatabase::FixedFont);
                    badgeFont.setPixelSize(11);
                    const QFontMetrics badgeMetrics(badgeFont);
                    badgeWidth = badgeMetrics.horizontalAdvance(latency) + 16;
                    const QColor badge = level == 1 ? p.success
                                                     : level == 2 ? p.warning
                                                                  : level == 3 ? p.danger
                                                                               : p.textTertiary;
                    QColor badgeBg = badge;
                    badgeBg.setAlpha(32);
                    const QRect badgeRect(option.rect.right() - badgeWidth - 10,
                                          option.rect.center().y() - 10, badgeWidth, 20);
                    painter->setPen(Qt::NoPen);
                    painter->setBrush(badgeBg);
                    painter->drawRoundedRect(badgeRect, 10, 10);
                    painter->setPen(badge);
                    painter->setFont(badgeFont);
                    painter->drawText(badgeRect, Qt::AlignCenter, latency);
                    painter->setFont(option.font);
                }

                painter->setPen(selected ? p.onSecondaryContainer : p.textTertiary);
                const int rightLimit =
                    option.rect.right() - 10 - (badgeWidth > 0 ? badgeWidth + 8 : 0);
                const QRect metaRect(option.rect.left(), option.rect.top(),
                                     qMax(0, rightLimit - option.rect.left()),
                                     option.rect.height());
                painter->drawText(metaRect, Qt::AlignRight | Qt::AlignVCenter,
                                  metrics.elidedText(meta, Qt::ElideRight, metaRect.width()));
            }
        }

        painter->restore();
    }

private:
    static bool selectionModelSelected(const QStyleOptionViewItem &option)
    {
        return option.state & QStyle::State_Selected;
    }
};

} // namespace

ProfilesPage::ProfilesPage(QWidget *parent)
    : M3::Page(QStringLiteral(":/icons/nodes.svg"), QStringLiteral("节点"),
               QStringLiteral("按订阅分组管理节点，可搜索、多选与批量删除。"), parent)
{
    buildUi();
}

ProfilesPage::~ProfilesPage() = default;

void ProfilesPage::buildUi()
{
    auto *layout = bodyLayout();

    auto *importButton = new M3::PillButton(QString(), this);
    importButton->setObjectName(QStringLiteral("fabButton"));
    importButton->setButtonSize(M3::ButtonSize::Large);
    importButton->setVariant(M3::ButtonVariant::Tonal);
    importButton->setIconOnly(true);
    importButton->setCornerRadius(18);
    importButton->setLeadingIcon(QStringLiteral(":/icons/download.svg"), 24);
    importButton->setToolTip(QStringLiteral("导入订阅：粘贴机场订阅链接，或直接粘贴分享链接文本"));
    m_importButton = importButton;
    connect(importButton, &QPushButton::clicked, this, &ProfilesPage::importRequested);

    auto *searchRow = new QHBoxLayout;
    searchRow->setSpacing(8);

    auto *searchField = new M3::SearchField(this);
    m_searchField = searchField;
    searchField->setEditObjectName(QStringLiteral("profileSearch"));
    searchField->setPlaceholderText(QStringLiteral("搜索节点 / 服务器 / 订阅名…"));
    m_search = searchField->lineEdit();
    connect(searchField, &M3::SearchField::textChanged, this, [this](const QString &) {
        rebuild();
    });
    searchRow->addWidget(searchField, 1);

    m_countLabel = new QLabel(this);
    m_countLabel->setObjectName(QStringLiteral("profileCount"));
    m_countLabel->setMinimumWidth(56);
    m_countLabel->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
    m_countLabel->setToolTip(QStringLiteral("命中数 / 节点总数"));
    searchRow->addWidget(m_countLabel);

    auto *sortRow = new QWidget(this);
    sortRow->setObjectName(QStringLiteral("profileSortRow"));
    auto *sortLayout = new QHBoxLayout(sortRow);
    sortLayout->setContentsMargins(2, 0, 2, 0);
    sortLayout->setSpacing(8);
    auto *sortLabel = new QLabel(QStringLiteral("排序"), sortRow);
    sortLabel->setObjectName(QStringLiteral("settingsHint"));
    sortLayout->addWidget(sortLabel);

    m_sortDropdown = new M3::Dropdown(this);
    m_sortDropdown->setObjectName(QStringLiteral("profileSortDropdown"));
    m_sortDropdown->addItem(QStringLiteral("默认顺序"));
    m_sortDropdown->addItem(QStringLiteral("按名称 A-Z"));
    m_sortDropdown->addItem(QStringLiteral("按协议"));
    m_sortDropdown->addItem(QStringLiteral("按延迟从低到高"));
    m_sortDropdown->setFixedWidth(160);
    connect(m_sortDropdown, &M3::Dropdown::currentIndexChanged, this,
            [this](int index) { setSortMode(index); });
    sortLayout->addWidget(m_sortDropdown);

    auto *multiSelectButton = new M3::PillButton(QStringLiteral("多选"), this);
    multiSelectButton->setObjectName(QStringLiteral("profileMultiSelectButton"));
    multiSelectButton->setButtonSize(M3::ButtonSize::Small);
    multiSelectButton->setVariant(M3::ButtonVariant::Tonal);
    multiSelectButton->setSelected(true);
    connect(multiSelectButton, &QPushButton::clicked, this, [this, multiSelectButton] {
        const bool enabling = m_tree->selectionMode() != QAbstractItemView::ExtendedSelection;
        if (!enabling) {
            const QModelIndex current = m_tree->currentIndex();
            m_tree->selectionModel()->select(current, QItemSelectionModel::ClearAndSelect
                                                         | QItemSelectionModel::Rows);
        }
        m_tree->setSelectionMode(enabling ? QAbstractItemView::ExtendedSelection
                                          : QAbstractItemView::SingleSelection);
        multiSelectButton->setSelected(enabling);
        multiSelectButton->setVariant(enabling ? M3::ButtonVariant::Tonal
                                               : M3::ButtonVariant::Outlined);
        multiSelectButton->refreshTheme();
    });
    sortLayout->addWidget(multiSelectButton);

    auto *selectAllInlineButton = new M3::PillButton(QStringLiteral("全选当前"), this);
    selectAllInlineButton->setObjectName(QStringLiteral("profileSelectAllButton"));
    selectAllInlineButton->setButtonSize(M3::ButtonSize::Small);
    selectAllInlineButton->setVariant(M3::ButtonVariant::Text);
    selectAllInlineButton->setLeadingIcon(QStringLiteral(":/icons/check.svg"), 14);
    connect(selectAllInlineButton, &QPushButton::clicked, this,
            &ProfilesPage::selectAllVisible);
    sortLayout->addWidget(selectAllInlineButton);

    m_moreButton = new M3::PillButton(QStringLiteral("更多"), this);
    m_moreButton->setObjectName(QStringLiteral("profileMoreButton"));
    m_moreButton->setButtonSize(M3::ButtonSize::Small);
    m_moreButton->setVariant(M3::ButtonVariant::Tonal);
    m_moreButton->setLeadingIcon(QStringLiteral(":/icons/chevron-down.svg"), 14);
    m_moreButton->setToolTip(QStringLiteral("真测速 / 批量更新 / 清理超时 / 新增与删除"));
    sortLayout->addStretch(1);
    sortLayout->addWidget(m_moreButton);
    layout->addLayout(searchRow);

    m_filterScroll = new ChipScrollArea(this);
    m_filterScroll->setObjectName(QStringLiteral("profileFilterScroll"));
    m_filterScroll->setFrameShape(QFrame::NoFrame);
    m_filterScroll->setWidgetResizable(true);
    m_filterScroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_filterScroll->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_filterScroll->setFixedHeight(40);
    m_filterScroll->viewport()->setAutoFillBackground(false);
    m_filterScroll->setStyleSheet(
        QStringLiteral("QScrollArea, QScrollArea > QWidget > QWidget { background: transparent; }"));

    m_filterChips = new QWidget(m_filterScroll);
    m_filterChips->setObjectName(QStringLiteral("profileFilterChips"));
    m_filterLayout = new QHBoxLayout(m_filterChips);
    m_filterLayout->setContentsMargins(2, 4, 2, 4);
    m_filterLayout->setSpacing(8);
    m_filterLayout->addStretch(1);
    m_filterScroll->setWidget(m_filterChips);
    layout->addWidget(m_filterScroll);
    layout->addWidget(sortRow);

    m_morePopup = new MorePopup(this);
    m_morePopup->setObjectName(QStringLiteral("profileMorePopup"));
    auto *moreLayout = new QVBoxLayout(m_morePopup);
    moreLayout->setContentsMargins(10, 10, 10, 10);
    moreLayout->setSpacing(4);

    auto *moreTitle = new QLabel(QStringLiteral("更多操作"), m_morePopup);
    moreTitle->setObjectName(QStringLiteral("profileMoreTitle"));
    moreLayout->addWidget(moreTitle);

    auto addMoreButton = [this, moreLayout](const QString &text, const QString &icon,
                                            const QString &objectName) {
        auto *button = new M3::PillButton(text, m_morePopup);
        button->setObjectName(objectName);
        button->setButtonSize(M3::ButtonSize::Small);
        button->setVariant(M3::ButtonVariant::Text);
        button->setLeadingIcon(icon, 16);
        button->setFixedWidth(228);
        moreLayout->addWidget(button);
        connect(button, &QPushButton::clicked, m_morePopup, &QWidget::hide);
        return button;
    };

    auto *bestButton = addMoreButton(QStringLiteral("选择最低延迟"),
                                     QStringLiteral(":/icons/signal.svg"),
                                     QStringLiteral("autoBestLatencyButton"));
    connect(bestButton, &QPushButton::clicked, this, [this] {
        QString bestId;
        int bestMs = std::numeric_limits<int>::max();
        for (const QString &id : visibleProfileIds()) {
            const int ms = m_latencyById.value(id).ms;
            const Profile *profile = m_store->find(id);
            if (!m_pendingLatency.contains(id) && ms >= 0 && ms < bestMs
                && profile && profile->supported && isKernelSupported(profile->protocol)) {
                bestMs = ms;
                bestId = id;
            }
        }
        if (bestId.isEmpty()) {
            emit statusMessage(QStringLiteral("还没有可用的延迟结果，请先测速"), 4000);
            return;
        }
        selectProfile(bestId);
        emit profileSelectionChanged(bestId);
        emit statusMessage(QStringLiteral("已选择延迟最低的节点（%1 ms）").arg(bestMs), 4000);
    });

    auto *updateAllButton = addMoreButton(QStringLiteral("更新全部订阅"),
                                          QStringLiteral(":/icons/refresh.svg"),
                                          QStringLiteral("updateAllSubscriptionsButton"));
    connect(updateAllButton, &QPushButton::clicked, this, [this] {
        if (!m_store || m_store->subscriptions().isEmpty()) {
            emit statusMessage(QStringLiteral("没有可更新的订阅"), 3000);
            return;
        }
        emit updateAllSubscriptionsRequested();
        emit statusMessage(QStringLiteral("正在依次更新订阅…"), 4000);
    });

    auto *clearTimeoutButton = addMoreButton(QStringLiteral("移除超时节点"),
                                             QStringLiteral(":/icons/trash.svg"),
                                             QStringLiteral("clearTimeoutButton"));
    connect(clearTimeoutButton, &QPushButton::clicked, this, [this] {
        if (!m_store)
            return;
        const QStringList ids = timeoutCandidates();
        if (ids.isEmpty()) {
            emit statusMessage(QStringLiteral("没有超时节点"), 3000);
            return;
        }
        if (!M3::Dialog::confirm(this, QStringLiteral("移除超时节点"),
                                 QStringLiteral("将删除 %1 个延迟测试超时的节点，此操作不可撤销。")
                                     .arg(ids.size()),
                                 QStringLiteral("删除"), QStringLiteral("取消"), true))
            return;
        // A nested dialog can dispatch connection, subscription and probe events.
        if (ids != timeoutCandidates() || !m_store->removeProfiles(ids))
            return;
        if (!persist())
            return;
        for (const QString &id : ids)
            m_latencyById.remove(id);
        emit statusMessage(QStringLiteral("已移除 %1 个超时节点").arg(ids.size()), 4000);
    });

    auto *clearAllButton = addMoreButton(QStringLiteral("清空节点"),
                                         QStringLiteral(":/icons/trash.svg"),
                                         QStringLiteral("clearAllProfilesButton"));
    connect(clearAllButton, &QPushButton::clicked, this, &ProfilesPage::clearAllProfiles);

    moreLayout->addSpacing(4);
    auto *moreSection = new QLabel(QStringLiteral("节点"), m_morePopup);
    moreSection->setObjectName(QStringLiteral("profileMoreSection"));
    moreLayout->addWidget(moreSection);
    for (auto *button : {clearTimeoutButton, clearAllButton}) {
        moreLayout->removeWidget(button);
        button->setVariant(M3::ButtonVariant::Error);
        moreLayout->addWidget(button);
    }

    connect(m_moreButton, &QPushButton::clicked, this, [this] {
        if (!m_morePopup)
            return;
        m_morePopup->adjustSize();
        const QPoint anchor =
            m_moreButton->mapToGlobal(QPoint(m_moreButton->width(), m_moreButton->height() + 6));
        QPoint position(anchor.x() - m_morePopup->width(), anchor.y());
        if (const QScreen *screen = m_moreButton->screen()) {
            const QRect available = screen->availableGeometry().adjusted(6, 6, -6, -6);
            if (position.y() + m_morePopup->height() > available.bottom())
                position.setY(m_moreButton->mapToGlobal(QPoint()).y() - m_morePopup->height() - 6);
            position.setX(qBound(available.left(), position.x(),
                                 qMax(available.left(), available.right() - m_morePopup->width() + 1)));
            position.setY(qMax(available.top(), position.y()));
        }
        m_morePopup->move(position);
        m_morePopup->show();
        m_morePopup->raise();
    });

    m_realLatencyProgressRow = new QWidget(this);
    m_realLatencyProgressRow->setObjectName(QStringLiteral("realLatencyProgressRow"));
    auto *progressRowLayout = new QHBoxLayout(m_realLatencyProgressRow);
    progressRowLayout->setContentsMargins(2, 0, 2, 0);
    progressRowLayout->setSpacing(10);
    m_realLatencyProgressLabel = new QLabel(m_realLatencyProgressRow);
    m_realLatencyProgressLabel->setObjectName(QStringLiteral("realLatencyProgressLabel"));
    m_realLatencyProgressLabel->setMinimumWidth(110);
    m_realLatencyProgress = new M3::LinearProgress(m_realLatencyProgressRow);
    m_realLatencyProgress->setObjectName(QStringLiteral("realLatencyProgress"));
    progressRowLayout->addWidget(m_realLatencyProgressLabel);
    progressRowLayout->addWidget(m_realLatencyProgress, 1);
    m_realLatencyProgressRow->setVisible(false);
    layout->addWidget(m_realLatencyProgressRow);

    m_batchBar = new QWidget(this);
    m_batchBar->setObjectName(QStringLiteral("profileBatchBar"));
    auto *batchLayout = new QHBoxLayout(m_batchBar);
    batchLayout->setContentsMargins(12, 6, 12, 6);
    batchLayout->setSpacing(8);
    m_selectedCountLabel = new QLabel(m_batchBar);
    m_selectedCountLabel->setObjectName(QStringLiteral("profileBatchCount"));
    batchLayout->addWidget(m_selectedCountLabel);
    batchLayout->addStretch(1);

    auto *testButton = new M3::PillButton(QStringLiteral("测速选中"), m_batchBar);
    testButton->setObjectName(QStringLiteral("profileBatchLatency"));
    testButton->setButtonSize(M3::ButtonSize::Small);
    testButton->setVariant(M3::ButtonVariant::Tonal);
    testButton->setLeadingIcon(QStringLiteral(":/icons/signal.svg"), 14);
    connect(testButton, &QPushButton::clicked, this, [this] {
        const QStringList ids = selectedProfileIds();
        if (ids.isEmpty())
            return;
        setLatencyProgress(0, ids.size());
        emit latencyTestRequested(ids);
    });
    batchLayout->addWidget(testButton);

    auto *exportButton = new M3::PillButton(QStringLiteral("导出链接"), m_batchBar);
    exportButton->setObjectName(QStringLiteral("profileBatchExport"));
    exportButton->setButtonSize(M3::ButtonSize::Small);
    exportButton->setVariant(M3::ButtonVariant::Text);
    exportButton->setLeadingIcon(QStringLiteral(":/icons/download.svg"), 14);
    connect(exportButton, &QPushButton::clicked, this, &ProfilesPage::exportSelectedLinks);
    batchLayout->addWidget(exportButton);

    auto *copyButton = new M3::PillButton(QStringLiteral("复制"), m_batchBar);
    copyButton->setObjectName(QStringLiteral("profileBatchCopy"));
    copyButton->setButtonSize(M3::ButtonSize::Small);
    copyButton->setVariant(M3::ButtonVariant::Tonal);
    copyButton->setLeadingIcon(QStringLiteral(":/icons/copy.svg"), 14);
    connect(copyButton, &QPushButton::clicked, this, &ProfilesPage::copySelectedAddresses);
    batchLayout->addWidget(copyButton);

    auto *cancelSelect = new M3::PillButton(QStringLiteral("取消选择"), m_batchBar);
    cancelSelect->setObjectName(QStringLiteral("profileBatchClearSelection"));
    cancelSelect->setButtonSize(M3::ButtonSize::Small);
    cancelSelect->setVariant(M3::ButtonVariant::Text);
    connect(cancelSelect, &QPushButton::clicked, this, [this] {
        m_tree->clearSelection();
        updateSelectionActions();
    });
    batchLayout->addWidget(cancelSelect);

    auto *deleteButton = new M3::PillButton(QStringLiteral("删除选中"), m_batchBar);
    deleteButton->setObjectName(QStringLiteral("profileBatchDelete"));
    deleteButton->setButtonSize(M3::ButtonSize::Small);
    deleteButton->setVariant(M3::ButtonVariant::Error);
    deleteButton->setLeadingIcon(QStringLiteral(":/icons/trash.svg"), 14);
    connect(deleteButton, &QPushButton::clicked, this, &ProfilesPage::onRemoveClicked);
    batchLayout->addWidget(deleteButton);
    m_batchBar->setVisible(false);
    layout->addWidget(m_batchBar);

    m_quotaCard = new M3::Card(M3::CardRole::SurfaceLow, 24, this);
    m_quotaCard->setObjectName(QStringLiteral("quotaCard"));
    auto *quotaLayout = new QVBoxLayout(m_quotaCard);
    quotaLayout->setContentsMargins(16, 12, 16, 12);
    quotaLayout->setSpacing(8);

    auto *quotaTop = new QHBoxLayout;
    quotaTop->setContentsMargins(0, 0, 0, 0);
    quotaTop->setSpacing(8);
    auto *quotaTitle = new QLabel(QStringLiteral("订阅流量"), m_quotaCard);
    quotaTitle->setObjectName(QStringLiteral("cardTitle"));
    m_quotaText = new QLabel(m_quotaCard);
    m_quotaText->setObjectName(QStringLiteral("quotaText"));
    m_quotaText->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
    quotaTop->addWidget(quotaTitle, 0);
    quotaTop->addStretch(1);
    quotaTop->addWidget(m_quotaText, 0);
    quotaLayout->addLayout(quotaTop);

    m_quotaProgress = new M3::LinearProgress(m_quotaCard);
    m_quotaProgress->setObjectName(QStringLiteral("quotaProgress"));
    quotaLayout->addWidget(m_quotaProgress);

    m_quotaExpire = new QLabel(m_quotaCard);
    m_quotaExpire->setObjectName(QStringLiteral("quotaExpire"));
    quotaLayout->addWidget(m_quotaExpire);
    m_quotaCard->setVisible(false);
    layout->addWidget(m_quotaCard);

    m_tree = new ProfileTree(this);
    m_tree->setObjectName(QStringLiteral("profileTree"));
    m_tree->setItemDelegate(new ProfileItemDelegate(m_tree));
    m_tree->setMouseTracking(true);
    m_tree->setColumnCount(2);
    m_tree->setHeaderHidden(true);
    m_tree->setRootIsDecorated(true);
    m_tree->setAlternatingRowColors(false);
    m_tree->setUniformRowHeights(false);
    m_tree->setSelectionMode(QAbstractItemView::ExtendedSelection);
    m_tree->setExpandsOnDoubleClick(true);
    m_tree->setContextMenuPolicy(Qt::CustomContextMenu);
    m_tree->header()->setSectionResizeMode(0, QHeaderView::Stretch);
    m_tree->header()->setSectionResizeMode(1, QHeaderView::Fixed);
    m_tree->setColumnWidth(1, 210);
    m_tree->header()->setStretchLastSection(false);

    m_stage = new QStackedWidget(this);
    m_stage->setObjectName(QStringLiteral("profileStage"));
    m_stage->addWidget(m_tree);

    auto *empty = new QWidget(m_stage);
    empty->setObjectName(QStringLiteral("emptyState"));
    auto *emptyLayout = new QVBoxLayout(empty);
    emptyLayout->setContentsMargins(32, 32, 32, 32);
    emptyLayout->setSpacing(8);
    emptyLayout->addStretch(1);

    auto *emptyBadge = new M3::Card(M3::CardRole::SurfaceHigh, 40, empty);
    emptyBadge->setFixedSize(80, 80);
    auto *emptyBadgeLayout = new QVBoxLayout(emptyBadge);
    emptyBadgeLayout->setContentsMargins(0, 0, 0, 0);
    auto *emptyIcon = new QLabel(emptyBadge);
    emptyIcon->setObjectName(QStringLiteral("emptyStateIcon"));
    emptyIcon->setAlignment(Qt::AlignCenter);
    m_emptyIcon = emptyIcon;
    emptyIcon->setPixmap(themedIcon(QStringLiteral(":/icons/nodes.svg"),
                                    Theme::palette().textTertiary, 44)
                             .pixmap(44, 44));
    emptyBadgeLayout->addWidget(emptyIcon, 0, Qt::AlignCenter);
    emptyLayout->addWidget(emptyBadge, 0, Qt::AlignHCenter);

    m_emptyTitle = new QLabel(empty);
    m_emptyTitle->setObjectName(QStringLiteral("emptyStateTitle"));
    m_emptyTitle->setAlignment(Qt::AlignCenter);
    emptyLayout->addWidget(m_emptyTitle);

    m_emptyHint = new QLabel(empty);
    m_emptyHint->setObjectName(QStringLiteral("emptyStateHint"));
    m_emptyHint->setAlignment(Qt::AlignCenter);
    m_emptyHint->setWordWrap(true);
    m_emptyHint->setMaximumWidth(360);
    m_emptyHint->setMinimumWidth(200);
    auto *hintRow = new QHBoxLayout;
    hintRow->setContentsMargins(0, 0, 0, 0);
    hintRow->setSpacing(0);
    hintRow->addStretch(1);
    hintRow->addWidget(m_emptyHint, 0);
    hintRow->addStretch(1);
    emptyLayout->addLayout(hintRow);

    m_emptyAction = new M3::PillButton(QStringLiteral("导入订阅"), empty);
    m_emptyAction->setObjectName(QStringLiteral("primaryButton"));
    m_emptyAction->setButtonSize(M3::ButtonSize::Medium);
    m_emptyAction->setVariant(M3::ButtonVariant::Filled);
    m_emptyAction->setLeadingIcon(QStringLiteral(":/icons/download.svg"), 18);
    connect(m_emptyAction, &QPushButton::clicked, this, &ProfilesPage::importRequested);
    emptyLayout->addSpacing(8);
    emptyLayout->addWidget(m_emptyAction, 0, Qt::AlignHCenter);
    emptyLayout->addStretch(1);

    m_stage->addWidget(empty);

    auto *listCard = new M3::Card(M3::CardRole::SurfaceContainer, 28, this);
    auto *listCardLayout = new QVBoxLayout(listCard);
    listCardLayout->setContentsMargins(8, 8, 8, 8);
    listCardLayout->setSpacing(0);
    listCardLayout->addWidget(m_stage);
    layout->addWidget(listCard, 1);
    updateEmptyState();

    connect(m_tree, &QTreeWidget::itemSelectionChanged, this, &ProfilesPage::onSelectionChanged);
    connect(m_tree, &QWidget::customContextMenuRequested,
            this, &ProfilesPage::showItemContextMenu);

    connect(m_tree, &QTreeWidget::itemDoubleClicked, this,
            [this](QTreeWidgetItem *item, int) {
                if (!item
                    || item->data(0, kRoleKind).toString() != QLatin1String(kKindProfile)) {
                    return;
                }
                const QString id = item->data(0, kRoleId).toString();
                if (id.isEmpty())
                    return;
                selectProfile(id);
                emit profileSelectionChanged(id);
                emit connectRequested(id);
            });

    {
        auto *tree = static_cast<ProfileTree *>(m_tree);
        tree->rowActionHandler = [this](const QString &id, RowAction action) {
            switch (action) {
            case RowAction::Connect:
                selectProfile(id);
                emit profileSelectionChanged(id);
                emit connectRequested(id);
                break;
            case RowAction::Latency:
                emit latencyTestRequested({id});
                break;
            case RowAction::Copy: {
                const Profile *p = m_store ? m_store->find(id) : nullptr;
                if (!p)
                    break;
                QString uri = ShareUri::build(*p);
                const QString raw = p->rawUri.trimmed();
                const bool rawUsable = !raw.isEmpty()
                                       && !raw.contains(QStringLiteral("***"))
                                       && !raw.contains(QStringLiteral("****"));
                if (uri.isEmpty() && rawUsable)
                    uri = raw;
                if (!uri.isEmpty()) {
                    QApplication::clipboard()->setText(uri);
                    emit statusMessage(QStringLiteral("已复制分享链接"), 3000);
                } else {
                    QApplication::clipboard()->setText(
                        QStringLiteral("%1:%2").arg(p->server).arg(p->port));
                    emit statusMessage(
                        QStringLiteral("分享链接不可用，已复制节点地址"), 4000);
                }
                break;
            }
            case RowAction::Edit:
                openNodeEditor(id);
                break;
            case RowAction::Delete:
                removeSingleProfile(id);
                break;
            }
        };
    }

    auto *latencyButton = new M3::PillButton(QStringLiteral("测速"), this);
    latencyButton->setObjectName(QStringLiteral("latencyButton"));
    latencyButton->setButtonSize(M3::ButtonSize::Medium);
    latencyButton->setVariant(M3::ButtonVariant::Outlined);
    latencyButton->setLeadingIcon(QStringLiteral(":/icons/signal.svg"), 18);
    latencyButton->setToolTip(QStringLiteral("测试当前可见节点的延迟（绿 <120ms，琥珀 <300ms，红 = 超时/高延迟）"));
    m_latencyButton = latencyButton;
    connect(latencyButton, &QPushButton::clicked, this, [this] {
        if (m_latencyRunning) {
            emit latencyCancelRequested();
            setLatencyProgress(0, 0);
            emit statusMessage(QStringLiteral("已停止测速"), 3000);
            return;
        }
        const QStringList ids = visibleProfileIds();
        if (ids.isEmpty()) {
            emit statusMessage(QStringLiteral("没有可测速的节点"), 3000);
            return;
        }
        setLatencyProgress(0, ids.size());
        emit latencyTestRequested(ids);
        emit statusMessage(QStringLiteral("正在测速 %1 个节点…").arg(ids.size()), 4000);
    });

    auto *realLatencyButton = new M3::PillButton(QStringLiteral("真测速"), this);
    realLatencyButton->setObjectName(QStringLiteral("realLatencyButton"));
    realLatencyButton->setButtonSize(M3::ButtonSize::Medium);
    realLatencyButton->setVariant(M3::ButtonVariant::Outlined);
    realLatencyButton->setLeadingIcon(QStringLiteral(":/icons/globe.svg"), 18);
    realLatencyButton->setToolTip(
        QStringLiteral("通过临时内核发起真实代理请求（默认 generate_204），耗时更长但结果可信"));
    m_realLatencyButton = realLatencyButton;
    connect(realLatencyButton, &QPushButton::clicked, this, [this] {
        if (m_realLatencyRunning) {
            emit realLatencyCancelRequested();
            setRealLatencyProgress(0, 0);
            emit statusMessage(QStringLiteral("已停止真代理测速"), 3000);
            return;
        }
        const QStringList ids = visibleProfileIds();
        if (ids.isEmpty()) {
            emit statusMessage(QStringLiteral("没有可测速的节点"), 3000);
            return;
        }
        emit realLatencyTestRequested(ids);
        emit statusMessage(QStringLiteral("正在进行真代理测速（%1 个节点）…").arg(ids.size()),
                           5000);
    });

    auto *addButton = new M3::PillButton(QString(), this);
    addButton->setObjectName(QStringLiteral("addButton"));
    addButton->setButtonSize(M3::ButtonSize::Medium);
    addButton->setVariant(M3::ButtonVariant::Tonal);
    addButton->setIconOnly(true);
    addButton->setLeadingIcon(QStringLiteral(":/icons/plus.svg"), 20);
    addButton->setToolTip(QStringLiteral("新建 / 手动添加节点"));
    m_addButton = addButton;
    connect(addButton, &QPushButton::clicked, this, &ProfilesPage::onAddClicked);

    auto *removeButton = new M3::PillButton(QStringLiteral("删除选中节点"), m_morePopup);
    removeButton->setObjectName(QStringLiteral("dangerButton"));
    removeButton->setButtonSize(M3::ButtonSize::Small);
    removeButton->setVariant(M3::ButtonVariant::Error);
    removeButton->setLeadingIcon(QStringLiteral(":/icons/trash.svg"), 16);
    removeButton->setFixedWidth(228);
    removeButton->setToolTip(QStringLiteral("删除选中的节点（可按住 Ctrl/Shift 多选）"));
    moreLayout->addWidget(removeButton);
    m_removeButton = removeButton;
    connect(removeButton, &QPushButton::clicked, m_morePopup, &QWidget::hide);
    connect(removeButton, &QPushButton::clicked, this, &ProfilesPage::onRemoveClicked);

    auto *manageButton = new M3::PillButton(QStringLiteral("订阅管理"), this);
    manageButton->setObjectName(QStringLiteral("manageSubscriptionsButton"));
    manageButton->setButtonSize(M3::ButtonSize::Medium);
    manageButton->setVariant(M3::ButtonVariant::Outlined);
    manageButton->setLeadingIcon(QStringLiteral(":/icons/database.svg"), 18);
    connect(manageButton, &QPushButton::clicked, this,
            &ProfilesPage::subscriptionManageRequested);
    m_manageSubscriptionsButton = manageButton;

    header()->addAction(m_latencyButton);
    header()->addAction(realLatencyButton);
    header()->addAction(manageButton);
    header()->addAction(addButton);
    header()->addAction(m_importButton);
}

void ProfilesPage::setStore(ProfileStore *store)
{
    if (m_store == store)
        return;

    if (m_store)
        disconnect(m_store, nullptr, this, nullptr);
    m_store = store;
    m_latencyById.clear();
    m_pendingLatency.clear();

    if (m_store) {
        connect(m_store, &ProfileStore::saveFailed, this, [this] {
            m_latencyById.clear();
        });
        connect(m_store, &ProfileStore::changed, this, &ProfilesPage::rebuild);
        connect(m_store, &ProfileStore::loaded, this, [this] {
            const QString last = Settings::instance().lastProfileId();
            if (m_store->find(last))
                m_selectedProfileId = last;
            rebuild();
            if (!m_selectedProfileId.isEmpty() && m_selectedProfileId == last)
                emit profileSelectionChanged(last);
        });
    }
    rebuild();
}

void ProfilesPage::applyTheme()
{
    const Theme::Palette &theme = Theme::palette();

    if (m_emptyIcon) {
        m_emptyIcon->setPixmap(themedIcon(QStringLiteral(":/icons/nodes.svg"),
                                          theme.textTertiary, 44)
                                   .pixmap(44, 44));
    }
    header()->refreshTheme();
    if (m_searchField)
        m_searchField->refreshTheme();
    if (m_importButton)
        m_importButton->refreshTheme();
    if (m_addButton)
        m_addButton->refreshTheme();
    if (m_removeButton)
        m_removeButton->refreshTheme();
    if (m_latencyButton)
        m_latencyButton->refreshTheme();
    if (m_realLatencyButton)
        m_realLatencyButton->refreshTheme();
    if (m_moreButton)
        m_moreButton->refreshTheme();
    if (m_morePopup)
        m_morePopup->update();
    for (auto *button : findChildren<M3::PillButton *>())
        button->refreshTheme();
    if (m_emptyAction)
        m_emptyAction->refreshTheme();
    if (m_batchBar) {
        const QList<M3::PillButton *> batchButtons =
            m_batchBar->findChildren<M3::PillButton *>();
        for (M3::PillButton *button : batchButtons)
            button->refreshTheme();
    }
    if (m_filterChips) {
        m_filterChips->setProperty("chipSignature", QString());
        rebuildFilterChips();
    }

    rebuild();
}

void ProfilesPage::setConnectedProfileIdProvider(std::function<QString()> provider)
{
    m_connectedProfileIdProvider = std::move(provider);
}

QString ProfilesPage::connectedNameAmong(const QStringList &profileIds) const
{
    if (!m_connectedProfileIdProvider || !m_store)
        return QString();
    const QString activeId = m_connectedProfileIdProvider();
    if (activeId.isEmpty() || !profileIds.contains(activeId))
        return QString();
    if (const Profile *p = m_store->find(activeId))
        return p->name;
    return QStringLiteral("（已不存在的节点）");
}

QString ProfilesPage::connectedNameInSubscription(const QString &subscriptionId) const
{
    if (!m_store)
        return QString();
    QStringList ids;
    const QVector<Profile> profiles = m_store->profilesOf(subscriptionId);
    ids.reserve(profiles.size());
    for (const Profile &p : profiles)
        ids.append(p.id);
    return connectedNameAmong(ids);
}

void ProfilesPage::requestDisconnectForDelete(const QString &reason)
{
    emit disconnectRequested(reason);
}

void ProfilesPage::rebuild()
{
    if (!m_tree)
        return;
    buildTree();
}

QString ProfilesPage::needle() const
{
    return m_search ? m_search->text().trimmed() : QString();
}

bool ProfilesPage::profileMatches(const Profile &profile, const QString &needleText) const
{
    if (needleText.isEmpty())
        return true;
    return profile.name.contains(needleText, Qt::CaseInsensitive)
           || profile.server.contains(needleText, Qt::CaseInsensitive)
           || protocolDisplayName(profile.protocol).contains(needleText, Qt::CaseInsensitive)
           || transportName(profile.transport).contains(needleText, Qt::CaseInsensitive);
}

void ProfilesPage::buildTree()
{
    if (!m_tree)
        return;

    const QString previousId = m_selectedProfileId;

    QSet<QString> collapsed;
    for (int i = 0; i < m_tree->topLevelItemCount(); ++i) {
        QTreeWidgetItem *item = m_tree->topLevelItem(i);
        if (!item->isExpanded())
            collapsed.insert(item->data(0, kRoleId).toString());
    }

    m_rebuilding = true;
    m_tree->clear();
    m_itemById.clear();

    const QString needleText = needle();

    if (!m_store) {
        m_rebuilding = false;
        updateCountLabel(0, 0);
        updateEmptyState();
        rebuildFilterChips();
        updateSelectionActions();
        return;
    }

    QVector<Subscription> subs = m_store->subscriptions();
    QHash<QString, QStringList> idsByGroup;
    QStringList groupOrder;
    QStringList unknownGroups;
    QHash<QString, Profile> byId;
    byId.reserve(m_store->count());
    for (const Profile &p : m_store->profiles()) {
        if (!idsByGroup.contains(p.subscriptionId))
            groupOrder.append(p.subscriptionId);
        idsByGroup[p.subscriptionId].append(p.id);
        byId.insert(p.id, p);
        bool ok = false;
        const int ms = p.latencyMs.toInt(&ok);
        if (ok && ms >= 0)
            m_latencyById.insert(p.id, {ms, ProbeFailure::None, ProfileStore::dedupKey(p), {}});
        else if (const auto it = m_latencyById.constFind(p.id); it != m_latencyById.cend()
                 && (it->ms >= 0 || it->connectionKey != ProfileStore::dedupKey(p)))
            m_latencyById.remove(p.id);
    }

    QSet<QString> knownSubIds;
    for (const Subscription &s : subs)
        knownSubIds.insert(s.id);

    const QString manualId = ProfileStore::manualSubscriptionId();

    const bool filterValid = m_filterSubscriptionId.isEmpty()
                             || knownSubIds.contains(m_filterSubscriptionId)
                             || m_filterSubscriptionId == manualId
                             || groupOrder.contains(m_filterSubscriptionId);
    if (!filterValid)
        m_filterSubscriptionId.clear();

    int visibleCount = 0;

    auto sortedVisible = [this, &byId](QStringList ids) {
        if (m_sortMode == 1) {
            std::sort(ids.begin(), ids.end(), [&byId](const QString &a, const QString &b) {
                return byId.value(a).name.localeAwareCompare(byId.value(b).name) < 0;
            });
        } else if (m_sortMode == 2) {
            std::sort(ids.begin(), ids.end(), [&byId](const QString &a, const QString &b) {
                const Profile &pa = byId[a];
                const Profile &pb = byId[b];
                const int cmp = protocolDisplayName(pa.protocol)
                                    .localeAwareCompare(protocolDisplayName(pb.protocol));
                return cmp != 0 ? cmp < 0 : pa.name.localeAwareCompare(pb.name) < 0;
            });
        } else if (m_sortMode == 3) {
            auto latencyOf = [this](const QString &id) -> int {
                const auto result = m_latencyById.value(id);
                if (m_pendingLatency.contains(id))
                    return std::numeric_limits<int>::max();
                if (result.ms >= 0)
                    return result.ms;
                return result.failure == ProbeFailure::Timeout
                           ? std::numeric_limits<int>::max() - 1
                           : std::numeric_limits<int>::max();
            };
            std::sort(ids.begin(), ids.end(), [&byId, &latencyOf](const QString &a,
                                                                  const QString &b) {
                const int la = latencyOf(a);
                const int lb = latencyOf(b);
                return la != lb ? la < lb
                                : byId.value(a).name.localeAwareCompare(byId.value(b).name) < 0;
            });
        }
        return ids;
    };

    for (const Subscription &sub : subs) {
        if (!m_filterSubscriptionId.isEmpty() && m_filterSubscriptionId != sub.id)
            continue;
        const QStringList allIds = idsByGroup.value(sub.id);
        const bool groupNameHit = !needleText.isEmpty()
            && (sub.name.contains(needleText, Qt::CaseInsensitive)
                || QUrl(sub.url).host().contains(needleText, Qt::CaseInsensitive));

        QStringList visibleIds;
        visibleIds.reserve(allIds.size());
        for (const QString &id : allIds) {
            const auto it = byId.constFind(id);
            if (it == byId.constEnd())
                continue;
            if (groupNameHit || profileMatches(*it, needleText))
                visibleIds.append(id);
        }
        visibleIds = sortedVisible(visibleIds);

        if (!needleText.isEmpty() && visibleIds.isEmpty())
            continue;

        auto *group = new QTreeWidgetItem(m_tree);
        group->setData(0, kRoleKind, QString::fromLatin1(kKindGroup));
        group->setData(0, kRoleId, sub.id);
        QStringList groupParts;
        groupParts << (sub.name.isEmpty() ? sub.displayUrl() : sub.name);
        const QString groupHost = QUrl(sub.url).host();
        if (!groupHost.isEmpty() && groupHost != sub.name)
            groupParts << groupHost;
        groupParts << (needleText.isEmpty()
                           ? QStringLiteral("%1 个节点").arg(allIds.size())
                           : QStringLiteral("%1/%2 个节点")
                                 .arg(visibleIds.size()).arg(allIds.size()));
        if (sub.userInfo.hasUserInfo) {
            const qint64 remaining =
                sub.userInfo.total > 0
                    ? qMax<qint64>(0, sub.userInfo.total - sub.userInfo.usedBytes())
                    : 0;
            if (sub.userInfo.total > 0)
                groupParts << QStringLiteral("剩余 %1").arg(quotaBytes(remaining));
            if (sub.userInfo.expire.isValid()) {
                const qint64 days = QDate::currentDate().daysTo(sub.userInfo.expire.toLocalTime().date());
                groupParts << (days >= 0 ? QStringLiteral("%1 天后过期").arg(days)
                                         : QStringLiteral("已过期"));
            }
        }
        group->setText(0, groupParts.join(QStringLiteral("  ·  ")));
        group->setToolTip(0, QStringLiteral("%1\n%2\n共 %3 个节点%4")
                                 .arg(group->text(0),
                                      sub.displayUrl())
                                 .arg(allIds.size())
                                 .arg(sub.lastRefreshError.isEmpty()
                                          ? QString()
                                          : QStringLiteral("\n上次刷新失败：%1").arg(sub.lastRefreshError)));
        group->setToolTip(1, group->toolTip(0));
        QFont bold = group->font(0);
        bold.setBold(true);
        group->setFont(0, bold);
        group->setForeground(0, groupText());
        group->setForeground(1, metaText());

        {
            auto *metaHost = new QWidget(m_tree);
            metaHost->setObjectName(QStringLiteral("groupMetaHost"));
            auto *metaOuter = new QVBoxLayout(metaHost);
            metaOuter->setContentsMargins(4, 1, 4, 1);
            metaOuter->setSpacing(2);
            auto *metaLayout = new QHBoxLayout;
            metaLayout->setContentsMargins(0, 0, 0, 0);
            metaLayout->setSpacing(6);
            auto *timeLabel = new QLabel(groupMetaText(sub, allIds.size(),
                                                       visibleIds.size(),
                                                       !needleText.isEmpty()),
                                         metaHost);
            timeLabel->setObjectName(QStringLiteral("groupUpdateTime"));
            timeLabel->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
            timeLabel->setMinimumWidth(112);
            metaLayout->addWidget(timeLabel, 1);
            auto *refresh = new M3::PillButton(QString(), metaHost);
            refresh->setObjectName(QStringLiteral("groupRefreshButton"));
            refresh->setButtonSize(M3::ButtonSize::Small);
            refresh->setVariant(M3::ButtonVariant::Text);
            refresh->setIconOnly(true);
            refresh->setLeadingIcon(QStringLiteral(":/icons/refresh.svg"), 14);
            refresh->setToolTip(QStringLiteral("立即更新「%1」").arg(sub.name));
            connect(refresh, &QPushButton::clicked, this,
                    [this, id = sub.id] { refreshSubscription(id); });
            metaLayout->addWidget(refresh, 0);
            metaOuter->addLayout(metaLayout);

            if (sub.userInfo.hasUserInfo && sub.userInfo.total > 0) {
                auto *quota = new M3::LinearProgress(metaHost);
                quota->setObjectName(QStringLiteral("groupQuotaProgress"));
                quota->setFixedHeight(4);
                quota->setValue(static_cast<qreal>(sub.userInfo.usedBytes())
                                / static_cast<qreal>(sub.userInfo.total));
                quota->setToolTip(sub.userInfo.summaryText());
                metaOuter->addWidget(quota);
            }
            m_tree->setItemWidget(group, 1, metaHost);
        }

        for (const QString &id : visibleIds) {
            const auto it = byId.constFind(id);
            if (it == byId.constEnd())
                continue;
            makeProfileItem(group, *it);
            ++visibleCount;
        }

        if (needleText.isEmpty())
            group->setExpanded(!collapsed.contains(sub.id));
        else
            group->setExpanded(true);
    }

    const QStringList manualIds = idsByGroup.value(manualId);
    if (!manualIds.isEmpty()
        && (m_filterSubscriptionId.isEmpty() || m_filterSubscriptionId == manualId)) {
        QStringList visibleIds;
        for (const QString &id : manualIds) {
            const auto it = byId.constFind(id);
            if (it == byId.constEnd())
                continue;
            if (profileMatches(*it, needleText))
                visibleIds.append(id);
        }
        visibleIds = sortedVisible(visibleIds);
        if (needleText.isEmpty() || !visibleIds.isEmpty()) {
            auto *group = new QTreeWidgetItem(m_tree);
            group->setData(0, kRoleKind, QString::fromLatin1(kKindGroup));
            group->setData(0, kRoleId, manualId);
            group->setText(0, QStringLiteral("手动添加"));
            group->setText(1, needleText.isEmpty()
                                  ? QStringLiteral("%1 个节点").arg(manualIds.size())
                                  : QStringLiteral("%1/%2 个节点")
                                        .arg(visibleIds.size()).arg(manualIds.size()));
            group->setToolTip(0, QStringLiteral("手动添加：通过「新增」或粘贴导入的节点。\n"
                                                "它们没有订阅地址，无法整体刷新。"));
            group->setToolTip(1, group->toolTip(0));
            QFont bold = group->font(0);
            bold.setBold(true);
            group->setFont(0, bold);
            group->setForeground(0, groupText());
            group->setForeground(1, metaText());
            for (const QString &id : visibleIds) {
                const auto it = byId.constFind(id);
                if (it == byId.constEnd())
                    continue;
                makeProfileItem(group, *it);
                ++visibleCount;
            }
            group->setExpanded(needleText.isEmpty() ? !collapsed.contains(manualId) : true);
        }
    }

    for (const QString &groupId : groupOrder) {
        if (groupId == manualId || knownSubIds.contains(groupId))
            continue;
        unknownGroups.append(groupId);
    }
    for (const QString &groupId : unknownGroups) {
        if (!m_filterSubscriptionId.isEmpty())
            continue;
        const QStringList ids = idsByGroup.value(groupId);
        QStringList visibleIds;
        for (const QString &id : ids) {
            const auto it = byId.constFind(id);
            if (it == byId.constEnd())
                continue;
            if (profileMatches(*it, needleText))
                visibleIds.append(id);
        }
        visibleIds = sortedVisible(visibleIds);
        if (needleText.isEmpty() || !visibleIds.isEmpty()) {
            auto *group = new QTreeWidgetItem(m_tree);
            group->setData(0, kRoleKind, QString::fromLatin1(kKindGroup));
            group->setData(0, kRoleId, groupId);
            group->setText(0, QStringLiteral("未归属节点"));
            group->setText(1, QStringLiteral("%1 个节点").arg(visibleIds.size()));
            group->setToolTip(0, QStringLiteral("这些节点的订阅记录已不存在（孤儿）。\n"
                                                "可以右键删除本组，或重新导入对应订阅。"));
            QFont bold = group->font(0);
            bold.setBold(true);
            group->setFont(0, bold);
            group->setForeground(0, groupText());
            group->setForeground(1, metaText());
            for (const QString &id : visibleIds) {
                const auto it = byId.constFind(id);
                if (it == byId.constEnd())
                    continue;
                makeProfileItem(group, *it);
                ++visibleCount;
            }
            group->setExpanded(true);
        }
    }

    for (auto it = m_latencyById.begin(); it != m_latencyById.end();) {
        if (!byId.contains(it.key()))
            it = m_latencyById.erase(it);
        else
            ++it;
    }

    m_rebuilding = false;

    restoreSelection(previousId);
    updateCountLabel(visibleCount, m_store->count());
    rebuildFilterChips();
    updateSelectionActions();
    updateEmptyState();
    updateSubscriptionInfoLabel();
}

QString ProfilesPage::groupMetaText(const Subscription &sub, int total, int matched, bool filtering)
{
    Q_UNUSED(total)
    Q_UNUSED(matched)
    Q_UNUSED(filtering)
    const QString when = shortTime(sub.lastRefreshAt);
    return when.isEmpty() ? QStringLiteral("尚未更新")
                          : QStringLiteral("更新于 %1").arg(when);
}

QTreeWidgetItem *ProfilesPage::makeProfileItem(QTreeWidgetItem *group, const Profile &p)
{
    auto *item = new ProfileTreeItem(group);
    const bool connected = m_connectedProfileIdProvider && m_connectedProfileIdProvider() == p.id;
    for (int column = 0; column < 2; ++column) {
        item->setData(column, kRoleKind, QString::fromLatin1(kKindProfile));
        item->setData(column, kRoleId, p.id);
        item->setData(column, kRoleConnected, connected);
    }
    m_itemById.insert(p.id, item);

    const bool supported = isKernelSupported(p.protocol);
    item->setText(0, supported ? p.name
                               : QStringLiteral("%1  （内核不支持）").arg(p.name));
    item->setText(1, QStringLiteral("%1 · %2/%3")
                         .arg(protocolDisplayName(p.protocol))
                         .arg(p.port)
                         .arg(transportName(p.transport)));

    QString tip = QStringLiteral("%1\n%2:%3\n传输：%4   安全：%5\n\n"
                                 "行末快捷操作：连接 / 测速 / 复制 / 编辑 / 删除")
                      .arg(p.name, p.server)
                      .arg(p.port)
                      .arg(transportName(p.transport), securityName(p.security));
    if (!supported) {
        item->setFlags(item->flags() & ~Qt::ItemIsEnabled);
        item->setForeground(0, disabledText());
        item->setForeground(1, disabledText());
        tip += QStringLiteral("\n\n该协议内核不支持，只能显示不能连接。\n右键可删除这个节点。");
        if (!p.unsupportedReason.isEmpty())
            tip += QStringLiteral("\n原因：%1").arg(p.unsupportedReason);
    } else {
        item->setForeground(0, profileText());
        item->setForeground(1, metaText());
    }
    item->setToolTip(0, tip);
    item->setData(1, kRoleBaseToolTip, tip);
    updateLatencyBadge(p.id);
    return item;
}

void ProfilesPage::restoreSelection(const QString &previousId)
{
    if (!m_tree)
        return;

    QTreeWidgetItem *target = nullptr;
    for (int g = 0; g < m_tree->topLevelItemCount() && !target; ++g) {
        QTreeWidgetItem *group = m_tree->topLevelItem(g);
        for (int c = 0; c < group->childCount(); ++c) {
            QTreeWidgetItem *child = group->child(c);
            if (child->data(0, kRoleId).toString() == previousId) {
                target = child;
                break;
            }
        }
    }

    const QString needleText = needle();
    if (target) {
        m_rebuilding = true;
        m_tree->setCurrentItem(target);
        if (previousId.isEmpty())
            m_tree->scrollToTop();
        else
            m_tree->scrollToItem(target);
        m_rebuilding = false;
        if (m_selectedProfileId != previousId) {
            m_selectedProfileId = previousId;
            emit profileSelectionChanged(m_selectedProfileId);
        }
        return;
    }

    // Hiding the browsed row must not silently select and persist a different row.
    if ((m_store && m_store->find(previousId)) || !needleText.isEmpty()
        || !m_filterSubscriptionId.isEmpty())
        return;

    for (int g = 0; g < m_tree->topLevelItemCount(); ++g) {
        QTreeWidgetItem *group = m_tree->topLevelItem(g);
        for (int c = 0; c < group->childCount(); ++c) {
            QTreeWidgetItem *child = group->child(c);
            if (!(child->flags() & Qt::ItemIsEnabled))
                continue;
            m_rebuilding = true;
            m_tree->setCurrentItem(child);
            m_tree->scrollToTop();
            m_rebuilding = false;
            const QString id = child->data(0, kRoleId).toString();
            if (m_selectedProfileId != id) {
                m_selectedProfileId = id;
                emit profileSelectionChanged(m_selectedProfileId);
            }
            return;
        }
    }
}

void ProfilesPage::onSelectionChanged()
{
    if (m_rebuilding || !m_tree)
        return;

    updateSelectionActions();

    QString id;
    const QList<QTreeWidgetItem *> selected = m_tree->selectedItems();
    for (QTreeWidgetItem *item : selected) {
        if (isProfileItem(item)) {
            id = item->data(0, kRoleId).toString();
            break;
        }
    }
    if (id.isEmpty())
        return;

    if (m_selectedProfileId != id) {
        m_selectedProfileId = id;
        emit profileSelectionChanged(id);
    }
}

bool ProfilesPage::isProfileItem(const QTreeWidgetItem *item)
{
    return item && item->data(0, kRoleKind).toString() == QLatin1String(kKindProfile);
}

bool ProfilesPage::isGroupItem(const QTreeWidgetItem *item)
{
    return item && item->data(0, kRoleKind).toString() == QLatin1String(kKindGroup);
}

QStringList ProfilesPage::selectedProfileIds() const
{
    QStringList ids;
    if (!m_tree)
        return ids;
    for (QTreeWidgetItem *item : m_tree->selectedItems()) {
        if (isProfileItem(item))
            ids.append(item->data(0, kRoleId).toString());
    }
    return ids;
}

QString ProfilesPage::selectedSubscriptionId() const
{
    if (!m_tree)
        return QString();
    const QList<QTreeWidgetItem *> selected = m_tree->selectedItems();
    for (QTreeWidgetItem *item : selected) {
        if (isGroupItem(item))
            return item->data(0, kRoleId).toString();
    }
    return QString();
}

void ProfilesPage::selectProfile(const QString &profileId)
{
    m_selectedProfileId = profileId;
    if (!m_tree)
        return;
    if (m_store && m_store->find(profileId) && !m_itemById.contains(profileId)) {
        m_filterSubscriptionId.clear();
        const QSignalBlocker blocker(m_search);
        m_search->clear();
        rebuild();
    }
    for (int g = 0; g < m_tree->topLevelItemCount(); ++g) {
        QTreeWidgetItem *group = m_tree->topLevelItem(g);
        for (int c = 0; c < group->childCount(); ++c) {
            QTreeWidgetItem *child = group->child(c);
            if (child->data(0, kRoleId).toString() == profileId) {
                m_rebuilding = true;
                group->setExpanded(true);
                m_tree->setCurrentItem(child);
                m_tree->scrollToItem(child);
                m_rebuilding = false;
                updateSelectionActions();
                return;
            }
        }
    }
}

void ProfilesPage::updateCountLabel(int visible, int total)
{
    m_visibleCount = visible;
    m_totalCount = total;
    if (!m_countLabel)
        return;
    const int selected = selectedProfileIds().size();
    const QString base = total > 0
                             ? QStringLiteral("%1/%2").arg(visible).arg(total)
                             : QString();
    m_countLabel->setText(selected >= 2
                              ? QStringLiteral("已选 %1 · %2").arg(selected).arg(base)
                              : base);
}

void ProfilesPage::updateEmptyState()
{
    if (!m_stage)
        return;

    const bool hasRows = m_tree != nullptr && m_tree->topLevelItemCount() > 0;
    if (hasRows) {
        if (m_stage->currentIndex() != 0)
            m_stage->setCurrentIndex(0);
        return;
    }

    if (!m_emptyTitle || !m_emptyHint || !m_emptyAction)
        return;

    const bool filtering = !needle().isEmpty();
    const int total = m_store ? m_store->count() : 0;
    if (filtering) {
        m_emptyTitle->setText(QStringLiteral("没有匹配的节点"));
        m_emptyHint->setText(QStringLiteral("换个更短的关键词试试，或清空搜索查看全部。"));
        m_emptyAction->setVisible(false);
    } else if (total <= 0) {
        m_emptyTitle->setText(QStringLiteral("还没有节点"));
        m_emptyHint->setText(QStringLiteral("导入订阅链接，或手动粘贴分享链接添加节点。"));
        m_emptyAction->setVisible(true);
    } else {
        m_emptyTitle->setText(QStringLiteral("没有可显示的节点"));
        m_emptyHint->setText(QStringLiteral("清空搜索或切换分组后再试。"));
        m_emptyAction->setVisible(false);
    }

    if (m_stage->currentIndex() != 1)
        m_stage->setCurrentIndex(1);
}

void ProfilesPage::updateQuotaCard()
{
    if (!m_quotaCard)
        return;
    if (!m_store) {
        m_quotaCard->setVisible(false);
        return;
    }

    const Subscription *chosen = nullptr;
    if (!m_filterSubscriptionId.isEmpty())
        chosen = m_store->findSubscription(m_filterSubscriptionId);
    if (!chosen) {
        for (const Subscription &sub : m_store->subscriptions()) {
            if (sub.userInfo.hasUserInfo) {
                chosen = m_store->findSubscription(sub.id);
                break;
            }
        }
    }
    if (!chosen || !chosen->userInfo.hasUserInfo) {
        m_quotaCard->setVisible(false);
        return;
    }

    const SubscriptionMeta &meta = chosen->userInfo;
    m_quotaCard->setVisible(true);
    if (meta.total > 0) {
        const qint64 used = qBound<qint64>(0, meta.usedBytes(), meta.total);
        m_quotaText->setText(QStringLiteral("%1 / %2").arg(quotaBytes(used),
                                                           quotaBytes(meta.total)));
        m_quotaProgress->setVisible(true);
        m_quotaProgress->setValue(static_cast<qreal>(used) / static_cast<qreal>(meta.total));
    } else {
        m_quotaText->setText(QStringLiteral("已用 %1 · 不限量").arg(quotaBytes(meta.usedBytes())));
        m_quotaProgress->setVisible(false);
    }
    if (meta.expire.isValid()) {
        m_quotaExpire->setText(
            QStringLiteral("%1 · 到期 %2").arg(chosen->name, meta.expire.toString(QStringLiteral("yyyy-MM-dd"))));
    } else {
        m_quotaExpire->setText(QStringLiteral("%1 · 不过期").arg(chosen->name));
    }
    m_quotaExpire->setToolTip(chosen->displayUrl());
}

void ProfilesPage::updateSubscriptionInfoLabel()
{
    updateQuotaCard();
}

void ProfilesPage::rebuildFilterChips()
{
    if (!m_filterLayout || !m_filterChips || !m_filterScroll)
        return;

    QString signature = m_filterSubscriptionId;
    QStringList subscriptionIds;
    if (m_store) {
        const QVector<Subscription> subs = m_store->subscriptions();
        for (const Subscription &sub : subs) {
            subscriptionIds << sub.id;
            signature += QLatin1Char('|') + sub.id + QLatin1Char(':') + sub.name;
        }
        if (!m_store->profilesOf(ProfileStore::manualSubscriptionId()).isEmpty())
            signature += QStringLiteral("|manual");
    }
    if (m_filterChips->property("chipSignature").toString() == signature)
        return;
    m_filterChips->setProperty("chipSignature", signature);

    while (QLayoutItem *item = m_filterLayout->takeAt(0)) {
        if (QWidget *widget = item->widget()) {
            widget->hide();
            widget->deleteLater();
        }
        delete item;
    }

    auto addChip = [this](const QString &subscriptionId, const QString &label) {
        const bool selected = (m_filterSubscriptionId == subscriptionId);
        auto *chip = new M3::Chip(label, m_filterChips);
        chip->setObjectName(QStringLiteral("profileFilterChip"));
        chip->setActive(selected);
        chip->setToolTip(subscriptionId.isEmpty()
                             ? QStringLiteral("显示全部订阅源")
                             : QStringLiteral("只看「%1」里的节点").arg(label));
        connect(chip, &QAbstractButton::clicked, this, [this, subscriptionId] {
            if (m_filterSubscriptionId == subscriptionId)
                return;
            m_filterSubscriptionId = subscriptionId;
            rebuild();
        });
        m_filterLayout->addWidget(chip);
    };

    addChip(QString(), QStringLiteral("全部"));
    if (m_store) {
        const QVector<Subscription> subs = m_store->subscriptions();
        for (const Subscription &sub : subs) {
            const QString name = sub.name.trimmed().isEmpty()
                                     ? QUrl(sub.url).host()
                                     : sub.name;
            addChip(sub.id, name.isEmpty() ? QStringLiteral("未命名订阅") : name);
        }
        if (!m_store->profilesOf(ProfileStore::manualSubscriptionId()).isEmpty())
            addChip(ProfileStore::manualSubscriptionId(), QStringLiteral("手动添加"));
    }
    m_filterLayout->addStretch(1);
    m_filterScroll->setVisible(!subscriptionIds.isEmpty() || m_filterLayout->count() > 2);
}

QStringList ProfilesPage::visibleProfileIds() const
{
    QStringList ids;
    if (!m_tree)
        return ids;
    for (int g = 0; g < m_tree->topLevelItemCount(); ++g) {
        QTreeWidgetItem *group = m_tree->topLevelItem(g);
        for (int c = 0; c < group->childCount(); ++c) {
            QTreeWidgetItem *child = group->child(c);
            if (isProfileItem(child))
                ids.append(child->data(0, kRoleId).toString());
        }
    }
    return ids;
}

void ProfilesPage::setSortMode(int mode)
{
    const int next = qBound(0, mode, 3);
    if (next == m_sortMode)
        return;
    m_sortMode = next;
    rebuild();
}

void ProfilesPage::setRealLatencyProgress(int done, int total)
{
    m_realLatencyRunning = total > 0;
    if (m_realLatencyButton) {
        if (m_realLatencyRunning) {
            m_realLatencyButton->setText(
                QStringLiteral("停止真测速 (%1/%2)").arg(done).arg(total));
            m_realLatencyButton->setVariant(M3::ButtonVariant::Tonal);
            m_realLatencyButton->setLeadingIcon(QStringLiteral(":/icons/close.svg"), 16);
            m_realLatencyButton->setToolTip(
                QStringLiteral("点击停止本轮真代理测速（在途结果会被丢弃）"));
        } else {
            m_realLatencyButton->setText(QStringLiteral("真测速"));
            m_realLatencyButton->setVariant(M3::ButtonVariant::Outlined);
            m_realLatencyButton->setLeadingIcon(QStringLiteral(":/icons/globe.svg"), 18);
            m_realLatencyButton->setToolTip(
                QStringLiteral("通过临时内核发起真实代理请求（默认 generate_204）"));
        }
        m_realLatencyButton->refreshTheme();
        m_realLatencyButton->updateGeometry();
    }
    if (!m_realLatencyProgressRow || !m_realLatencyProgress)
        return;
    if (total <= 0) {
        m_realLatencyProgressRow->setVisible(false);
        return;
    }
    m_realLatencyProgressRow->setVisible(true);
    m_realLatencyProgress->setIndeterminate(false);
    m_realLatencyProgress->setValue(qBound(0.0, static_cast<qreal>(done) / total, 1.0));
    if (m_realLatencyProgressLabel) {
        m_realLatencyProgressLabel->setText(
            QStringLiteral("真测速 %1/%2").arg(done).arg(total));
    }
}

QStringList ProfilesPage::timeoutCandidates() const
{
    const QString active = m_connectedProfileIdProvider ? m_connectedProfileIdProvider() : QString();
    QStringList result;
    for (const QString &id : visibleProfileIds()) {
        if (id != active && !m_pendingLatency.contains(id)
            && m_latencyById.value(id).failure == ProbeFailure::Timeout)
            result.append(id);
    }
    return result;
}

void ProfilesPage::setLatencyPending(const QString &id, bool pending)
{
    if (pending)
        m_pendingLatency.insert(id);
    else
        m_pendingLatency.remove(id);
    updateLatencyBadge(id);
    scheduleLatencySort();
}

void ProfilesPage::setLatencyResult(const QString &id, int ms, ProbeFailure failure,
                                    const QString &detail)
{
    const auto *profile = m_store ? m_store->find(id) : nullptr;
    if (profile) {
        QString safeDetail = detail.left(4096);
        QStringList sensitive = {profile->credentialId, profile->credentialPw, profile->publicKey,
                                 profile->shortId, profile->rawUri, profile->server, profile->sni,
                                 profile->wsHost, profile->xhttpHost, profile->httpupgradeHost};
        std::sort(sensitive.begin(), sensitive.end(), [](const QString &a, const QString &b) {
            return a.size() > b.size();
        });
        for (const QString &value : sensitive) {
            if (value.isEmpty())
                continue;
            safeDetail.replace(value, QStringLiteral("***"), Qt::CaseInsensitive);
            safeDetail.replace(QString::fromLatin1(QUrl::toPercentEncoding(value)),
                               QStringLiteral("***"), Qt::CaseInsensitive);
        }
        safeDetail = Redact::text(safeDetail).left(1024).toHtmlEscaped();
        m_latencyById.insert(id, {failure == ProbeFailure::None ? ms : -1, failure,
                                 ProfileStore::dedupKey(*profile), safeDetail});
    }
    setLatencyPending(id, false);
}

void ProfilesPage::updateLatencyBadge(const QString &id)
{
    QTreeWidgetItem *item = m_itemById.value(id, nullptr);
    if (!item)
        return;
    const auto view = m_latencyById.value(id);
    item->setToolTip(1, view.detail.isEmpty() ? item->data(1, kRoleBaseToolTip).toString()
                                            : view.detail);
    QString text;
    int level = 0;
    if (m_pendingLatency.contains(id)) {
        text = QStringLiteral("…");
    } else if (view.ms >= 0) {
        text = QStringLiteral("%1 ms").arg(view.ms);
        level = view.ms < 120 ? 1 : (view.ms < 300 ? 2 : 3);
    } else if (view.failure != ProbeFailure::None) {
        level = 3;
        switch (view.failure) {
        case ProbeFailure::Timeout: text = QStringLiteral("超时"); break;
        case ProbeFailure::Refused: text = tr("拒绝连接"); break;
        case ProbeFailure::Resolution: text = tr("解析失败"); break;
        case ProbeFailure::Network: text = tr("网络错误"); break;
        case ProbeFailure::Configuration: text = tr("配置错误"); break;
        case ProbeFailure::Core: text = tr("内核错误"); break;
        case ProbeFailure::None: break;
        }
    }
    const int rank = m_pendingLatency.contains(id) ? std::numeric_limits<int>::max()
        : view.ms >= 0 ? view.ms
        : view.failure == ProbeFailure::Timeout ? std::numeric_limits<int>::max() - 1
                                               : std::numeric_limits<int>::max();
    item->setData(0, kRoleLatencySort, rank);
    for (int column = 0; column < 2; ++column) {
        item->setData(column, kRoleLatencyText, text);
        item->setData(column, kRoleLatencyLevel, level);
    }
}

void ProfilesPage::scheduleLatencySort()
{
    if (m_sortMode != 3 || !m_pendingLatency.isEmpty() || m_latencySortScheduled)
        return;
    m_latencySortScheduled = true;
    QTimer::singleShot(0, this, [this] {
        m_latencySortScheduled = false;
        if (!m_tree || m_sortMode != 3 || !m_pendingLatency.isEmpty())
            return;
        const int position = m_tree->verticalScrollBar()->value();
        for (int i = 0; i < m_tree->topLevelItemCount(); ++i)
            m_tree->topLevelItem(i)->sortChildren(0, Qt::AscendingOrder);
        m_tree->verticalScrollBar()->setValue(position);
    });
}

void ProfilesPage::refreshConnectionState()
{
    const QString connectedId =
        m_connectedProfileIdProvider ? m_connectedProfileIdProvider() : QString();
    for (auto it = m_itemById.constBegin(); it != m_itemById.constEnd(); ++it) {
        QTreeWidgetItem *item = it.value();
        if (!item)
            continue;
        const bool connected = !connectedId.isEmpty() && it.key() == connectedId;
        for (int column = 0; column < 2; ++column)
            item->setData(column, kRoleConnected, connected);
    }
    if (m_tree)
        m_tree->viewport()->update();
}

void ProfilesPage::setLatencyProgress(int done, int total)
{
    m_latencyRunning = total > 0;
    m_latencyDone = qMax(0, done);
    m_latencyTotal = qMax(0, total);
    if (!m_latencyButton)
        return;
    if (m_latencyRunning) {
        m_latencyButton->setText(QStringLiteral("停止测速 (%1/%2)")
                                     .arg(m_latencyDone).arg(m_latencyTotal));
        m_latencyButton->setVariant(M3::ButtonVariant::Tonal);
        m_latencyButton->setLeadingIcon(QStringLiteral(":/icons/close.svg"), 16);
        m_latencyButton->setToolTip(QStringLiteral("点击停止本轮测速（在途结果会被丢弃）"));
    } else {
        m_latencyButton->setText(QStringLiteral("测速"));
        m_latencyButton->setVariant(M3::ButtonVariant::Outlined);
        m_latencyButton->setLeadingIcon(QStringLiteral(":/icons/signal.svg"), 18);
        m_latencyButton->setToolTip(
            QStringLiteral("测试当前可见节点的延迟（绿 <120ms，琥珀 <300ms，红 = 超时/高延迟）"));
    }
    m_latencyButton->refreshTheme();
    m_latencyButton->updateGeometry();
}

void ProfilesPage::updateSelectionActions()
{
    if (!m_batchBar || !m_selectedCountLabel)
        return;
    const int count = selectedProfileIds().size();
    m_batchBar->setVisible(count >= 2);
    m_selectedCountLabel->setText(QStringLiteral("已选中 %1 个节点").arg(count));
    if (m_countLabel) {
        const QString base = m_totalCount > 0
                                 ? QStringLiteral("%1/%2").arg(m_visibleCount).arg(m_totalCount)
                                 : QString();
        m_countLabel->setText(count >= 2
                                  ? QStringLiteral("已选 %1 · %2").arg(count).arg(base)
                                  : base);
    }
}

void ProfilesPage::copySelectedAddresses()
{
    if (!m_store)
        return;
    const QStringList ids = selectedProfileIds();
    if (ids.isEmpty())
        return;
    QStringList lines;
    lines.reserve(ids.size());
    for (const QString &id : ids) {
        if (const Profile *p = m_store->find(id)) {
            lines.append(QStringLiteral("%1:%2").arg(p->server).arg(p->port));
        }
    }
    if (lines.isEmpty())
        return;
    QApplication::clipboard()->setText(lines.join(QLatin1Char('\n')));
    emit statusMessage(QStringLiteral("已复制 %1 个节点地址").arg(lines.size()), 3000);
}

void ProfilesPage::exportSelectedLinks()
{
    if (!m_store)
        return;
    const QStringList ids = selectedProfileIds();
    if (ids.isEmpty()) {
        emit statusMessage(QStringLiteral("请先选择要导出的节点"), 3000);
        return;
    }
    QStringList links;
    for (const QString &id : ids) {
        if (const Profile *profile = m_store->find(id)) {
            const QString link = ShareUri::build(*profile);
            if (!link.isEmpty())
                links << link;
        }
    }
    if (links.isEmpty()) {
        emit statusMessage(QStringLiteral("选中的节点都无法生成分享链接"), 4000);
        return;
    }
    const QString path = QFileDialog::getSaveFileName(
        this, QStringLiteral("导出节点链接"), QStringLiteral("xraya-links.txt"),
        QStringLiteral("文本文件 (*.txt)"));
    if (path.isEmpty())
        return;
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly)
        || file.write(links.join(QLatin1Char('\n')).toUtf8()) < 0 || !file.commit()) {
        emit statusMessage(QStringLiteral("导出失败：%1").arg(file.errorString()), 5000);
        return;
    }
    emit statusMessage(QStringLiteral("已导出 %1 条链接").arg(links.size()), 4000);
}

void ProfilesPage::selectAllVisible()
{
    if (!m_tree)
        return;
    m_tree->setSelectionMode(QAbstractItemView::ExtendedSelection);
    if (auto *button = findChild<M3::PillButton *>(QStringLiteral("profileMultiSelectButton"))) {
        button->setSelected(true);
        button->setVariant(M3::ButtonVariant::Tonal);
    }
    m_tree->clearSelection();
    for (int g = 0; g < m_tree->topLevelItemCount(); ++g) {
        QTreeWidgetItem *group = m_tree->topLevelItem(g);
        for (int c = 0; c < group->childCount(); ++c) {
            auto *child = group->child(c);
            if (child->flags() & Qt::ItemIsEnabled)
                child->setSelected(true);
        }
    }
    updateSelectionActions();
}

void ProfilesPage::clearAllProfiles()
{
    if (!m_store || m_store->count() == 0) {
        emit statusMessage(QStringLiteral("当前没有节点"), 3000);
        return;
    }
    if (!M3::Dialog::confirm(
            this, QStringLiteral("清空节点"),
            QStringLiteral("将删除全部 %1 个节点（订阅记录会保留）。此操作不可撤销。")
                .arg(m_store->count()),
            QStringLiteral("全部删除"), QStringLiteral("取消"), /*destructive=*/true)) {
        return;
    }
    QStringList ids;
    for (const Profile &profile : m_store->profiles())
        ids << profile.id;
    if (!m_store->removeProfiles(ids))
        return;
    if (!persist())
        return;
    emit statusMessage(QStringLiteral("已清空 %1 个节点").arg(ids.size()), 4000);
}

bool ProfilesPage::confirmDisconnectAndDelete(const QString &connectedName, int count)
{
    const QString detail = count > 1
        ? QStringLiteral("本次将删除 %1 个节点，其中「%2」正在连接。\n此操作不可撤销。")
              .arg(count)
              .arg(connectedName)
        : QStringLiteral("节点「%1」\n此操作不可撤销。").arg(connectedName);
    return M3::Dialog::confirm(
        this, QStringLiteral("删除正在连接的节点"),
        QStringLiteral("该节点正在连接，删除将断开连接。是否继续？\n\n%1").arg(detail),
        QStringLiteral("断开并删除"), QStringLiteral("取消"), /*destructive=*/true);
}

bool ProfilesPage::persist()
{
    if (!m_store)
        return false;
    if (!m_store->save()) {
        emit statusMessage(QStringLiteral("节点保存失败（详见日志）"), 5000);
        return false;
    }
    return true;
}

void ProfilesPage::onRemoveClicked()
{
    if (!m_store)
        return;

    const QStringList ids = selectedProfileIds();
    if (ids.isEmpty()) {
        M3::Dialog::information(this, QStringLiteral("删除节点"),
                                QStringLiteral("请先选择要删除的节点。\n\n"
                                               "小提示：按住 Ctrl 或 Shift 可以多选。"));
        return;
    }

    const QString connectedName = connectedNameAmong(ids);
    if (!connectedName.isEmpty()) {
        const bool ok = confirmDisconnectAndDelete(connectedName, ids.size());
        if (!ok)
            return;
        requestDisconnectForDelete(
            QStringLiteral("正在连接的节点「%1」被删除，已自动断开").arg(connectedName));
    } else {
        if (!M3::Dialog::confirm(
                this, QStringLiteral("删除节点"),
                QStringLiteral("确定删除选中的 %1 个节点？\n\n此操作不可撤销。").arg(ids.size()),
                QStringLiteral("删除"), QStringLiteral("取消"), /*destructive=*/true))
            return;
    }

    const bool removed = m_store->removeProfiles(ids);
    if (!removed) {
        emit statusMessage(QStringLiteral("没有删除任何节点"), 3000);
        return;
    }
    if (!persist())
        return;
    rebuild();
    emit logMessage(QStringLiteral("已删除 %1 个节点").arg(ids.size()));
    emit statusMessage(QStringLiteral("已删除 %1 个节点").arg(ids.size()), 5000);
}

void ProfilesPage::onAddClicked()
{
    if (!m_store)
        return;

    const QString clipboard = QApplication::clipboard()->text().trimmed();
    const bool clipboardLooksLikeLink =
        clipboard.contains(QStringLiteral("://")) && !clipboard.contains(QLatin1Char('\n'))
        && clipboard.size() < 8192;

    M3::Dialog dialog(this);
    dialog.setTitle(QStringLiteral("新增节点"));
    dialog.setMessage(QStringLiteral(
        "粘贴分享链接（每行一条，支持 vmess:// vless:// trojan:// ss:// hy2://），"
        "或选择「手动填写」逐项创建。"));
    dialog.setInputEnabled(true, clipboardLooksLikeLink ? clipboard : QString());

    int mode = 0;
    dialog.addValidatedAction(QStringLiteral("导入链接"), true, false, [&dialog, &mode] {
        if (dialog.inputText().trimmed().isEmpty())
            return false;
        mode = 1;
        return true;
    });
    dialog.addValidatedAction(QStringLiteral("手动填写…"), false, false, [&mode] {
        mode = 2;
        return true;
    });
    dialog.addCancelAction();
    if (dialog.exec() != QDialog::Accepted || mode == 0)
        return;
    if (mode == 2) {
        openNodeEditor(QString());
        return;
    }
    importShareText(dialog.inputText());
}

void ProfilesPage::importShareText(const QString &text)
{
    if (!m_store)
        return;
    const QStringList lines = text.split(QLatin1Char('\n'), Qt::SkipEmptyParts);
    QStringList addedIds;
    QStringList failed;
    int limitSkipped = 0;
    for (const QString &rawLine : lines) {
        const QString line = rawLine.trimmed();
        if (line.isEmpty())
            continue;
        const UriParser::ParseOutcome outcome = UriParser::parse(line);
        if (!outcome.ok) {
            failed.append(QStringLiteral("[%1] %2")
                              .arg(outcome.error.code, outcome.error.detail));
            continue;
        }
        Profile p = outcome.profile;
        p.subscriptionId = ProfileStore::manualSubscriptionId();
        if (!m_store->addProfile(p)) {
            ++limitSkipped;
            continue;
        }
        const QString key = ProfileStore::dedupKey(p);
        for (const Profile &stored : m_store->profilesOf(p.subscriptionId)) {
            if (ProfileStore::dedupKey(stored) == key) {
                addedIds.append(stored.id);
                break;
            }
        }
    }

    if (addedIds.isEmpty()) {
        if (limitSkipped > 0 && failed.isEmpty()) {
            M3::Dialog::warning(
                this, QStringLiteral("新增节点"),
                QStringLiteral("节点数量已达上限 %1，无法继续新增。")
                    .arg(ProfileStore::kMaxProfiles));
            return;
        }
        if (limitSkipped > 0)
            failed.append(QStringLiteral("节点数量已达上限 %1")
                              .arg(ProfileStore::kMaxProfiles));
        M3::Dialog::warning(this, QStringLiteral("新增节点"),
                            QStringLiteral("没有解析出可用的节点。\n\n%1")
                                .arg(failed.isEmpty() ? QStringLiteral("输入为空")
                                                      : failed.join(QLatin1Char('\n'))));
        return;
    }

    if (!persist())
        return;
    rebuild();
    selectProfile(addedIds.last());

    QString message = QStringLiteral("已新增 %1 个节点").arg(addedIds.size());
    if (!failed.isEmpty())
        message += QStringLiteral("，%1 行无法识别").arg(failed.size());
    if (limitSkipped > 0)
        message += QStringLiteral("，%1 行因节点上限未导入").arg(limitSkipped);
    emit logMessage(message);
    emit statusMessage(message, 5000);
}

void ProfilesPage::showItemContextMenu(const QPoint &pos)
{
    if (!m_tree || !m_store)
        return;

    QTreeWidgetItem *item = m_tree->itemAt(pos);
    if (!item)
        return;

    QMenu menu(this);
    if (isGroupItem(item)) {
        const QString groupId = item->data(0, kRoleId).toString();
        const bool isManual = (groupId == ProfileStore::manualSubscriptionId());
        const Subscription *sub = isManual ? nullptr : m_store->findSubscription(groupId);
        const int nodeCount = m_store->profilesOf(groupId).size();

        QAction *refreshAction = nullptr;
        if (sub != nullptr) {
            refreshAction = menu.addAction(QStringLiteral("刷新这个订阅"));
            refreshAction->setEnabled(!sub->url.isEmpty());
            if (sub->url.isEmpty())
                refreshAction->setToolTip(QStringLiteral("该订阅没有保存地址，无法刷新"));
        }
        QAction *editSubAction = nullptr;
        if (!isManual && sub != nullptr)
            editSubAction = menu.addAction(QStringLiteral("编辑订阅…"));
        menu.addSeparator();
        QAction *removeAction = menu.addAction(
            isManual ? QStringLiteral("删除这一组的全部节点…")
                     : QStringLiteral("删除这个订阅…"));
        removeAction->setToolTip(
            QStringLiteral("会同时删除该分组下的 %1 个节点").arg(nodeCount));

        QAction *chosen = menu.exec(m_tree->viewport()->mapToGlobal(pos));
        if (!chosen)
            return;
        if (chosen == refreshAction)
            refreshSubscription(groupId);
        else if (chosen == removeAction)
            removeSubscriptionWithConfirm(groupId);
        else if (chosen == editSubAction)
            renameSubscription(groupId);
        return;
    }

    if (!isProfileItem(item))
        return;

    const QString profileId = item->data(0, kRoleId).toString();
    QAction *copyAction = menu.addAction(QStringLiteral("复制分享链接"));
    QAction *copyAddrAction = menu.addAction(QStringLiteral("复制节点地址（server:port）"));
    QAction *shareQrAction = menu.addAction(QStringLiteral("分享二维码…"));
    QAction *editAction = menu.addAction(QStringLiteral("编辑节点…"));
    menu.addSeparator();
    QAction *removeAction = menu.addAction(QStringLiteral("删除这个节点"));

    QAction *chosen = menu.exec(m_tree->viewport()->mapToGlobal(pos));
    if (!chosen)
        return;
    if (chosen == copyAction)
        copyShareUri(profileId);
    else if (chosen == copyAddrAction) {
        if (const Profile *p = m_store->find(profileId)) {
            QApplication::clipboard()->setText(QStringLiteral("%1:%2").arg(p->server).arg(p->port));
            emit statusMessage(QStringLiteral("已复制节点地址"), 3000);
        }
    } else if (chosen == shareQrAction) {
        showShareQr(profileId);
    } else if (chosen == editAction) {
        openNodeEditor(profileId);
    } else if (chosen == removeAction) {
        removeSingleProfile(profileId);
    }
}

void ProfilesPage::copyShareUri(const QString &profileId)
{
    if (!m_store)
        return;
    const Profile *p = m_store->find(profileId);
    if (!p)
        return;

    QString uri = ShareUri::build(*p);
    QString reason;
    if (uri.isEmpty()) {
        const QString raw = p->rawUri.trimmed();
        const bool redacted = raw.contains(QStringLiteral("***"))
                              || raw.contains(QStringLiteral("****"));
        if (!raw.isEmpty() && !redacted) {
            uri = raw;
        } else if (raw.isEmpty()) {
            reason = QStringLiteral("导入时没有保留链接原文（解析器不保存原始 URI）");
        } else {
            reason = QStringLiteral("保存的链接已脱敏（token/密码被替换为 ***）");
        }
    }
    if (uri.isEmpty()) {
        M3::Dialog::information(
            this, QStringLiteral("复制分享链接"),
            QStringLiteral("这个节点的分享链接无法复制。\n\n"
                           "原因：%1\n\n"
                           "你仍然可以右键选择「复制节点地址（server:port）」，"
                           "或重新导入该订阅以获得最新链接。")
                .arg(reason));
        return;
    }

    QApplication::clipboard()->setText(uri);
    emit statusMessage(QStringLiteral("已复制分享链接"), 3000);
    emit logMessage(QStringLiteral("已复制节点「%1」的分享链接").arg(p->name));
}

void ProfilesPage::renameProfile(const QString &profileId)
{
    openNodeEditor(profileId);
}

void ProfilesPage::openNodeEditor(const QString &profileId)
{
    if (!m_store)
        return;

    Profile base;
    if (!profileId.isEmpty()) {
        const Profile *found = m_store->find(profileId);
        if (!found)
            return;
        base = *found;
    } else {
        base.subscriptionId = ProfileStore::manualSubscriptionId();
        base.protocol = Protocol::Vless;
        base.transport = Transport::Tcp;
        base.security = Security::Tls;
        base.port = 443;
    }

    NodeEditorDialog dialog(this);
    dialog.setProfile(base);
    dialog.setSaveHandler([this](const Profile &profile) -> QString {
        if (auto valid = profile.validate(); !valid)
            return valid.error();

        BuildOptions options;
        options.socksPort = 10808;
        options.httpPort = 10809;
        options.statsEnabled = false;
        options.routingMode = 2;
        const BuildResult built = ConfigBuilder::build(profile, options);
        if (!built.ok)
            return QStringLiteral("%1：%2").arg(built.errorCode, built.errorDetail);

        Profile saved = profile;
        if (saved.id.isEmpty())
            saved.subscriptionId = ProfileStore::manualSubscriptionId();
        QString error;
        if (!m_store->addProfile(saved, &error)) {
            if (!saved.id.isEmpty())
                return error;
            return QStringLiteral("节点数量已达上限 %1，无法保存。").arg(ProfileStore::kMaxProfiles);
        }
        if (!m_store->save())
            return QStringLiteral("节点保存失败：请检查磁盘空间或写入权限（详见日志）。");
        rebuild();

        QString storedId = saved.id;
        if (storedId.isEmpty()) {
            const QString key = ProfileStore::dedupKey(saved);
            for (const Profile &stored : m_store->profilesOf(saved.subscriptionId)) {
                if (ProfileStore::dedupKey(stored) == key) {
                    storedId = stored.id;
                    break;
                }
            }
        }
        if (!storedId.isEmpty())
            selectProfile(storedId);
        emit logMessage(QStringLiteral("节点已保存：「%1」").arg(saved.name));
        emit statusMessage(QStringLiteral("节点已保存"), 3000);
        return {};
    });
    dialog.exec();
}

void ProfilesPage::showShareQr(const QString &profileId)
{
    if (!m_store)
        return;
    const Profile *profile = m_store->find(profileId);
    if (!profile)
        return;

    const QString uri = ShareUri::build(*profile);
    if (uri.isEmpty()) {
        M3::Dialog::warning(this, QStringLiteral("分享节点"),
                            QStringLiteral("该协议暂不支持重新生成分享链接。"));
        return;
    }

    QImage qr = QrCode::encode(uri, 5);
    if (qr.isNull()) {
        M3::Dialog::warning(this, QStringLiteral("分享节点"),
                            QStringLiteral("分享链接过长，无法生成二维码。请改用「复制链接」。"));
    } else if (qr.width() > 440) {
        qr = qr.scaledToWidth(440, Qt::SmoothTransformation);
    }

    M3::Dialog dialog(this);
    dialog.setMaximumWidth(640);
    dialog.setTitle(QStringLiteral("分享节点「%1」").arg(profile->name));
    dialog.setMessage(QStringLiteral(
        "二维码由当前节点字段实时生成；扫描后可导入同一份配置。"));
    if (!qr.isNull()) {
        auto *image = new QLabel(&dialog);
        image->setObjectName(QStringLiteral("shareQrImage"));
        image->setPixmap(QPixmap::fromImage(qr));
        image->setAlignment(Qt::AlignCenter);
        dialog.addContent(image);
    }

    auto *link = new QLineEdit(&dialog);
    link->setObjectName(QStringLiteral("shareQrLink"));
    link->setReadOnly(true);
    link->setText(uri);
    link->setCursorPosition(0);
    dialog.addContent(link);

    dialog.addValidatedAction(QStringLiteral("复制链接"), false, false, [this, uri] {
        QApplication::clipboard()->setText(uri);
        emit statusMessage(QStringLiteral("分享链接已复制"), 3000);
        return false;
    });
    dialog.addCancelAction(QStringLiteral("关闭"));
    dialog.exec();
}

void ProfilesPage::removeSingleProfile(const QString &profileId)
{
    if (!m_store)
        return;
    const Profile *p = m_store->find(profileId);
    if (!p)
        return;
    const QString name = p->name;

    const QString connectedName = connectedNameAmong({profileId});
    if (!connectedName.isEmpty()) {
        const bool ok = confirmDisconnectAndDelete(connectedName, 1);
        if (!ok)
            return;
        requestDisconnectForDelete(
            QStringLiteral("正在连接的节点「%1」被删除，已自动断开").arg(name));
    } else {
        if (!M3::Dialog::confirm(
                this, QStringLiteral("删除节点"),
                QStringLiteral("确定删除节点「%1」？\n\n此操作不可撤销。").arg(name),
                QStringLiteral("删除"), QStringLiteral("取消"), /*destructive=*/true))
            return;
    }

    if (!m_store->removeProfile(profileId))
        return;
    if (!persist())
        return;
    rebuild();
    emit logMessage(QStringLiteral("已删除节点「%1」").arg(name));
    emit statusMessage(QStringLiteral("已删除 1 个节点"), 5000);
}

void ProfilesPage::refreshSubscription(const QString &subscriptionId)
{
    if (!m_store)
        return;
    if (subscriptionId == ProfileStore::manualSubscriptionId()) {
        M3::Dialog::information(this, QStringLiteral("刷新订阅"),
                                QStringLiteral("「手动添加」里的节点没有订阅地址，无法刷新。"));
        return;
    }
    const Subscription *sub = m_store->findSubscription(subscriptionId);
    if (!sub || sub->url.trimmed().isEmpty()) {
        M3::Dialog::information(this, QStringLiteral("刷新订阅"),
                                QStringLiteral("这个订阅没有保存地址，无法刷新。"));
        return;
    }
    emit refreshSubscriptionRequested(subscriptionId);
}

void ProfilesPage::removeSubscriptionWithConfirm(const QString &subscriptionId)
{
    if (!m_store)
        return;

    const bool isManual = (subscriptionId == ProfileStore::manualSubscriptionId());
    const Subscription *sub = isManual ? nullptr : m_store->findSubscription(subscriptionId);
    const QString name = isManual ? QStringLiteral("手动添加")
                                  : (sub ? sub->name : QStringLiteral("未归属节点"));
    const int nodeCount = m_store->profilesOf(subscriptionId).size();

    QString detail;
    if (isManual)
        detail = QStringLiteral("将删除「%1」里的全部 %2 个节点（这些节点没有订阅地址，"
                                "删除后无法通过刷新找回）。").arg(name).arg(nodeCount);
    else
        detail = QStringLiteral("将删除订阅「%1」%2，"
                                "并同时删除它名下的 %3 个节点。\n\n"
                                "此操作不可撤销（之后可以重新导入该订阅地址找回节点）。")
                     .arg(name,
                          sub ? QStringLiteral("（%1）").arg(sub->displayUrl()) : QString(),
                          QString::number(nodeCount));

    const QString connectedName = connectedNameInSubscription(subscriptionId);
    if (!connectedName.isEmpty())
        detail += QStringLiteral("\n\n⚠️「%1」正在连接，删除将断开连接。").arg(connectedName);

    if (!M3::Dialog::confirm(this, QStringLiteral("删除订阅"),
                             QStringLiteral("确定删除吗？\n\n%1").arg(detail),
                             QStringLiteral("删除"), QStringLiteral("取消"),
                             /*destructive=*/true))
        return;

    if (!connectedName.isEmpty())
        requestDisconnectForDelete(
            QStringLiteral("订阅「%1」被删除，其中正在连接的节点「%2」已自动断开")
                .arg(name, connectedName));

    const bool removed = m_store->removeSubscription(subscriptionId);
    if (!removed) {
        emit statusMessage(QStringLiteral("没有删除任何内容"), 3000);
        return;
    }
    if (!persist())
        return;
    rebuild();
    emit logMessage(QStringLiteral("已删除订阅「%1」及其 %2 个节点").arg(name).arg(nodeCount));
    emit statusMessage(isManual ? QStringLiteral("已清空手动添加的节点")
                                : QStringLiteral("已删除订阅「%1」").arg(name),
                       5000);
}

void ProfilesPage::renameSubscription(const QString &subscriptionId)
{
    if (!m_store)
        return;
    const Subscription *found = m_store->findSubscription(subscriptionId);
    if (!found)
        return;
    Subscription sub = *found;

    M3::Dialog dialog(this);
    dialog.setTitle(QStringLiteral("编辑订阅"));
    dialog.setMessage(QStringLiteral(
        "可修改名称、订阅地址与自动更新间隔。地址变更后建议手动刷新一次。"));
    dialog.setMaximumWidth(640);

    auto *content = new QWidget(&dialog);
    auto *contentLayout = new QVBoxLayout(content);
    contentLayout->setContentsMargins(0, 0, 0, 0);
    contentLayout->setSpacing(10);
    auto addRow = [&contentLayout, &content](const QString &label, QWidget *field) {
        auto *row = new QWidget(content);
        auto *layout = new QHBoxLayout(row);
        layout->setContentsMargins(0, 0, 0, 0);
        layout->setSpacing(10);
        auto *text = new QLabel(label, row);
        text->setFixedWidth(96);
        text->setStyleSheet(QStringLiteral("color:%1;background:transparent;")
                                .arg(Theme::palette().onSurfaceVariant.name()));
        layout->addWidget(text);
        layout->addWidget(field, 1);
        contentLayout->addWidget(row);
    };

    auto *nameEdit = new QLineEdit(content);
    nameEdit->setText(sub.name);
    nameEdit->setObjectName(QStringLiteral("subscriptionNameField"));
    addRow(QStringLiteral("名称"), nameEdit);

    auto *urlEdit = new QLineEdit(content);
    urlEdit->setText(sub.url);
    urlEdit->setObjectName(QStringLiteral("subscriptionUrlField"));
    urlEdit->setPlaceholderText(QStringLiteral("https://…"));
    addRow(QStringLiteral("订阅地址"), urlEdit);

    auto *interval = new M3::Dropdown(content);
    interval->setObjectName(QStringLiteral("subscriptionIntervalDropdown"));
    SubscriptionDialog::populateIntervals(interval, sub.userInfo.updateIntervalHours,
                                          QStringLiteral("关闭自动更新"));
    addRow(QStringLiteral("自动更新"), interval);

    dialog.addContent(content);
    dialog.addValidatedAction(QStringLiteral("保存"), true, false,
                              [this, &dialog, &sub, nameEdit, urlEdit, interval] {
        const QString name = nameEdit->text().trimmed();
        if (name.isEmpty()) {
            dialog.setMessage(QStringLiteral("订阅名称不能为空。"));
            return false;
        }
        if (name.size() > kMaxSubscriptionNameLength) {
            dialog.setMessage(QStringLiteral("订阅名称不能超过 %1 个字符。")
                                  .arg(kMaxSubscriptionNameLength));
            return false;
        }
        const QString urlText = urlEdit->text().trimmed();
        const QUrl url(urlText, QUrl::StrictMode);
        if (!url.isValid() || url.host().isEmpty()
            || (url.scheme() != QLatin1String("http")
                && url.scheme() != QLatin1String("https"))) {
            dialog.setMessage(QStringLiteral("订阅地址必须是 http/https URL。"));
            return false;
        }
        const Subscription *current = m_store->findSubscription(sub.id);
        if (!current) {
            dialog.setMessage(QStringLiteral("订阅设置保存失败，请检查磁盘空间或写入权限。"));
            return false;
        }
        const bool urlChanged = ProfileStore::normalizeUrl(current->url)
                                != ProfileStore::normalizeUrl(urlText);
        if (urlChanged && m_store->subscriptionUrlInUse(urlText, sub.id)) {
            dialog.setMessage(QStringLiteral("该订阅地址已被其他订阅使用，请更换地址。"));
            return false;
        }
        sub = *current;
        sub.name = name;
        sub.url = urlText;
        if (urlChanged) {
            sub.lastRefreshAt = {};
            sub.lastRefreshError.clear();
            sub.userInfo = {};
        }
        sub.userInfo.updateIntervalHours = interval->currentData().toInt();
        if (!m_store->upsertSubscription(sub)) {
            emit statusMessage(QStringLiteral("订阅保存失败（可能达到数量上限或地址重复）"), 5000);
            dialog.setMessage(QStringLiteral("订阅保存失败：可能达到数量上限 %1，"
                                             "或该地址已被其他订阅使用。")
                                  .arg(ProfileStore::kMaxSubscriptions));
            return false;
        }
        if (!persist()) {
            dialog.setMessage(QStringLiteral("订阅设置保存失败，请检查磁盘空间或写入权限。"));
            return false;
        }
        rebuild();
        emit logMessage(QStringLiteral("订阅已更新：%1").arg(sub.name));
        emit statusMessage(QStringLiteral("订阅设置已保存"), 3000);
        return true;
    });
    dialog.addCancelAction();
    dialog.exec();
}
