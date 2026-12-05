
#include "Autostart.h"
#include "Paths.h"
#include "SystemProxy.h"

#include "test_registry.h"

#include <QDir>
#include <QFile>
#include <QJsonObject>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QtTest>

class SystemProxyTest : public QObject
{
    Q_OBJECT

private slots:
    void init();
    void cleanup();

    void detectDesktopPrefersKde();
    void detectDesktopFallsBackToTools();
    void detectDesktopUnknown();
    void normalizeBypassDefaults();
    void ignoreHostsIsGVariantArray();
    void gnomeModeParsesQuotedOutput();

    void gnomeEnableWritesAllEndpoints();
    void gnomeEnableAndDisableRestoresNone();
    void gnomeDisableRestoresPreviousManualValues();
    void kdeEnableAndDisableUseProxyType();
    void unknownDesktopFailsWithFallbackHint();
    void cleanupResidualDisablesLeftoverState();

    void autostartEntryQuotesExecPath();
    void autostartFileRoundTrip();

private:
    QTemporaryDir *m_root = nullptr;
};

void SystemProxyTest::init()
{
    m_root = new QTemporaryDir;
    QVERIFY(m_root->isValid());
    Paths::setOverrideRoot(m_root->path());
}

void SystemProxyTest::cleanup()
{
    Paths::setOverrideRoot(QString());
    delete m_root;
    m_root = nullptr;
}

void SystemProxyTest::detectDesktopPrefersKde()
{
    using D = SystemProxy::Desktop;
    QCOMPARE(SystemProxy::detectDesktopFromEnv(QStringLiteral("KDE"), QStringLiteral("plasma"),
                                               true, true, true),
             D::Kde);
    QCOMPARE(SystemProxy::detectDesktopFromEnv(QStringLiteral("ubuntu:GNOME"), QString(),
                                               true, true, false),
             D::Gnome);
    QCOMPARE(SystemProxy::detectDesktopFromEnv(QStringLiteral("GNOME"), QString(), true, false,
                                               false),
             D::Gnome);
}

void SystemProxyTest::detectDesktopFallsBackToTools()
{
    using D = SystemProxy::Desktop;
    QCOMPARE(SystemProxy::detectDesktopFromEnv(QString(), QString(), false, true, false), D::Kde);
    QCOMPARE(SystemProxy::detectDesktopFromEnv(QString(), QString(), true, false, false), D::Gnome);
}

void SystemProxyTest::detectDesktopUnknown()
{
    QCOMPARE(SystemProxy::detectDesktopFromEnv(QStringLiteral("sway"), QString(), false, false,
                                               false),
             SystemProxy::Desktop::Unknown);
}

void SystemProxyTest::normalizeBypassDefaults()
{
    const QStringList defaults = SystemProxy::normalizeBypass(QString());
    QVERIFY(defaults.contains(QStringLiteral("localhost")));
    QVERIFY(defaults.contains(QStringLiteral("127.0.0.0/8")));
    QVERIFY(defaults.contains(QStringLiteral("::1")));

    const QStringList parsed =
        SystemProxy::normalizeBypass(QStringLiteral("localhost, 10.0.0.0/8;foo.local foo.local"));
    QCOMPARE(parsed.size(), 3);
    QCOMPARE(parsed.at(0), QStringLiteral("localhost"));
    QCOMPARE(parsed.at(1), QStringLiteral("10.0.0.0/8"));
    QCOMPARE(parsed.at(2), QStringLiteral("foo.local"));
}

void SystemProxyTest::ignoreHostsIsGVariantArray()
{
    const QString value = SystemProxy::gnomeIgnoreHostsValue(QStringLiteral("localhost,::1"));
    QCOMPARE(value, QStringLiteral("['localhost', '::1']"));
}

void SystemProxyTest::gnomeModeParsesQuotedOutput()
{
    QCOMPARE(SystemProxy::gnomeModeFromOutput(QStringLiteral("'none'\n")),
             QStringLiteral("none"));
    QCOMPARE(SystemProxy::gnomeModeFromOutput(QStringLiteral("'manual'")),
             QStringLiteral("manual"));
    QCOMPARE(SystemProxy::gnomeModeFromOutput(QStringLiteral("'auto'")), QStringLiteral("auto"));
    QCOMPARE(SystemProxy::gnomeModeFromOutput(QStringLiteral("bogus")), QStringLiteral("none"));
}

void SystemProxyTest::gnomeEnableWritesAllEndpoints()
{
    int http = 0;
    int socks = 0;
    const QList<QStringList> commands =
        SystemProxy::gnomeEnableCommands(10809, 10808, QStringLiteral("localhost"));
    QStringList flat;
    for (const QStringList &command : commands)
        flat << command;
    QVERIFY(flat.contains(QStringLiteral("manual")));
    QVERIFY(flat.contains(QStringLiteral("org.gnome.system.proxy.http")));
    QVERIFY(flat.contains(QStringLiteral("org.gnome.system.proxy.https")));
    QVERIFY(flat.contains(QStringLiteral("org.gnome.system.proxy.socks")));
    for (const QStringList &command : commands) {
        if (command.size() >= 5 && command.at(2) == QStringLiteral("org.gnome.system.proxy.http")
            && command.at(3) == QStringLiteral("port"))
            http = command.at(4).toInt();
        if (command.size() >= 5 && command.at(2) == QStringLiteral("org.gnome.system.proxy.socks")
            && command.at(3) == QStringLiteral("port"))
            socks = command.at(4).toInt();
    }
    QCOMPARE(http, 10809);
    QCOMPARE(socks, 10808);
}

void SystemProxyTest::gnomeEnableAndDisableRestoresNone()
{
    QStringList calls;
    auto runner = [&calls](const QStringList &argv, QString *out, QString *) {
        calls << argv.join(QLatin1Char(' '));
        if (argv.size() >= 2 && argv.at(1) == QStringLiteral("get")) {
            if (argv.last() == QStringLiteral("mode"))
                *out = QStringLiteral("'none'");
            else if (argv.last() == QStringLiteral("port"))
                *out = QStringLiteral("0");
            else if (argv.last() == QStringLiteral("ignore-hosts"))
                *out = QStringLiteral("[]");
            else
                *out = QStringLiteral("''");
        }
        return true;
    };

    SystemProxy proxy;
    proxy.setDesktopForTesting(SystemProxy::Desktop::Gnome);
    proxy.setRunnerForTesting(runner);
    QSignalSpy spy(&proxy, &SystemProxy::activeChanged);

    QString error;
    QVERIFY2(proxy.enable(10809, 10808, QStringLiteral("localhost,10.0.0.0/8"), &error),
             qPrintable(error));
    QVERIFY(proxy.active());
    QCOMPARE(spy.count(), 1);
    QVERIFY(QFile::exists(SystemProxy::stateFilePath()));
    QVERIFY(calls.contains(QStringLiteral(
        "gsettings set org.gnome.system.proxy mode manual")));

    calls.clear();
    QVERIFY2(proxy.disable(&error), qPrintable(error));
    QVERIFY(!proxy.active());
    QVERIFY(!QFile::exists(SystemProxy::stateFilePath()));
    QCOMPARE(spy.count(), 2);
    QVERIFY(calls.contains(QStringLiteral(
        "gsettings set org.gnome.system.proxy mode 'none'")));
}

void SystemProxyTest::gnomeDisableRestoresPreviousManualValues()
{
    QStringList calls;
    auto runner = [&calls](const QStringList &argv, QString *out, QString *) {
        calls << argv.join(QLatin1Char(' '));
        if (argv.size() >= 2 && argv.at(1) == QStringLiteral("get")) {
            if (argv.last() == QStringLiteral("mode"))
                *out = QStringLiteral("'manual'");
            else if (argv.last() == QStringLiteral("host"))
                *out = QStringLiteral("'proxy.corp'");
            else if (argv.last() == QStringLiteral("port"))
                *out = QStringLiteral("3128");
            else if (argv.last() == QStringLiteral("ignore-hosts"))
                *out = QStringLiteral("['corp.local']");
            else
                *out = QStringLiteral("''");
        }
        return true;
    };

    SystemProxy proxy;
    proxy.setDesktopForTesting(SystemProxy::Desktop::Gnome);
    proxy.setRunnerForTesting(runner);

    QString error;
    QVERIFY2(proxy.enable(10809, 10808, QStringLiteral("localhost"), &error), qPrintable(error));
    calls.clear();
    QVERIFY2(proxy.disable(&error), qPrintable(error));

    QVERIFY(calls.contains(QStringLiteral(
        "gsettings set org.gnome.system.proxy.http host 'proxy.corp'")));
    QVERIFY(calls.contains(QStringLiteral(
        "gsettings set org.gnome.system.proxy.http port 3128")));
    QVERIFY(calls.contains(QStringLiteral(
        "gsettings set org.gnome.system.proxy mode 'manual'")));
}

void SystemProxyTest::kdeEnableAndDisableUseProxyType()
{
    QStringList calls;
    auto runner = [&calls](const QStringList &argv, QString *out, QString *) {
        calls << argv.join(QLatin1Char(' '));
        if (argv.contains(QStringLiteral("ProxyType")))
            *out = QStringLiteral("0");
        return true;
    };

    SystemProxy proxy;
    proxy.setDesktopForTesting(SystemProxy::Desktop::Kde, QStringLiteral("kwriteconfig6"));
    proxy.setRunnerForTesting(runner);

    QString error;
    QVERIFY2(proxy.enable(10809, 10808, QStringLiteral("localhost"), &error), qPrintable(error));
    QVERIFY(calls.contains(QStringLiteral(
        "kwriteconfig6 --file kioslaverc --group Proxy Settings --key ProxyType 1")));
    QVERIFY(calls.contains(QStringLiteral(
        "kwriteconfig6 --file kioslaverc --group Proxy Settings --key httpProxy http://127.0.0.1 10809")));

    calls.clear();
    QVERIFY2(proxy.disable(&error), qPrintable(error));
    QVERIFY(calls.contains(QStringLiteral(
        "kwriteconfig6 --file kioslaverc --group Proxy Settings --key ProxyType 0")));
    QVERIFY(!proxy.active());
}

void SystemProxyTest::unknownDesktopFailsWithFallbackHint()
{
    SystemProxy proxy;
    proxy.setDesktopForTesting(SystemProxy::Desktop::Unknown);
    proxy.setRunnerForTesting([](const QStringList &, QString *, QString *) { return true; });

    QString error;
    QVERIFY(!proxy.enable(10809, 10808, QString(), &error));
    QVERIFY(error.contains(QStringLiteral("手动")));
    QVERIFY(error.contains(QStringLiteral("127.0.0.1:10809")));
}

void SystemProxyTest::cleanupResidualDisablesLeftoverState()
{
    auto runner = [](const QStringList &argv, QString *out, QString *) {
        if (argv.size() >= 2 && argv.at(1) == QStringLiteral("get")) {
            if (argv.last() == QStringLiteral("mode"))
                *out = QStringLiteral("'none'");
            else
                *out = QStringLiteral("''");
        }
        return true;
    };

    {
        SystemProxy proxy;
        proxy.setDesktopForTesting(SystemProxy::Desktop::Gnome);
        proxy.setRunnerForTesting(runner);
        QString error;
        QVERIFY2(proxy.enable(10809, 10808, QString(), &error), qPrintable(error));
        QVERIFY(QFile::exists(SystemProxy::stateFilePath()));
    }

    SystemProxy fresh;
    fresh.setDesktopForTesting(SystemProxy::Desktop::Gnome);
    fresh.setRunnerForTesting(runner);
    QString error;
    QCOMPARE(SystemProxy::cleanupResidual(&fresh, &error), true);
    QVERIFY(!fresh.active());
    QVERIFY(!QFile::exists(SystemProxy::stateFilePath()));
}

void SystemProxyTest::autostartEntryQuotesExecPath()
{
    const QString entry = Autostart::desktopEntryFor(QStringLiteral("/opt/my apps/xraya"));
    QVERIFY(entry.contains(QStringLiteral("Exec=\"/opt/my apps/xraya\"")));
    QVERIFY(entry.contains(QStringLiteral("X-GNOME-Autostart-enabled=true")));
    QVERIFY(entry.contains(QStringLiteral("Type=Application")));
}

void SystemProxyTest::autostartFileRoundTrip()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    QString error;

    QVERIFY(!Autostart::isEnabledIn(dir.path()));
    QVERIFY2(Autostart::setEnabledIn(dir.path(), true, QStringLiteral("/usr/bin/xraya"), &error),
             qPrintable(error));
    QVERIFY(Autostart::isEnabledIn(dir.path()));

    QFile file(Autostart::desktopEntryPathIn(dir.path()));
    QVERIFY(file.open(QIODevice::ReadOnly));
    const QString content = QString::fromUtf8(file.readAll());
    QVERIFY(content.contains(QStringLiteral("Exec=/usr/bin/xraya")));

    QVERIFY2(Autostart::setEnabledIn(dir.path(), false, QString(), &error), qPrintable(error));
    QVERIFY(!Autostart::isEnabledIn(dir.path()));
}

XRAYA_REGISTER_TEST(SystemProxyTest)
#include "test_system_proxy.moc"
