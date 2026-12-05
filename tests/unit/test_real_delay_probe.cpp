
#include "RealDelayProbe.h"

#include "Paths.h"

#include "test_registry.h"

#include <QSignalSpy>
#include <QTemporaryDir>
#include <QtTest>

class RealDelayProbeTest : public QObject
{
    Q_OBJECT

private slots:
    void init();
    void cleanup();

    void statusCodesAreUsableWhenHttp();
    void missingCoreFailsWithoutFinished();
    void invalidUrlFailsWithoutFinished();

private:
    QTemporaryDir *m_root = nullptr;
};

void RealDelayProbeTest::init()
{
    m_root = new QTemporaryDir;
    QVERIFY(m_root->isValid());
    Paths::setOverrideRoot(m_root->path());
}

void RealDelayProbeTest::cleanup()
{
    Paths::setOverrideRoot(QString());
    delete m_root;
    m_root = nullptr;
}

void RealDelayProbeTest::statusCodesAreUsableWhenHttp()
{
    QVERIFY(RealDelayProbe::statusIsUsable(204));
    QVERIFY(RealDelayProbe::statusIsUsable(200));
    QVERIFY(RealDelayProbe::statusIsUsable(403));
    QVERIFY(!RealDelayProbe::statusIsUsable(0));
    QVERIFY(!RealDelayProbe::statusIsUsable(99));
    QVERIFY(!RealDelayProbe::statusIsUsable(600));
}

void RealDelayProbeTest::missingCoreFailsWithoutFinished()
{
    RealDelayProbe probe;
    QSignalSpy failed(&probe, &RealDelayProbe::failed);
    QSignalSpy finished(&probe, &RealDelayProbe::finished);

    Profile profile;
    profile.server = QStringLiteral("example.com");
    profile.port = 443;
    probe.probe(QStringLiteral("/nonexistent/xray"), profile,
                QStringLiteral("https://www.gstatic.com/generate_204"), 3000);

    QCOMPARE(failed.count(), 1);
    QCOMPARE(finished.count(), 0);
    QVERIFY(failed.first().first().toString().contains(QStringLiteral("内核")));
}

void RealDelayProbeTest::invalidUrlFailsWithoutFinished()
{
    RealDelayProbe probe;
    QSignalSpy failed(&probe, &RealDelayProbe::failed);
    QSignalSpy finished(&probe, &RealDelayProbe::finished);

    Profile profile;
    profile.server = QStringLiteral("example.com");
    profile.port = 443;
    probe.probe(QStringLiteral("/bin/true"), profile, QStringLiteral("ftp://example.com"), 3000);

    QCOMPARE(failed.count(), 1);
    QCOMPARE(finished.count(), 0);
    QVERIFY(failed.first().first().toString().contains(QStringLiteral("URL")));
}

XRAYA_REGISTER_TEST(RealDelayProbeTest)
#include "test_real_delay_probe.moc"
