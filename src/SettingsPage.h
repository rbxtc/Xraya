#pragma once

#include <QWidget>

class QLabel;
class QSlider;
class QComboBox;
class QLineEdit;
class QSpinBox;
class QCheckBox;
class QPushButton;
class QToolButton;
class QButtonGroup;
class QVBoxLayout;
class QProcess;
class QResizeEvent;

// 设置页 —— **整页**（不是弹窗，也不再是抽屉里的一页）。
//
// 为什么从 QDialog 改成内嵌页面：
//   用户明确要求"设置不应该是独立弹出窗口"。弹窗在本项目里有三个实际坏处：
//     ① 它自带一层窗口装饰，和"壁纸 + 半透明面板"的整体视觉语言割裂；
//     ② 弹窗里改透明度看不到主窗口实时效果（被弹窗挡住）；
//     ③ 用户调完必须点"确定/取消"，而这里每一项都是即时生效的偏好，
//        弹窗的"事务式"交互模型并不合适。
//
// 为什么从"抽屉里的一页"改成"整页"（本轮重构）：
//   抽屉只有 320~600px 宽、最多 88% 高，设置项塞进去必须靠滚 ——
//   用户的原话是"怎么所有界面都有那个抽屉"。改成整页后（MainWindow 的
//   m_pageStack 页 3）可用宽度到 1100+。
//
// 布局约束（用户明确要求，2026-11-29）：
//   设置页必须**严格单列纵向排列**，任何窗口宽度下都不切换成两列 / 网格。
//   所有分组按「外观 → 连接 → 数据 → 关于」从上到下依次排列；
//   单列内容仍受 kFormMaxWidth（720）约束，超宽窗口下靠左对齐、右侧留白，
//   避免设置项被横向拉满（眼睛要来回扫）。
class SettingsPage : public QWidget
{
    Q_OBJECT

public:
    explicit SettingsPage(QWidget *parent = nullptr);
    // 退出时若版本探测进程还在跑，先收掉它。
    //
    // 为什么需要：QProcess 作为本控件的子对象，析构时若子进程仍在运行，
    // Qt 只会打一行 "QProcess: Destroyed while process is still running"
    // 然后强杀 —— 那条警告会混进 QA 的启动日志，也可能留下僵尸进程。
    // 关窗口是用户最后一动作，不能在这里出现任何可疑输出。
    ~SettingsPage() override;

    // 从持久化存储 / Settings 单例载入当前值到控件（不触发信号）。
    void reload();

    // 主题切换后刷新 icon-only 按钮的预染色图标。
    void applyTheme();

    static constexpr int kMinUiOpacity = 30;

signals:
    // —— 外观 ——
    void mapOpacityChanged(int percent);
    void uiOpacityChanged(int percent);
    // 主题：0 = 深色，1 = 浅色（与 QSettings ui/themeMode 同值）。
    void themeModeChanged(int mode);
    void accentColorChanged(const QString &hex);
    void wallpaperPicked(const QString &path);
    void wallpaperCleared();

    // —— 连接 ——
    void corePathChanged(const QString &path);
    void socksPortChanged(int port);
    void httpPortChanged(int port);

    // —— 数据 ——
    void geoModeChanged(int mode);       // 0=名称启发式 1=离线库 2=在线API
    void geoUpdateRequested();

protected:
    // 只调整**单列的宽度**（min(720, 可用宽度)），不改变列数。
    // 用 resize 驱动而不是让布局按 sizeHint 决定：QHBoxLayout 在
    // "子项有 max-width + stretch" 时会把子项居中，而设置表单必须贴左；
    // 固定宽度 + 右侧 stretch 才能同时满足"贴左"与"够宽"。
    void resizeEvent(QResizeEvent *event) override;

private:
    void buildAppearance(QVBoxLayout *root);
    void buildConnection(QVBoxLayout *root);
    void buildData(QVBoxLayout *root);
    // 「关于」分组（UI-STYLE.md §4.6 Z1/Z2/Z5，只读展示）。
    // 放在最底部：用户说「设置选项少了很多东西」，而排障时第一句总是
    // "我这是哪个版本 / 内核是哪个 / 配置在哪" —— 这三条恰恰最该有个固定位置。
    void buildAbout(QVBoxLayout *root);

    // 跑 `xray version` 取第一行填到 m_coreVersionLabel。
    //
    // 为什么用 QProcess 而不是在 pickCore() 里同步跑：
    //   同步跑（waitForFinished）会卡住 UI 线程；内核路径可能指向一个网络盘
    //   或一个不是 xray 的可执行文件（SPEC 决策 9 允许用户手选），
    //   最坏情况卡满超时。异步 + 5s 超时，拿不到就写"未检测到"，不阻断任何事。
    void probeCoreVersion(const QString &corePath);
    void reloadAbout();

    void pickWallpaper();
    void pickCore();

    // 外观
    QButtonGroup *m_themeGroup = nullptr;
    QSlider *m_mapOpacity = nullptr;
    QLabel *m_mapOpacityValue = nullptr;
    QSlider *m_uiOpacity = nullptr;
    QLabel *m_uiOpacityValue = nullptr;
    QWidget *m_accentRow = nullptr;
    QLabel *m_wallpaperName = nullptr;

    // 连接
    QLineEdit *m_corePath = nullptr;
    QSpinBox *m_socksPort = nullptr;
    QSpinBox *m_httpPort = nullptr;

    // 数据
    QComboBox *m_geoMode = nullptr;

    // 严格单列的列容器（宽度由 resizeEvent 夹到 min(720, 可用宽度)）。
    QWidget *m_column = nullptr;

    // 关于（只读展示）
    QLabel *m_appVersion = nullptr;    // XRAYA_VERSION
    QLabel *m_coreVersion = nullptr;   // `xray version` 第一行
    QLabel *m_projectPath = nullptr;   // Paths::dataDir()，可选中复制
    QProcess *m_versionProbe = nullptr;   // 探测内核版本的一次性进程
};
