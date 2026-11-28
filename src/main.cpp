#include <QApplication>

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

    // 必须在创建任何控件之前调用，否则已存在的控件收不到主题更新。
    Theme::apply(app);

    MainWindow window;
    window.show();

    return app.exec();
}
