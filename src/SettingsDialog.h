#pragma once

#include <QDialog>
#include <QString>

class QLabel;
class QSlider;

// 设置对话框：只负责「外观」三项（地图透明度 / 界面透明度 / 壁纸）。
//
// 关键设计：
//   · 改动**实时预览** —— 滑一下主窗口立刻变，不需要点确定才生效。
//     这是用户明确的期待（"滑一下就看到"），也是调透明度时唯一好用的方式。
//   · 点「取消」要把值**恢复成打开对话框时的原值**，
//     所以在构造时先记住一份原值，reject 时回滚。
//   · 持久化用 QSettings("Xraya", "xraya")，key 为
//     ui/mapOpacity、ui/uiOpacity、ui/wallpaperPath。
class SettingsDialog : public QDialog
{
    Q_OBJECT

public:
    explicit SettingsDialog(QWidget *parent = nullptr);

    // UI 透明度下限：低于 30% 时面板几乎看不见，文字对比度会崩，
    // 用户会失去所有可点击目标（这是不可恢复状态），所以钉死下限。
    static constexpr int kMinUiOpacity = 30;
    static constexpr int kMinMapOpacity = 0;
    static constexpr int kMaxOpacity = 100;

    // 从 QSettings 读取当前值（主窗口启动时也用它）。
    static int storedMapOpacity();
    static int storedUiOpacity();
    static QString storedWallpaperPath();

    // 取消 → 回滚到打开时的原值。
    //
    // 注意：这里**必须**保持 public。
    //   QDialog::reject() 原本是 public slot，若在子类里把它降成 protected，
    //   ① 外部/测试调用会编译失败；② 破坏了公开接口的访问级别（C++ 允许，
    //   但这是明确的坏味道，调用方无从得知）。
    void reject() override;

signals:
    // 滑块拖动时**每一下**都发，主窗口据此实时预览。
    void mapOpacityChanged(int percent);
    void uiOpacityChanged(int percent);
    void wallpaperChanged(const QString &path);
    // 强调色（十六进制，如 #7A6CFF）：用户可改，默认紫罗兰
    void accentColorChanged(const QString &hex);

protected:

private slots:
    void onMapSliderMoved(int value);
    void onUiSliderMoved(int value);
    void onPickWallpaper();
    void onClearWallpaper();

private:
    QWidget *buildOpacityRow(const QString &title, int minValue, int initialValue,
                             QSlider **sliderOut, QLabel **valueLabelOut);
    void updateValueLabel(QLabel *label, int value);
    void applyAcceptedValues();

    QSlider *m_mapSlider = nullptr;
    QSlider *m_uiSlider = nullptr;
    QLabel *m_mapValue = nullptr;
    QLabel *m_uiValue = nullptr;
    QLabel *m_wallpaperPath = nullptr;
    QString m_currentAccent;      // 当前强调色（十六进制）
    QString m_originalAccent;     // 打开对话框时的值，取消时用来回滚

    QString m_currentWallpaper;

    // 打开对话框时的原始值，用于「取消」回滚。
    int m_originalMap = 100;
    int m_originalUi = 100;
    QString m_originalWallpaper;
};
