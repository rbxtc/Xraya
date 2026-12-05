
#include "CoreLocator.h"

#include "test_registry.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QSet>
#include <QTemporaryDir>
#include <QtTest>

namespace {

bool makeFakeCore(const QString &path, bool executable)
{
    QDir().mkpath(QFileInfo(path).absolutePath());

    QFile file(path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate))
        return false;
    file.write("#!/bin/sh\nexit 0\n");
    file.close();

    QFileDevice::Permissions perms = QFileDevice::ReadOwner | QFileDevice::WriteOwner
                                   | QFileDevice::ReadGroup | QFileDevice::ReadOther;
    if (executable) {
        perms |= QFileDevice::ExeOwner | QFileDevice::ExeGroup | QFileDevice::ExeOther;
    }
    return QFile::setPermissions(path, perms);
}

} // namespace

class CoreLocatorTest : public QObject
{
    Q_OBJECT

private slots:
    void defaultExecutableNameMatchesPlatform();
    void candidateOrderIsStrict();
    void locateFollowsCandidatePriority();
    void nonExecutableFileIsSkipped();
    void candidatesAreDeduplicated();
    void windowsExecutableNameProducesMatchingPaths();
    void allMissingYieldsNoPath();
};

void CoreLocatorTest::defaultExecutableNameMatchesPlatform()
{
#ifdef Q_OS_WIN
    QCOMPARE(CoreLocator::defaultExecutableName(), QStringLiteral("xray.exe"));
#else
    QCOMPARE(CoreLocator::defaultExecutableName(), QStringLiteral("xray"));
#endif
}

void CoreLocatorTest::candidateOrderIsStrict()
{
    QTemporaryDir tmp;
    QVERIFY(tmp.isValid());
    const QString appDir = tmp.path();

    const QString explicitPath = QDir(appDir).filePath(QStringLiteral("explicit-xray"));
    const QString legacyPath = QDir(appDir).filePath(QStringLiteral("legacy-xray"));

    const QStringList candidates =
        CoreLocator::candidatePaths(explicitPath, legacyPath, appDir, QStringLiteral("xray"));

    QVERIFY(candidates.size() >= 4);
    QCOMPARE(candidates.at(0), explicitPath);
    QCOMPARE(candidates.at(1), legacyPath);
    QCOMPARE(candidates.at(2), QDir(appDir).filePath(QStringLiteral("bin/xray")));
    QCOMPARE(candidates.at(3), QDir(appDir).filePath(QStringLiteral("xray")));

#ifndef Q_OS_WIN
    QCOMPARE(candidates.last(), QStringLiteral("/usr/bin/xray"));
#endif
}

void CoreLocatorTest::locateFollowsCandidatePriority()
{
    QTemporaryDir tmp;
    QVERIFY(tmp.isValid());
    const QString appDir = tmp.path();

    const QString explicitPath = QDir(appDir).filePath(QStringLiteral("explicit-xray"));
    const QString legacyPath = QDir(appDir).filePath(QStringLiteral("legacy-xray"));
    const QString binPath = QDir(appDir).filePath(QStringLiteral("bin/xray"));
    const QString dirPath = QDir(appDir).filePath(QStringLiteral("xray"));

    QVERIFY(makeFakeCore(explicitPath, true));
    QVERIFY(makeFakeCore(legacyPath, true));
    QVERIFY(makeFakeCore(binPath, true));
    QVERIFY(makeFakeCore(dirPath, true));

    CoreLocator::Result result = CoreLocator::locate(explicitPath, legacyPath, appDir,
                                                     QStringLiteral("xray"));
    QVERIFY(result.found);
    QCOMPARE(result.path, explicitPath);
    QCOMPARE(result.source, QStringLiteral("settings"));

    QVERIFY(QFile::remove(explicitPath));
    result = CoreLocator::locate(explicitPath, legacyPath, appDir, QStringLiteral("xray"));
    QCOMPARE(result.path, legacyPath);
    QCOMPARE(result.source, QStringLiteral("qsettings"));

    QVERIFY(QFile::remove(legacyPath));
    result = CoreLocator::locate(explicitPath, legacyPath, appDir, QStringLiteral("xray"));
    QCOMPARE(result.path, binPath);
    QCOMPARE(result.source, QStringLiteral("app-bin"));

    QVERIFY(QFile::remove(binPath));
    result = CoreLocator::locate(explicitPath, legacyPath, appDir, QStringLiteral("xray"));
    QCOMPARE(result.path, dirPath);
    QCOMPARE(result.source, QStringLiteral("app-dir"));
}

void CoreLocatorTest::nonExecutableFileIsSkipped()
{
    QTemporaryDir tmp;
    QVERIFY(tmp.isValid());
    const QString appDir = tmp.path();

    const QString explicitPath = QDir(appDir).filePath(QStringLiteral("explicit-xray"));
    const QString binPath = QDir(appDir).filePath(QStringLiteral("bin/xray"));

    QVERIFY(makeFakeCore(explicitPath, false));
    QVERIFY(makeFakeCore(binPath, true));

    const CoreLocator::Result result =
        CoreLocator::locate(explicitPath, QString(), appDir, QStringLiteral("xray"));

    QVERIFY(result.found);
    QCOMPARE(result.path, binPath);
    QCOMPARE(result.source, QStringLiteral("app-bin"));
    QVERIFY(result.candidates.contains(explicitPath));
}

void CoreLocatorTest::candidatesAreDeduplicated()
{
    QTemporaryDir tmp;
    QVERIFY(tmp.isValid());
    const QString appDir = tmp.path();

    const QString shared = QDir(appDir).filePath(QStringLiteral("xray"));
    const QStringList candidates =
        CoreLocator::candidatePaths(shared, shared, appDir, QStringLiteral("xray"));

    QCOMPARE(candidates.count(shared), 1);

    QSet<QString> unique;
    for (const QString &path : candidates)
        unique.insert(path);
    QCOMPARE(unique.size(), candidates.size());

    const QStringList withBlanks =
        CoreLocator::candidatePaths(QString(), QStringLiteral("   "), appDir,
                                    QStringLiteral("xray"));
    QVERIFY(!withBlanks.contains(QString()));
    QVERIFY(!withBlanks.contains(QStringLiteral("   ")));
    QCOMPARE(withBlanks.at(0), QDir(appDir).filePath(QStringLiteral("bin/xray")));
}

void CoreLocatorTest::windowsExecutableNameProducesMatchingPaths()
{
    QTemporaryDir tmp;
    QVERIFY(tmp.isValid());
    const QString appDir = tmp.path();

    const QStringList candidates = CoreLocator::candidatePaths(
        QStringLiteral("C:/tools/xray.exe"), QString(), appDir, QStringLiteral("xray.exe"));

    QVERIFY(candidates.contains(QDir(appDir).filePath(QStringLiteral("bin/xray.exe"))));
    QVERIFY(candidates.contains(QDir(appDir).filePath(QStringLiteral("xray.exe"))));
    QVERIFY(!candidates.contains(QDir(appDir).filePath(QStringLiteral("bin/xray"))));
    QVERIFY(!candidates.contains(QDir(appDir).filePath(QStringLiteral("xray"))));
}

void CoreLocatorTest::allMissingYieldsNoPath()
{
    QTemporaryDir tmp;
    QVERIFY(tmp.isValid());
    const QString appDir = tmp.path();

    const CoreLocator::Result result = CoreLocator::locate(QString(), QString(), appDir);

    QVERIFY(!result.candidates.isEmpty());
    QVERIFY(result.candidates.contains(QDir(appDir).filePath(QStringLiteral("bin/xray"))));
    QVERIFY(result.candidates.contains(QDir(appDir).filePath(QStringLiteral("xray"))));

    if (QFileInfo::exists(QStringLiteral("/usr/bin/xray"))) {
        QVERIFY(result.found);
        QCOMPARE(result.path, QStringLiteral("/usr/bin/xray"));
        QCOMPARE(result.source, QStringLiteral("system"));
    } else {
        QVERIFY(!result.found);
        QVERIFY(result.path.isEmpty());
        QVERIFY(result.source.isEmpty());
    }
}

XRAYA_REGISTER_TEST(CoreLocatorTest)

#include "test_core_locator.moc"
