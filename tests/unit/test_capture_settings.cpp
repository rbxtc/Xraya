
#include "ConfigBuilder.h"
#include "Paths.h"
#include "Settings.h"
#include "support/CaptureMode.h"

#include "test_registry.h"

#include <QtTest>

#include <QByteArray>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonValue>
#include <QList>
#include <QString>
#include <QTemporaryDir>

class CaptureSettingsTest : public QObject
{
    Q_OBJECT

private slots:
    void init()
    {
        m_dir = new QTemporaryDir;
        QVERIFY(m_dir->isValid());
        Paths::setOverrideRoot(m_dir->path());
        Settings::instance().resetToDefaults();
    }

    void cleanup()
    {
        Settings::instance().resetToDefaults();
        Paths::setOverrideRoot(QString());
        delete m_dir;
        m_dir = nullptr;
    }

    void legacySystemProxyAutoMigrates()
    {
        QJsonObject legacy;
        legacy.insert(QStringLiteral("systemProxyAuto"), true);
        QVERIFY2(writeSettingsJson(legacy), "写入旧 settings.json 失败");
        QVERIFY(Settings::instance().load());
        QCOMPARE(Settings::instance().captureMode(), Settings::kCaptureModeSystemProxy);
        QCOMPARE(Settings::instance().capturePort(), 0);
        QCOMPARE(Settings::instance().systemProxyAuto(), true);

        legacy.insert(QStringLiteral("systemProxyAuto"), false);
        QVERIFY2(writeSettingsJson(legacy), "写入旧 settings.json 失败");
        QVERIFY(Settings::instance().load());
        QCOMPARE(Settings::instance().captureMode(), Settings::kCaptureModeLocalOnly);
        QCOMPARE(Settings::instance().capturePort(), 0);
        QCOMPARE(Settings::instance().systemProxyAuto(), false);

        legacy.insert(QStringLiteral("systemProxyAuto"), QStringLiteral("true"));
        QVERIFY2(writeSettingsJson(legacy), "写入旧 settings.json 失败");
        QVERIFY(Settings::instance().load());
        QCOMPARE(Settings::instance().captureMode(), Settings::kCaptureModeLocalOnly);
    }

    void legacyHeuristicGeoModeMigratesToOffline()
    {
        QJsonObject legacy;
        legacy.insert(QStringLiteral("geoMode"), QStringLiteral("heuristic"));
        QVERIFY2(writeSettingsJson(legacy), "写入旧 settings.json 失败");
        QVERIFY(Settings::instance().load());
        QCOMPARE(Settings::instance().geoMode(), Settings::GeoMode::Offline);
        QCOMPARE(Settings::geoModeFromKey(QStringLiteral("heuristic")),
                 Settings::GeoMode::Offline);
        QCOMPARE(Settings::geoModeToKey(Settings::GeoMode::Offline),
                 QStringLiteral("offline"));
        QCOMPARE(Settings::geoModeToKey(Settings::GeoMode::Online),
                 QStringLiteral("online"));
    }

    void captureModeTakesPriorityAndInvalidFallsBack()
    {
        struct ModeCase {
            QJsonValue captureMode;
            QJsonValue legacyAuto;
            bool hasLegacy;
            int expected;
        };
        const QList<ModeCase> cases = {
            { QJsonValue(3), QJsonValue(true), true, 3 },
            { QJsonValue(0), QJsonValue(true), true, 0 },
            { QJsonValue(4), QJsonValue(false), true, 4 },
            { QJsonValue(1), QJsonValue(false), true, 1 },
            { QJsonValue(2), QJsonValue(true), true, 2 },
            { QJsonValue(5), QJsonValue(true), true, 1 },
            { QJsonValue(-1), QJsonValue(true), true, 1 },
            { QJsonValue(5), QJsonValue(false), true, 0 },
            { QJsonValue(-1), QJsonValue(false), true, 0 },
            { QJsonValue(QStringLiteral("3")), QJsonValue(true), true, 1 },
            { QJsonValue(2.5), QJsonValue(true), true, 1 },
            { QJsonValue(true), QJsonValue(false), true, 0 },
            { QJsonValue(), QJsonValue(true), true, 1 },
        };
        for (const ModeCase &entry : cases) {
            QJsonObject json;
            json.insert(QStringLiteral("captureMode"), entry.captureMode);
            if (entry.hasLegacy)
                json.insert(QStringLiteral("systemProxyAuto"), entry.legacyAuto);
            QVERIFY2(writeSettingsJson(json), "写入迁移测试 settings.json 失败");
            QVERIFY(Settings::instance().load());
            QCOMPARE(Settings::instance().captureMode(), entry.expected);
        }

        QJsonObject noLegacy;
        noLegacy.insert(QStringLiteral("captureMode"), 9);
        QVERIFY(writeSettingsJson(noLegacy));
        QVERIFY(Settings::instance().load());
        QCOMPARE(Settings::instance().captureMode(), Settings::kCaptureModeLocalOnly);
    }

    void capturePortConflictsAndRangeFallbackToAuto()
    {
        struct PortCase {
            QJsonValue capturePort;
            int extraSocks;
            int expected;
        };
        const QList<PortCase> cases = {
            { QJsonValue(0), 0, 0 },
            { QJsonValue(-2), 0, 0 },
            { QJsonValue(70000), 0, 0 },
            { QJsonValue(2.5), 0, 0 },
            { QJsonValue(QStringLiteral("10810")), 0, 0 },
            { QJsonValue(10808), 0, 0 },   // default socks port
            { QJsonValue(10809), 0, 0 },   // default http port
            { QJsonValue(10085), 0, 0 },   // default api port
            { QJsonValue(25000), 0, 25000 },
            { QJsonValue(21000), 21000, 0 },
            { QJsonValue(21001), 21000, 21001 },
        };
        for (const PortCase &entry : cases) {
            QJsonObject json;
            json.insert(QStringLiteral("capturePort"), entry.capturePort);
            if (entry.extraSocks != 0)
                json.insert(QStringLiteral("socksPort"), entry.extraSocks);
            QVERIFY2(writeSettingsJson(json), "写入端口迁移测试 settings.json 失败");
            QVERIFY(Settings::instance().load());
            QCOMPARE(Settings::instance().capturePort(), entry.expected);
        }
    }

    void toJsonWritesMirrorAndSetSystemProxyAutoKeepsPort()
    {
        Settings &s = Settings::instance();
        QVERIFY(s.setCapturePort(24680));
        QCOMPARE(s.capturePort(), 24680);

        s.setCaptureMode(1);
        QJsonObject json = s.toJson();
        QCOMPARE(json.value(QStringLiteral("captureMode")).toInt(), 1);
        QVERIFY(json.value(QStringLiteral("systemProxyAuto")).isBool());
        QCOMPARE(json.value(QStringLiteral("systemProxyAuto")).toBool(), true);
        QCOMPARE(json.value(QStringLiteral("capturePort")).toInt(), 24680);
        QCOMPARE(s.systemProxyAuto(), true);

        for (const int mode : { 0, 2, 3, 4 }) {
            s.setCaptureMode(mode);
            json = s.toJson();
            QCOMPARE(json.value(QStringLiteral("captureMode")).toInt(), mode);
            QVERIFY(json.value(QStringLiteral("systemProxyAuto")).isBool());
            QCOMPARE(json.value(QStringLiteral("systemProxyAuto")).toBool(), false);
        }

        s.setCaptureMode(3);
        s.setSystemProxyAuto(true);
        QCOMPARE(s.captureMode(), 1);
        QCOMPARE(s.capturePort(), 24680);
        QVERIFY(s.systemProxyAuto());

        s.setSystemProxyAuto(false);
        QCOMPARE(s.captureMode(), 0);
        QCOMPARE(s.capturePort(), 24680);
        QVERIFY(!s.systemProxyAuto());

        s.setCaptureMode(4);
        s.setSystemProxyAuto(true);
        QCOMPARE(s.captureMode(), 1);
        QCOMPARE(s.capturePort(), 24680);

        // Setter bounds: out-of-range values clamp to 0..4.
        s.setCaptureMode(99);
        QCOMPARE(s.captureMode(), 4);
        s.setCaptureMode(-7);
        QCOMPARE(s.captureMode(), 0);
    }

    void setCapturePortRejectsInvalidAndKeepsOldValue()
    {
        Settings &s = Settings::instance();
        QVERIFY(s.setCapturePort(24680));
        for (const int bad : { 10808, 10809, 10085, -1, 65536 }) {
            QVERIFY2(!s.setCapturePort(bad),
                     qPrintable(QStringLiteral("非法/冲突端口 %1 不应写入").arg(bad)));
            QCOMPARE(s.capturePort(), 24680);
            QVERIFY(!s.isCapturePortValid(bad));
        }
        QVERIFY(s.isCapturePortValid(0));
        QVERIFY(s.isCapturePortValid(24680));
        QVERIFY(s.capturePortConflict(10808).contains(QStringLiteral("冲突")));
        QVERIFY(s.capturePortConflict(10809).contains(QStringLiteral("冲突")));
        QVERIFY(s.capturePortConflict(10085).contains(QStringLiteral("冲突")));
        QVERIFY(!s.capturePortConflict(70000).isEmpty());
        QVERIFY(s.capturePortConflict(24680).isEmpty());
        QVERIFY(s.capturePortConflict(0).isEmpty());

        QVERIFY(s.setCapturePort(0));
        QCOMPARE(s.capturePort(), 0);
        QVERIFY(s.setCapturePort(25999));
        QCOMPARE(s.capturePort(), 25999);
        s.setSocksPort(25999);
        QCOMPARE(s.capturePort(), 0);
        QVERIFY(s.capturePortConflict(25999).contains(QStringLiteral("冲突")));

        QVERIFY(s.setCapturePort(26000));
        s.setHttpPort(26000);
        QCOMPARE(s.capturePort(), 0);
        QVERIFY(s.setCapturePort(26001));
        s.setApiPort(26001);
        QCOMPARE(s.capturePort(), 0);
    }

    void resetToDefaultsClearsCaptureFields()
    {
        Settings &s = Settings::instance();
        s.setCaptureMode(4);
        QVERIFY(s.setCapturePort(24680));
        s.setRedirectRejectAllUdp(true);
        s.setSocksPort(21000);
        s.setHttpPort(21001);
        s.setApiPort(21002);

        s.resetToDefaults();
        QCOMPARE(s.captureMode(), 0);
        QCOMPARE(s.capturePort(), 0);
        QCOMPARE(s.redirectRejectAllUdp(), false);
        QCOMPARE(s.systemProxyAuto(), false);
        QCOMPARE(s.socksPort(), 10808);
        QCOMPARE(s.httpPort(), 10809);
        QCOMPARE(s.apiPort(), 10085);
        QCOMPARE(s.effectiveCapturePort(), 10810);
    }

    void effectiveCapturePortMatchesBuilderAndCaptureMode()
    {
        auto check = [](int socks, int http, int api, int explicitPort, int expected) {
            Settings &s = Settings::instance();
            s.resetToDefaults();
            s.setCapturePort(0);
            s.setSocksPort(socks);
            s.setHttpPort(http);
            s.setApiPort(api);
            if (explicitPort != 0)
                QVERIFY(s.setCapturePort(explicitPort));
            QCOMPARE(s.effectiveCapturePort(), expected);

            BuildOptions builderOptions;
            builderOptions.socksPort = socks;
            builderOptions.httpPort = http;
            builderOptions.apiPort = api;
            builderOptions.capturePort = explicitPort;
            QCOMPARE(ConfigBuilder::effectiveCapturePort(builderOptions), expected);

            CaptureMode::Options modeOptions;
            modeOptions.socksPort = socks;
            modeOptions.httpPort = http;
            modeOptions.apiPort = api;
            modeOptions.capturePort = explicitPort;
            QCOMPARE(CaptureMode::effectiveCapturePort(modeOptions), expected);
        };

        check(10808, 10809, 10085, 0, 10810);
        check(10808, 65535, 10085, 0, 1024);
        check(1024, 65535, 1025, 0, 1026);
        check(11001, 11000, 11002, 0, 11003);
        check(10808, 10809, 10085, 25000, 25000);
    }

    void loadFailurePreservesCurrentValues()
    {
        Settings &s = Settings::instance();
        s.resetToDefaults();
        s.setSocksPort(21000);
        s.setHttpPort(21001);
        s.setApiPort(21002);
        s.setCaptureMode(Settings::kCaptureModeTproxy);
        QVERIFY(s.setCapturePort(24680));
        s.setGeoMode(Settings::GeoMode::Online);
        s.setRoutingMode(2);
        s.setRealDelayTimeoutMs(12345);

        const QString path = Paths::settingsFile();
        QVERIFY(QDir().mkpath(QFileInfo(path).absolutePath()));
        {
            QFile file(path);
            QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Truncate));
            file.write("{ broken json");
            file.close();
        }

        QVERIFY(!s.load());
        QVERIFY(!s.lastError().isEmpty());
        QCOMPARE(s.socksPort(), 21000);
        QCOMPARE(s.httpPort(), 21001);
        QCOMPARE(s.apiPort(), 21002);
        QCOMPARE(s.captureMode(), Settings::kCaptureModeTproxy);
        QCOMPARE(s.capturePort(), 24680);
        QCOMPARE(s.geoMode(), Settings::GeoMode::Online);
        QCOMPARE(s.routingMode(), 2);
        QCOMPARE(s.realDelayTimeoutMs(), 12345);

        QJsonObject valid;
        valid.insert(QStringLiteral("socksPort"), 22000);
        QVERIFY(writeSettingsJson(valid));
        QVERIFY(s.load());
        QVERIFY(s.lastError().isEmpty());
        QCOMPARE(s.socksPort(), 22000);
        QCOMPARE(s.httpPort(), Settings::kDefaultHttpPort);
    }

private:
    bool writeSettingsJson(const QJsonObject &object)
    {
        const QString path = Paths::settingsFile();
        if (!QDir().mkpath(QFileInfo(path).absolutePath()))
            return false;
        QFile file(path);
        if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate))
            return false;
        const QByteArray data = QJsonDocument(object).toJson(QJsonDocument::Compact);
        return file.write(data) == data.size();
    }

    QTemporaryDir *m_dir = nullptr;
};

XRAYA_REGISTER_TEST(CaptureSettingsTest)

#include "test_capture_settings.moc"
