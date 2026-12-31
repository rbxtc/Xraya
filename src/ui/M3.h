#pragma once
//
// Material 3 Expressive widget library built on Qt Widgets.

#include <QAbstractButton>
#include <QColor>
#include <QDialog>
#include <QIcon>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QSlider>
#include <QString>
#include <QStyledItemDelegate>
#include <QVariant>
#include <QVector>
#include <QWidget>

#include <functional>
#include <optional>

class QHBoxLayout;
class QVBoxLayout;
class QEnterEvent;
class QKeyEvent;
class QMouseEvent;
class QPaintEvent;
class QPainter;
class QPropertyAnimation;
class QResizeEvent;
class QTimer;
class QVariantAnimation;
class QFrame;
class QPlainTextEdit;
class QGraphicsOpacityEffect;

namespace M3 {

namespace Shape {
constexpr int Xs = 8;
constexpr int Sm = 12;
constexpr int Md = 16;
constexpr int Lg = 24;
constexpr int Xl = 32;
constexpr int Full = 999;
} // namespace Shape

constexpr int kSidebarWidth = 80;
constexpr int kSidebarItemHeight = 64;

enum class CardRole {
    SurfaceLowest,
    SurfaceLow,
    SurfaceContainer,
    SurfaceHigh,
    SurfaceHighest,
    PrimaryContainer,
    SecondaryContainer,
    TertiaryContainer,
    ErrorContainer,
    Transparent,
};

QColor cardColor(CardRole role);

class Card : public QWidget
{
    Q_OBJECT

public:
    explicit Card(CardRole role = CardRole::SurfaceLow, int radius = Shape::Lg,
                  QWidget *parent = nullptr);

    void setRole(CardRole role);
    CardRole role() const { return m_role; }
    void setRadius(int radius);
    int radius() const { return m_radius; }

    void setInteractive(bool interactive);
    bool isInteractive() const { return m_interactive; }
    void setSelected(bool selected);
    bool isSelected() const { return m_selected; }
    void setHairline(bool enabled);
    bool hairline() const { return m_hairline; }

protected:
    void paintEvent(QPaintEvent *event) override;
    void mousePressEvent(QMouseEvent *event) override;
    void mouseReleaseEvent(QMouseEvent *event) override;
    void enterEvent(QEnterEvent *event) override;
    void leaveEvent(QEvent *event) override;

signals:
    void clicked();

private:
    CardRole m_role = CardRole::SurfaceLow;
    int m_radius = Shape::Lg;
    bool m_interactive = false;
    bool m_selected = false;
    bool m_hairline = false;
    bool m_hovered = false;
    bool m_pressed = false;
};

enum class ButtonVariant {
    Filled,
    Tonal,
    Outlined,
    Text,
    Error,
};

enum class ButtonSize {
    Small,   // 32
    Medium,  // 40
    Large,   // 56
};

class PillButton : public QPushButton
{
    Q_OBJECT
    Q_PROPERTY(qreal morphProgress READ morphProgress WRITE setMorphProgress)

public:
    explicit PillButton(const QString &text = QString(), QWidget *parent = nullptr);

    void setVariant(ButtonVariant variant);
    ButtonVariant variant() const { return m_variant; }

    void setButtonSize(ButtonSize size);
    ButtonSize buttonSize() const { return m_size; }

    void setLeadingIcon(const QString &resourcePath, int pixels = 18);
    void clearLeadingIcon();
    void setTrailingIcon(const QString &resourcePath, int pixels = 14);
    void clearTrailingIcon();

    void setIconOnly(bool iconOnly);
    bool isIconOnly() const { return m_iconOnly; }

    void setCornerRadius(int radius);
    int cornerRadius() const { return m_cornerRadius; }

    void setSelected(bool selected);
    bool isSelected() const { return m_selected; }

    qreal morphProgress() const { return m_morphProgress; }
    void setMorphProgress(qreal progress);
    void morphTo(qreal target, bool animate = true);

    void setLoading(bool loading);
    bool isLoading() const { return m_loading; }

    void refreshTheme();

    QColor containerColor() const;
    QColor contentColor() const;

    QSize sizeHint() const override;
    QSize minimumSizeHint() const override;

protected:
    void showEvent(QShowEvent *event) override;
    void hideEvent(QHideEvent *event) override;
    void paintEvent(QPaintEvent *event) override;
    void enterEvent(QEnterEvent *event) override;
    void leaveEvent(QEvent *event) override;
    void focusInEvent(QFocusEvent *event) override;
    void focusOutEvent(QFocusEvent *event) override;

private:
    void updateLoadingAnimation();
    int heightForSize() const;
    int horizontalPadding() const;
    QFont labelFont() const;

    ButtonVariant m_variant = ButtonVariant::Filled;
    ButtonSize m_size = ButtonSize::Medium;
    QString m_iconResource;
    int m_iconPixels = 18;
    QString m_trailingIconResource;
    int m_trailingIconPixels = 14;
    bool m_iconOnly = false;
    int m_cornerRadius = -1;
    bool m_selected = false;
    bool m_focusVisible = false;
    qreal m_morphProgress = 0.0;
    QPropertyAnimation *m_morphAnim = nullptr;
    bool m_loading = false;
    qreal m_spinAngle = 0.0;
    QVariantAnimation *m_spinAnim = nullptr;
};

class Slider : public QSlider
{
    Q_OBJECT

public:
    explicit Slider(QWidget *parent = nullptr);

    QSize sizeHint() const override;
    QSize minimumSizeHint() const override;

protected:
    void paintEvent(QPaintEvent *event) override;
    void mousePressEvent(QMouseEvent *event) override;
    void mouseMoveEvent(QMouseEvent *event) override;
    void mouseReleaseEvent(QMouseEvent *event) override;
    void enterEvent(QEnterEvent *event) override;
    void leaveEvent(QEvent *event) override;
    void focusInEvent(QFocusEvent *event) override;
    void focusOutEvent(QFocusEvent *event) override;

private:
    void updateValueFromPosition(int x);
    void animateThumbWidth(qreal target);

    qreal m_thumbWidth = 8.0;
    bool m_dragging = false;
    bool m_hovered = false;
    bool m_focusVisible = false;
    QVariantAnimation *m_thumbAnim = nullptr;
};

class SegmentedControl : public QWidget
{
    Q_OBJECT

public:
    explicit SegmentedControl(QWidget *parent = nullptr);

    void addOption(const QString &text, const QString &iconResource = QString());
    int count() const { return m_options.size(); }
    int currentIndex() const { return m_current; }
    void setCurrentIndex(int index);
    void setCompact(bool compact);
    bool isCompact() const { return m_compact; }

    QSize sizeHint() const override;
    QSize minimumSizeHint() const override;

signals:
    void currentChanged(int index);

protected:
    void paintEvent(QPaintEvent *event) override;
    void mousePressEvent(QMouseEvent *event) override;
    void mouseMoveEvent(QMouseEvent *event) override;
    void leaveEvent(QEvent *event) override;
    void keyPressEvent(QKeyEvent *event) override;
    void focusInEvent(QFocusEvent *event) override;
    void focusOutEvent(QFocusEvent *event) override;

private:
    struct Option
    {
        QString text;
        QString icon;
    };

    QRect segmentRect(int index) const;
    QRect sliderRect() const;
    int segmentAt(const QPoint &pos) const;
    int compactWidthHint() const;

    QVector<Option> m_options;
    int m_current = 0;
    int m_hover = -1;
    bool m_focusVisible = false;
    bool m_compact = false;
    qreal m_progress = 0.0;
    QVariantAnimation *m_anim = nullptr;
};

class NumberField : public QWidget
{
    Q_OBJECT

public:
    explicit NumberField(QWidget *parent = nullptr);

    int value() const { return m_value; }
    void setValue(int value);
    void setRange(int minimum, int maximum);
    int minimum() const { return m_min; }
    int maximum() const { return m_max; }
    void setStep(int step);

    QSize sizeHint() const override;
    QSize minimumSizeHint() const override;

signals:
    void valueChanged(int value);

protected:
    void paintEvent(QPaintEvent *event) override;
    bool eventFilter(QObject *watched, QEvent *event) override;

private:
    void commitText();
    void adjust(int delta);
    void syncButtons();

    QLineEdit *m_edit = nullptr;
    PillButton *m_minus = nullptr;
    PillButton *m_plus = nullptr;
    int m_value = 0;
    int m_min = 1;
    int m_max = 65535;
    int m_step = 1;
    bool m_syncing = false;
};

class ColorSwatch : public QAbstractButton
{
    Q_OBJECT

public:
    explicit ColorSwatch(const QColor &color, QWidget *parent = nullptr);

    void setColor(const QColor &color);
    QColor color() const { return m_color; }

    QSize sizeHint() const override { return QSize(36, 36); }

protected:
    void paintEvent(QPaintEvent *event) override;
    void enterEvent(QEnterEvent *event) override;
    void leaveEvent(QEvent *event) override;
    void focusInEvent(QFocusEvent *event) override;
    void focusOutEvent(QFocusEvent *event) override;

private:
    QColor m_color;
    bool m_hovered = false;
    bool m_focusVisible = false;
};

class Switch : public QAbstractButton
{
    Q_OBJECT
    Q_PROPERTY(qreal thumbProgress READ thumbProgress WRITE setThumbProgress)

public:
    explicit Switch(QWidget *parent = nullptr);

    qreal thumbProgress() const { return m_progress; }
    void setThumbProgress(qreal progress);

    QSize sizeHint() const override;
    QSize minimumSizeHint() const override { return sizeHint(); }

protected:
    void paintEvent(QPaintEvent *event) override;
    void enterEvent(QEnterEvent *event) override;
    void leaveEvent(QEvent *event) override;
    void focusInEvent(QFocusEvent *event) override;
    void focusOutEvent(QFocusEvent *event) override;

private:
    void animateTo(bool checked);

    qreal m_progress = 0.0;
    bool m_hovered = false;
    bool m_focusVisible = false;
    QPropertyAnimation *m_anim = nullptr;
};

class Chip : public QAbstractButton
{
    Q_OBJECT

public:
    explicit Chip(const QString &text = QString(), QWidget *parent = nullptr);

    void setLeadingIcon(const QString &resourcePath, int pixels = 14);
    void setActive(bool active);
    bool isActive() const { return m_active; }
    void setCheckIndicatorVisible(bool visible);

    QSize sizeHint() const override;
    QSize minimumSizeHint() const override { return sizeHint(); }

protected:
    void paintEvent(QPaintEvent *event) override;
    void enterEvent(QEnterEvent *event) override;
    void leaveEvent(QEvent *event) override;
    void focusInEvent(QFocusEvent *event) override;
    void focusOutEvent(QFocusEvent *event) override;

private:
    QString m_icon;
    int m_iconPixels = 14;
    bool m_active = false;
    bool m_checkIndicator = true;
    bool m_hovered = false;
    bool m_focusVisible = false;
};

class ListCardDelegate : public QStyledItemDelegate
{
public:
    explicit ListCardDelegate(QObject *parent = nullptr);

    QSize sizeHint(const QStyleOptionViewItem &option, const QModelIndex &index) const override;
    void paint(QPainter *painter, const QStyleOptionViewItem &option,
               const QModelIndex &index) const override;
};

class Badge : public QWidget
{
    Q_OBJECT

public:
    enum class Tone { Neutral, Primary, Success, Warning, Error };

    explicit Badge(const QString &text = QString(), Tone tone = Tone::Neutral,
                   QWidget *parent = nullptr);

    void setText(const QString &text);
    QString text() const { return m_text; }
    void setTone(Tone tone);
    Tone tone() const { return m_tone; }

    QSize sizeHint() const override;

protected:
    void paintEvent(QPaintEvent *event) override;

private:
    QString m_text;
    Tone m_tone = Tone::Neutral;
};

class ElidedLabel : public QLabel
{
    Q_OBJECT

public:
    explicit ElidedLabel(const QString &text = QString(), QWidget *parent = nullptr);
    QSize minimumSizeHint() const override;

protected:
    void paintEvent(QPaintEvent *event) override;
};

class LinearProgress : public QWidget
{
    Q_OBJECT
    Q_PROPERTY(qreal phase READ phase WRITE setPhase)

public:
    explicit LinearProgress(QWidget *parent = nullptr);

    void setValue(qreal value);
    qreal value() const { return m_value; }
    void setIndeterminate(bool indeterminate);
    bool isIndeterminate() const { return m_indeterminate; }
    void setAccentColor(const QColor &color);

    qreal phase() const { return m_phase; }
    void setPhase(qreal phase);

    QSize sizeHint() const override;
    QSize minimumSizeHint() const override { return QSize(60, 8); }

protected:
    void paintEvent(QPaintEvent *event) override;
    void showEvent(QShowEvent *event) override;
    void hideEvent(QHideEvent *event) override;

private:
    qreal m_value = 0.0;
    bool m_indeterminate = false;
    qreal m_phase = 0.0;
    QColor m_accent;
    QVariantAnimation *m_anim = nullptr;
};

class Dropdown : public QWidget
{
    Q_OBJECT

public:
    explicit Dropdown(QWidget *parent = nullptr);
    ~Dropdown() override;

    void addItem(const QString &text, const QVariant &data = QVariant());
    void clearItems();
    int count() const { return m_items.size(); }
    int currentIndex() const { return m_current; }
    void setCurrentIndex(int index);
    QString currentText() const;
    QVariant currentData() const;
    void setPlaceholderText(const QString &text);

    QSize sizeHint() const override;
    QSize minimumSizeHint() const override { return sizeHint(); }

signals:
    void currentIndexChanged(int index);

protected:
    void paintEvent(QPaintEvent *event) override;
    void mousePressEvent(QMouseEvent *event) override;
    void enterEvent(QEnterEvent *event) override;
    void leaveEvent(QEvent *event) override;
    void focusInEvent(QFocusEvent *event) override;
    void focusOutEvent(QFocusEvent *event) override;
    void keyPressEvent(QKeyEvent *event) override;
    void resizeEvent(QResizeEvent *event) override;

private:
    struct Item
    {
        QString text;
        QVariant data;
    };

    void openPopup();
    void closePopup();
    void paintItem(QPainter &painter, const QRectF &rect, int index, bool hovered) const;

    QVector<Item> m_items;
    int m_current = -1;
    QString m_placeholder = QStringLiteral("请选择");
    bool m_hovered = false;
    bool m_focusVisible = false;
    QFrame *m_popup = nullptr;
    QWidget *m_popupList = nullptr;
    int m_popupHover = -1;
};

class Dialog : public QDialog
{
    Q_OBJECT

public:
    enum class Kind { Info, Warning, Error, Question };

    explicit Dialog(QWidget *parent = nullptr);
    ~Dialog() override;

    void setTitle(const QString &title);
    void setMessage(const QString &message);
    void setKind(Kind kind);
    void setInputEnabled(bool multiline, const QString &initialText = QString());
    QString inputText() const;
    void addContent(QWidget *widget);
    void addAction(const QString &text, bool primary, bool destructive,
                   const std::function<void()> &handler);
    void addValidatedAction(const QString &text, bool primary, bool destructive,
                            const std::function<bool()> &handler);
    void addCancelAction(const QString &text = QStringLiteral("取消"));
    void setButtons(const QString &confirmText, const QString &cancelText,
                    bool destructive = false);

    QSize sizeHint() const override;

    static void information(QWidget *parent, const QString &title, const QString &message);
    static void warning(QWidget *parent, const QString &title, const QString &message);
    static bool confirm(QWidget *parent, const QString &title, const QString &message,
                        const QString &confirmText = QStringLiteral("确定"),
                        const QString &cancelText = QStringLiteral("取消"),
                        bool destructive = false);
    static std::optional<QString> getText(QWidget *parent, const QString &title,
                                          const QString &label,
                                          const QString &initial = QString(),
                                          bool multiline = false);

protected:
    void paintEvent(QPaintEvent *event) override;
    void showEvent(QShowEvent *event) override;
    void hideEvent(QHideEvent *event) override;

private:
    void centerOnParent();

    QLabel *m_title = nullptr;
    QLabel *m_icon = nullptr;
    QLabel *m_message = nullptr;
    QLabel *m_inputLabel = nullptr;
    QLineEdit *m_edit = nullptr;
    QPlainTextEdit *m_multiline = nullptr;
    QVBoxLayout *m_root = nullptr;
    QHBoxLayout *m_actions = nullptr;
    QWidget *m_scrim = nullptr;
    Kind m_kind = Kind::Info;
    QString m_confirmText = QStringLiteral("确定");
    QString m_cancelText = QStringLiteral("取消");
    bool m_destructive = false;
    bool m_dialogOk = false;
    QString m_dialogInput;
};

class Snackbar : public QWidget
{
    Q_OBJECT

public:
    explicit Snackbar(QWidget *parent);

    void showMessage(const QString &text, int timeoutMs = 4000,
                     const QString &actionText = QString(),
                     const std::function<void()> &action = {});
    void clearQueue();

    void setAreaInsets(int left, int bottom);

    QSize sizeHint() const override;

protected:
    bool eventFilter(QObject *watched, QEvent *event) override;
    void paintEvent(QPaintEvent *event) override;
    void mousePressEvent(QMouseEvent *event) override;
    void mouseMoveEvent(QMouseEvent *event) override;

private:
    struct Message
    {
        QString text;
        int timeoutMs = 4000;
        QString actionText;
        std::function<void()> action;
    };

    void showNext();
    void dismiss();
    void reposition();
    QRect actionRect() const;

    QVector<Message> m_queue;
    Message m_current;
    QTimer *m_timer = nullptr;
    QVariantAnimation *m_fade = nullptr;
    QGraphicsOpacityEffect *m_effect = nullptr;
    bool m_hovered = false;
    int m_areaLeft = 0;
    int m_areaBottom = 0;
};

class StatusDot : public QLabel
{
    Q_OBJECT

public:
    explicit StatusDot(QWidget *parent = nullptr);

    void setPhase(int phase);
    int phase() const { return m_phase; }

    QSize sizeHint() const override { return QSize(12, 12); }

protected:
    void paintEvent(QPaintEvent *event) override;

private:
    int m_phase = 0;
};

class Sidebar : public QWidget
{
    Q_OBJECT

public:
    explicit Sidebar(QWidget *parent = nullptr);

    int addItem(const QString &iconResource, const QString &label);
    int count() const { return m_items.size(); }

    int currentIndex() const { return m_current; }
    Q_INVOKABLE void setCurrentIndex(int index);
    Q_INVOKABLE void setCurrentRow(int index) { setCurrentIndex(index); }
    int currentRow() const { return m_current; }

    void setStatusText(const QString &text);
    QString statusText() const { return m_statusText; }
    void setStatusPhase(int phase);
    StatusDot *statusDot() const { return m_dot; }

    void setPanelAlpha(int alpha);

    void refreshTheme();

    // Geometry and animation state queries used by pixel assertions in tests:
    // pillRectForItem() returns the static slot rect for index (no animation);
    // activePillRect() returns the current painted selected-pill rect, including
    // its sliding position.
    QRect pillRectForItem(int index) const;
    QRect activePillRect() const;
    // Read-only current top of the selected pill in pixels; when idle it equals
    // indicatorRect(m_current).top().
    qreal indicatorTopForTest() const { return m_indicatorTop; }

signals:
    void currentChanged(int index);
    void statusClicked();

protected:
    void paintEvent(QPaintEvent *event) override;
    void resizeEvent(QResizeEvent *event) override;
    void mouseMoveEvent(QMouseEvent *event) override;
    void mousePressEvent(QMouseEvent *event) override;
    void mouseReleaseEvent(QMouseEvent *event) override;
    void leaveEvent(QEvent *event) override;
    void keyPressEvent(QKeyEvent *event) override;
    void focusInEvent(QFocusEvent *event) override;
    void focusOutEvent(QFocusEvent *event) override;
    QSize sizeHint() const override;

    // Whether switching items animates the selected pill. Defaults to the
    // system motion preference (Motion::enabled()); GUI tests can override it
    // in a subclass to assert intermediate frames in offscreen mode.
    virtual bool animationsEnabled() const;

private:
    struct Item
    {
        QString icon;
        QString label;
    };

    QRect itemRect(int index) const;
    QRect indicatorRect(int index) const;
    QRect statusCardRect() const;
    int itemAt(const QPoint &pos) const;
    // Two-pass painting: background pills (hover / selected) first, then icons
    // and labels.
    void paintPills(QPainter &painter) const;
    void paintItemContent(QPainter &painter, int index) const;
    void syncDotGeometry();

    QVector<Item> m_items;
    int m_current = 0;
    int m_hover = -1;
    QString m_statusText = QStringLiteral("未连接");
    int m_statusPhase = 0;
    int m_panelAlpha = 255;
    bool m_focusVisible = false;
    StatusDot *m_dot = nullptr;
    // Current top of the selected pill in pixels. It sits between slots while
    // animating and equals indicatorRect(m_current).top() when idle. Icons and
    // labels never use this value; they stay on their static slots.
    qreal m_indicatorTop = -1.0;
    QVariantAnimation *m_indicatorAnim = nullptr;
};

class PageHeader : public QWidget
{
    Q_OBJECT

public:
    PageHeader(const QString &iconResource, const QString &title, const QString &subtitle,
               QWidget *parent = nullptr);

    void addAction(QWidget *action);
    void setTitleText(const QString &text);
    void setSubtitleText(const QString &text);
    void refreshTheme();

private:
    void applyTextColors();

    QString m_iconResource;
    Card *m_badge = nullptr;
    QLabel *m_icon = nullptr;
    QLabel *m_title = nullptr;
    QLabel *m_subtitle = nullptr;
    QHBoxLayout *m_actions = nullptr;
};

class Page : public QWidget
{
    Q_OBJECT

public:
    Page(const QString &iconResource, const QString &title, const QString &subtitle,
         QWidget *parent = nullptr);

    PageHeader *header() const { return m_header; }
    QVBoxLayout *bodyLayout() const { return m_body; }

protected:
    void resizeEvent(QResizeEvent *event) override;

private:
    PageHeader *m_header = nullptr;
    QVBoxLayout *m_body = nullptr;
};

class SearchField : public QWidget
{
    Q_OBJECT

public:
    explicit SearchField(QWidget *parent = nullptr);

    QLineEdit *lineEdit() const { return m_edit; }
    void setEditObjectName(const QString &name);

    QString text() const;
    void setText(const QString &text);
    void clear();
    void setPlaceholderText(const QString &text);
    void setClearButtonEnabled(bool enabled);

    QSize sizeHint() const override;
    void refreshTheme();

signals:
    void textChanged(const QString &text);

protected:
    void paintEvent(QPaintEvent *event) override;
    void enterEvent(QEnterEvent *event) override;
    void leaveEvent(QEvent *event) override;
    bool eventFilter(QObject *watched, QEvent *event) override;

private:
    QLineEdit *m_edit = nullptr;
    bool m_hovered = false;
};

class StatusPill : public QWidget
{
    Q_OBJECT

public:
    explicit StatusPill(QWidget *parent = nullptr);

    QLabel *label() const { return m_label; }
    void setRunning(bool running);
    bool isRunning() const { return m_running; }
    void setPhase(int phase);
    int phase() const { return m_phase; }
    void refreshTheme();

    QSize sizeHint() const override;

protected:
    void paintEvent(QPaintEvent *event) override;

private:
    QLabel *m_label = nullptr;
    bool m_running = false;
    int m_phase = 0;
};

} // namespace M3
