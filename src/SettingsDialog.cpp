#include "SettingsDialog.h"

#include <QDialogButtonBox>
#include <QFileDialog>
#include <QFileInfo>
#include <QButtonGroup>
#include <QFormLayout>
#include <QSettings>
#include <QToolButton>
#include <QHBoxLayout>
#include <QLabel>
#include <QPushButton>
#include <QSettings>
#include <QSlider>
#include <QVBoxLayout>

namespace {

// QSettings 的 organization / application 名：("Xraya", "Xraya")。
//
// 为什么显式传两个参数，而不是用无参构造 QSettings()：
//   无参版本读的是 QCoreApplication 的 organizationName/applicationName，
//   那两个值依赖 main.cpp 在某一行之前被设置过 —— 一旦调用顺序变了，
//   设置就会"悄悄写到另一个文件里"，成为最难查的那类 bug。
//   显式传参后，路径永远固定是 ~/.config/Xraya/Xraya.conf，与调用顺序无关。
//
// 注意：QSettings 继承自 QObject，**不可拷贝、不可移动**，所以这里不能写成
//   "返回 QSettings 的工厂函数"（return by value 直接编译失败）。
//   改用 SettingsScope 这个持有者，用法与栈对象一致，析构时自动 sync 落盘。
class SettingsScope
{
public:
    SettingsScope()
        : m_settings(QStringLiteral("Xraya"), QStringLiteral("Xraya"))
    {
    }
    ~SettingsScope() { m_settings.sync(); }

    SettingsScope(const SettingsScope &) = delete;
    SettingsScope &operator=(const SettingsScope &) = delete;

    QSettings *operator->() { return &m_settings; }

private:
    QSettings m_settings;
};

constexpr const char *kKeyMapOpacity = "ui/mapOpacity";
constexpr const char *kKeyUiOpacity = "ui/uiOpacity";
constexpr const char *kKeyWallpaper = "ui/wallpaperPath";

// 从 QSettings 读一个百分比，读不到或越界就退回默认值。
int readPercent(const char *key, int fallback, int minValue)
{
    SettingsScope settings;
    const int value = settings->value(QString::fromLatin1(key), fallback).toInt();
    return qBound(minValue, value, 100);
}

} // namespace

int SettingsDialog::storedMapOpacity()
{
    return readPercent(kKeyMapOpacity, 100, kMinMapOpacity);
}

int SettingsDialog::storedUiOpacity()
{
    return readPercent(kKeyUiOpacity, 100, kMinUiOpacity);
}

QString SettingsDialog::storedWallpaperPath()
{
    SettingsScope settings;
    return settings->value(QString::fromLatin1(kKeyWallpaper)).toString();
}

SettingsDialog::SettingsDialog(QWidget *parent)
    : QDialog(parent)
{
    setWindowTitle(QStringLiteral("外观设置"));
    setModal(true);
    setMinimumWidth(460);

    // 先记住原值：用户点「取消」时要回到这里。
    m_originalMap = storedMapOpacity();
    m_originalUi = storedUiOpacity();
    m_originalWallpaper = storedWallpaperPath();
    m_currentWallpaper = m_originalWallpaper;

    auto *root = new QVBoxLayout(this);
    root->setContentsMargins(20, 20, 20, 16);
    root->setSpacing(14);

    auto *form = new QFormLayout;
    form->setLabelAlignment(Qt::AlignLeft | Qt::AlignVCenter);
    form->setHorizontalSpacing(16);
    form->setVerticalSpacing(12);

    form->addRow(QStringLiteral("地图透明度"),
                 buildOpacityRow(QStringLiteral("地图透明度"), kMinMapOpacity,
                                 m_originalMap, &m_mapSlider, &m_mapValue));
    form->addRow(QStringLiteral("界面透明度"),
                 buildOpacityRow(QStringLiteral("界面透明度"), kMinUiOpacity,
                                 m_originalUi, &m_uiSlider, &m_uiValue));

    // ★ 实时预览的命门：必须真的把滑块接到槽上。
    //   漏了这两行，对话框看起来完全正常（能拖、数值能变），
    //   但主窗口一点反应都没有 —— 属于"不报错、纯静默失效"的那类 bug，
    //   靠肉眼点几下很容易以为生效了。所以这条是靠抓图/AutoTest 才查出来的。
    connect(m_mapSlider, &QSlider::valueChanged, this, &SettingsDialog::onMapSliderMoved);
    connect(m_uiSlider, &QSlider::valueChanged, this, &SettingsDialog::onUiSliderMoved);

    // ---- 壁纸行：按钮 + 路径显示 ----
    auto *wallpaperRow = new QWidget(this);
    auto *wallpaperLayout = new QHBoxLayout(wallpaperRow);
    wallpaperLayout->setContentsMargins(0, 0, 0, 0);
    wallpaperLayout->setSpacing(8);

    auto *pickButton = new QPushButton(QStringLiteral("选择图片…"), wallpaperRow);
    connect(pickButton, &QPushButton::clicked, this, &SettingsDialog::onPickWallpaper);
    auto *clearButton = new QPushButton(QStringLiteral("清除"), wallpaperRow);
    clearButton->setObjectName(QStringLiteral("dangerButton"));
    connect(clearButton, &QPushButton::clicked, this, &SettingsDialog::onClearWallpaper);

    wallpaperLayout->addWidget(pickButton);
    wallpaperLayout->addWidget(clearButton);
    wallpaperLayout->addStretch(1);

    m_wallpaperPath = new QLabel(wallpaperRow);
    m_wallpaperPath->setObjectName(QStringLiteral("wallpaperPath"));
    m_wallpaperPath->setText(m_currentWallpaper.isEmpty()
                                 ? QStringLiteral("（未选择，使用深色渐变）")
                                 : QFileInfo(m_currentWallpaper).fileName());
    m_wallpaperPath->setToolTip(m_currentWallpaper);
    wallpaperLayout->addWidget(m_wallpaperPath);

    form->addRow(QStringLiteral("壁纸"), wallpaperRow);

    // ---- 强调色 ----
    // 用户要求："默认是紫，然后用户可以调"。
    //   用一排预设色块而不是 QColorDialog：颜色对话框在这个尺寸的
    //   设置页里太重（会弹整个色轮），而用户实际只需要"换个感觉"。
    auto *accentRow = new QWidget;
    auto *accentLayout = new QHBoxLayout(accentRow);
    accentLayout->setContentsMargins(0, 0, 0, 0);
    accentLayout->setSpacing(8);

    struct Preset { const char *name; const char *hex; };
    static const Preset kPresets[] = {
        {"紫罗兰", "#7A6CFF"},   // 默认
        {"天青",   "#3B9EF5"},
        {"翠绿",   "#2FBF71"},
        {"琥珀",   "#E8A33D"},
        {"玫红",   "#E8558A"},
        {"石墨",   "#8E93A3"},
    };

    QSettings stored;
    const QString currentAccent = stored.value(QStringLiteral("ui/accentColor"),
                                               QStringLiteral("#7A6CFF")).toString();
    m_currentAccent = currentAccent;

    auto *accentGroup = new QButtonGroup(accentRow);
    accentGroup->setExclusive(true);
    for (const Preset &preset : kPresets) {
        auto *swatch = new QToolButton(accentRow);
        swatch->setFixedSize(28, 28);
        swatch->setCursor(Qt::PointingHandCursor);
        swatch->setToolTip(QString::fromUtf8(preset.name));
        swatch->setCheckable(true);
        const QString hex = QString::fromLatin1(preset.hex);
        swatch->setChecked(hex.compare(currentAccent, Qt::CaseInsensitive) == 0);
        // 用圆点色块表示颜色；选中时套一圈白边
        swatch->setStyleSheet(QStringLiteral(
            "QToolButton { border: 2px solid transparent; border-radius: 14px;"
            "  background-color: %1; }"
            "QToolButton:hover { border-color: rgba(255,255,255,120); }"
            "QToolButton:checked { border-color: #FFFFFF; }").arg(hex));
        accentGroup->addButton(swatch);
        accentLayout->addWidget(swatch);
        connect(swatch, &QToolButton::clicked, this, [this, hex] {
            m_currentAccent = hex;
            emit accentColorChanged(hex);
        });
    }
    accentLayout->addStretch(1);
    form->addRow(QStringLiteral("强调色"), accentRow);

    root->addLayout(form);

    auto *hint = new QLabel(
        QStringLiteral("界面透明度最低 30%：再低面板几乎看不见，会无法点回设置。"),
        this);
    hint->setObjectName(QStringLiteral("settingsHint"));
    hint->setWordWrap(true);
    root->addWidget(hint);

    root->addStretch(1);

    // ---- 确定 / 取消 ----
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    buttons->button(QDialogButtonBox::Ok)->setText(QStringLiteral("确定"));
    buttons->button(QDialogButtonBox::Cancel)->setText(QStringLiteral("取消"));
    connect(buttons, &QDialogButtonBox::accepted, this, [this]() {
        applyAcceptedValues();
        accept();
    });
    connect(buttons, &QDialogButtonBox::rejected, this, &SettingsDialog::reject);
    root->addWidget(buttons);
}

QWidget *SettingsDialog::buildOpacityRow(const QString &title, int minValue, int initialValue,
                                          QSlider **sliderOut, QLabel **valueLabelOut)
{
    Q_UNUSED(title)

    auto *row = new QWidget(this);
    auto *layout = new QHBoxLayout(row);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(10);

    auto *slider = new QSlider(Qt::Horizontal, row);
    slider->setObjectName(QStringLiteral("opacitySlider"));
    slider->setRange(minValue, kMaxOpacity);
    slider->setValue(qBound(minValue, initialValue, kMaxOpacity));
    slider->setSingleStep(1);
    slider->setPageStep(10);
    // 拖动时也要发信号（不是只有松手才发），实时预览才有意义。
    slider->setTracking(true);

    auto *valueLabel = new QLabel(row);
    valueLabel->setObjectName(QStringLiteral("opacityValue"));
    valueLabel->setFixedWidth(44);
    valueLabel->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
    updateValueLabel(valueLabel, slider->value());

    layout->addWidget(slider, 1);
    layout->addWidget(valueLabel);

    *sliderOut = slider;
    *valueLabelOut = valueLabel;
    return row;
}

void SettingsDialog::updateValueLabel(QLabel *label, int value)
{
    if (label)
        label->setText(QStringLiteral("%1%").arg(value));
}

void SettingsDialog::onMapSliderMoved(int value)
{
    updateValueLabel(m_mapValue, value);
    // 实时预览：主窗口收到就立刻 setMapOpacity，不写盘。
    emit mapOpacityChanged(value);
}

void SettingsDialog::onUiSliderMoved(int value)
{
    updateValueLabel(m_uiValue, value);
    emit uiOpacityChanged(value);
}

void SettingsDialog::onPickWallpaper()
{
    const QString startDir = m_currentWallpaper.isEmpty()
                                 ? QString()
                                 : QFileInfo(m_currentWallpaper).absolutePath();
    const QString path = QFileDialog::getOpenFileName(
        this, QStringLiteral("选择壁纸"), startDir,
        QStringLiteral("图片 (*.png *.jpg *.jpeg *.webp *.bmp);;所有文件 (*)"));
    if (path.isEmpty())
        return;

    m_currentWallpaper = path;
    m_wallpaperPath->setText(QFileInfo(path).fileName());
    m_wallpaperPath->setToolTip(path);
    emit wallpaperChanged(path);
}

void SettingsDialog::onClearWallpaper()
{
    m_currentWallpaper.clear();
    m_wallpaperPath->setText(QStringLiteral("（未选择，使用深色渐变）"));
    m_wallpaperPath->setToolTip(QString());
    emit wallpaperChanged(QString());
}

void SettingsDialog::applyAcceptedValues()
{
    // 只有点「确定」才落盘 —— 拖动过程中写 QSettings 会造成大量无谓 IO。
    SettingsScope settings;
    settings->setValue(QString::fromLatin1(kKeyMapOpacity), m_mapSlider->value());
    settings->setValue(QString::fromLatin1(kKeyUiOpacity), m_uiSlider->value());
    settings->setValue(QString::fromLatin1(kKeyWallpaper), m_currentWallpaper);
}

void SettingsDialog::reject()
{
    // 取消 → 把实时预览过的值回滚成打开对话框时的原值。
    // 不回滚的话，「取消」就变成了「确定」，用户会失去反悔的机会。
    if (m_mapSlider->value() != m_originalMap) {
        m_mapSlider->setValue(m_originalMap);
        emit mapOpacityChanged(m_originalMap);
    }
    if (m_uiSlider->value() != m_originalUi) {
        m_uiSlider->setValue(m_originalUi);
        emit uiOpacityChanged(m_originalUi);
    }
    if (m_currentWallpaper != m_originalWallpaper)
        emit wallpaperChanged(m_originalWallpaper);

    QDialog::reject();
}
