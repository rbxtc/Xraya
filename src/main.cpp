#include <QApplication>
#include <QIcon>

#include "MainWindow.h"
#include "Theme.h"

int main(int argc, char *argv[])
{
    QApplication app(argc, argv);

    // 只设 applicationName，**不设** organizationName —— 这是 CONTRACT §9.1 的硬约束：
    //   AppDataLocation 在 Linux = ~/.local/share/<appName>
    //   一旦设了 organizationName，会变成 ~/.local/share/<org>/<appName>，
    //   Paths::dataDir() 算出来的路径就和契约对不上，已有的用户数据目录也会"消失"。
    //   （T01 验收里有一条是 `grep -c 'setOrganizationName' src/main.cpp == 0`。）
    QApplication::setApplicationName(QStringLiteral("Xraya"));
    QApplication::setApplicationVersion(QStringLiteral(XRAYA_VERSION));

    // 应用图标（窗口图标 / 任务栏图标 / Alt-Tab 切换器）。
    //
    // 为什么必须显式设：Qt 在 Linux 上**不会**自动从资源里找图标 ——
    // 不设这一行，窗口标题栏与任务栏显示的是 Qt 的通用占位图标。
    // 这条此前一直是缺失的（全库 grep setWindowIcon = 0 处）。
    //
    // 图标本体是 resources/icons/xraya.svg（品牌图标，不随主题/强调色变化）。
    // 它由 CMakeLists 的 xraya_attach_ui_resources() 以 GLOB 自动挂到
    // `:/icons/` 前缀下，所以这里不需要改构建脚本。
    //
    // 用 setWindowIcon 而不是逐窗口 setIconSize：QApplication 级设置会作用于
    // 之后创建的所有顶层窗口（含 QMessageBox / QFileDialog 这类临时窗口），
    // 逐个窗口设必然漏掉系统弹窗。
    QApplication::setWindowIcon(QIcon(QStringLiteral(":/icons/xraya.svg")));

    // 必须在创建任何控件之前调用，否则已存在的控件收不到主题更新。
    Theme::apply(app);

    MainWindow window;
    window.show();

    return app.exec();
}
