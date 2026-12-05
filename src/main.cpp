#include <QApplication>
#include <QIcon>

#include "MainWindow.h"
#include "Theme.h"

int main(int argc, char *argv[])
{
    QApplication app(argc, argv);

    QApplication::setApplicationName(QStringLiteral("Xraya"));
    QApplication::setApplicationVersion(QStringLiteral(XRAYA_VERSION));

    QApplication::setWindowIcon(QIcon(QStringLiteral(":/icons/xraya.svg")));

    Theme::apply(app);

    MainWindow window;
    window.show();

    return app.exec();
}
