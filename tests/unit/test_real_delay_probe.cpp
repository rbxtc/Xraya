
#include "RealDelayProbe.h"

#include "Paths.h"
#include "Profile.h"

#include "test_registry.h"

#include <QCoreApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QProcessEnvironment>
#include <QSet>
#include <QSignalSpy>
#include <QStringList>
#include <QTemporaryDir>
#include <QThread>
#include <QtTest>

#include <cstdio>

#ifdef Q_OS_UNIX
#include <signal.h>
#include <sys/types.h>
#include <unistd.h>
#endif

namespace {

Profile loopbackProfile()
{
    Profile profile;
    profile.id = QStringLiteral("real-delay-test");
    profile.name = QStringLiteral("real-delay-test");
    profile.protocol = Protocol::Vless;
    profile.server = QStringLiteral("127.0.0.1");
    profile.port = 443;
    profile.credentialId = QStringLiteral("11111111-2222-3333-4444-555555555555");
    profile.transport = Transport::Xhttp;
    profile.security = Security::None;
    profile.xhttpMode = QStringLiteral("auto");
    profile.xhttpPath = QStringLiteral("/team");
    profile.supported = true;
    return profile;
}

QString writeExecutableScript(const QString &dirPath, const QString &fileName,
                              const QByteArray &contents)
{
    const QString path = QDir(dirPath).filePath(fileName);
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate))
        return {};
    if (file.write(contents) != contents.size())
        return {};
    file.close();
    if (!QFile::setPermissions(path, QFileDevice::ReadOwner | QFileDevice::WriteOwner
                                         | QFileDevice::ExeOwner)) {
        return {};
    }
    return path;
}

QStringList runtimeDelayConfigs()
{
    const QDir runtimeDir(Paths::runtimeDir());
    return runtimeDir.entryList({QStringLiteral("real-delay-*.json")}, QDir::Files);
}

QList<QPair<int, int>> readProbePortPairs(const QStringList &fileNames, QSet<int> *allPorts)
{
    QList<QPair<int, int>> pairs;
    const QDir runtimeDir(Paths::runtimeDir());
    for (const QString &fileName : fileNames) {
        QFile file(runtimeDir.filePath(fileName));
        if (!file.open(QIODevice::ReadOnly))
            return {};
        const QJsonObject config = QJsonDocument::fromJson(file.readAll()).object();
        int socksPort = 0;
        int httpPort = 0;
        for (const QJsonValue &entry :
             config.value(QStringLiteral("inbounds")).toArray()) {
            const QJsonObject inbound = entry.toObject();
            const QString protocol = inbound.value(QStringLiteral("protocol")).toString();
            if (protocol == QLatin1String("socks"))
                socksPort = inbound.value(QStringLiteral("port")).toInt();
            else if (protocol == QLatin1String("http"))
                httpPort = inbound.value(QStringLiteral("port")).toInt();
        }
        if (socksPort <= 0 || httpPort <= 0 || socksPort == httpPort)
            return {};
        pairs.append(qMakePair(socksPort, httpPort));
        if (allPorts != nullptr) {
            allPorts->insert(socksPort);
            allPorts->insert(httpPort);
        }
    }
    return pairs;
}

qint64 readPidFile(const QString &path)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        return -1;
    bool ok = false;
    const qint64 pid = file.readAll().trimmed().toLongLong(&ok);
    return ok ? pid : -1;
}

bool processRunning(qint64 pid)
{
#ifdef Q_OS_UNIX
    if (pid <= 0)
        return false;
    if (::kill(static_cast<pid_t>(pid), 0) != 0)
        return false;
#ifdef Q_OS_LINUX
    QFile statFile(QStringLiteral("/proc/%1/stat").arg(pid));
    if (statFile.open(QIODevice::ReadOnly)) {
        const QByteArray stat = statFile.readAll();
        const qsizetype closeParen = stat.lastIndexOf(')');
        if (closeParen >= 0 && closeParen + 2 < stat.size()
            && stat.at(closeParen + 2) == 'Z') {
            return false;
        }
    }
#endif
    return true;
#else
    Q_UNUSED(pid)
    return false;
#endif
}

} // namespace

class RealDelayProbeTest : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase();
    void init();
    void cleanup();

    void statusCodesAreUsableWhenHttp();
    void missingCoreFailsWithoutFinished();
    void invalidUrlFailsWithoutFinished();
    void failureIncludesBoundedCoreOutput();
    void concurrentProbesReserveDistinctPortsAndRelease();
    void abortAndDestructionStopCoreAndRemoveConfig();
    void abortDoesNotWaitForUnresponsiveCore();
    void highFrequencyAbortAndDestructionStress();
    void linuxParentDeathKillsCore();

private:
    QTemporaryDir *m_root = nullptr;
};

void RealDelayProbeTest::initTestCase()
{
#ifdef Q_OS_LINUX
    if (qEnvironmentVariableIntValue("XRAYA_REAL_DELAY_PDEATHSIG_HELPER") != 1)
        return;

    const QString root = qEnvironmentVariable("XRAYA_REAL_DELAY_TEST_ROOT");
    const QString corePath = qEnvironmentVariable("XRAYA_REAL_DELAY_CORE");
    Paths::setOverrideRoot(root);

    RealDelayProbe probe;
    QSignalSpy failedSpy(&probe, &RealDelayProbe::failed);
    QSignalSpy finishedSpy(&probe, &RealDelayProbe::finished);
    probe.probe(corePath, loopbackProfile(), QStringLiteral("http://127.0.0.1:9/"), 60000);

    QElapsedTimer timer;
    timer.start();
    while (timer.elapsed() < 30000) {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 25);
        if (failedSpy.count() > 0 || finishedSpy.count() > 0) {
            const QString detail = failedSpy.count() > 0
                                       ? failedSpy.first().first().toString()
                                       : QStringLiteral("finished unexpectedly");
            std::fprintf(stderr, "Parent-death helper probe ended early: %s\n",
                         qPrintable(detail));
            std::fflush(stderr);
            ::_exit(4);
        }
        QThread::msleep(20);
    }
    std::fprintf(stderr, "Parent-death helper timed out\n");
    std::fflush(stderr);
    ::_exit(5);
#endif
}

void RealDelayProbeTest::init()
{
    m_root = new QTemporaryDir;
    QVERIFY(m_root->isValid());
    Paths::setOverrideRoot(m_root->path());
    qunsetenv("XRAYA_FAKE_CORE_PID_FILE");
}

void RealDelayProbeTest::cleanup()
{
    qunsetenv("XRAYA_FAKE_CORE_PID_FILE");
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

void RealDelayProbeTest::failureIncludesBoundedCoreOutput()
{
    const QByteArray script =
        "#!/bin/sh\n"
        "printf 'CORE_START_MARKER\\n' >&2\n"
        "lineIndex=0\n"
        "while [ \"$lineIndex\" -lt 900 ]; do\n"
        "  printf 'core output line %04d 0123456789012345678901234567890123456789\\n' "
        "\"$lineIndex\" >&2\n"
        "  lineIndex=$((lineIndex + 1))\n"
        "done\n"
        "printf 'CORE_TAIL_MARKER\\n' >&2\n"
        "exit 7\n";
    const QString corePath =
        writeExecutableScript(m_root->path(), QStringLiteral("failing-core.sh"), script);
    QVERIFY(!corePath.isEmpty());

    RealDelayProbe probe;
    QSignalSpy failedSpy(&probe, &RealDelayProbe::failed);
    QSignalSpy finishedSpy(&probe, &RealDelayProbe::finished);
    probe.probe(corePath, loopbackProfile(), QStringLiteral("http://127.0.0.1:9/"), 4000);

    QTRY_COMPARE_WITH_TIMEOUT(failedSpy.count(), 1, 10000);
    QCOMPARE(finishedSpy.count(), 0);
    const QString reason = failedSpy.first().first().toString();
    QVERIFY2(reason.contains(QStringLiteral("CORE_TAIL_MARKER")), qPrintable(reason));
    QVERIFY2(!reason.contains(QStringLiteral("CORE_START_MARKER")), qPrintable(reason));
    QVERIFY2(reason.size() < 4096, qPrintable(QString::number(reason.size())));
    QVERIFY(runtimeDelayConfigs().isEmpty());
}

void RealDelayProbeTest::concurrentProbesReserveDistinctPortsAndRelease()
{
    const QString corePath =
        writeExecutableScript(m_root->path(), QStringLiteral("sleep-core.sh"),
                              QByteArrayLiteral("#!/bin/sh\nexec sleep 30\n"));
    QVERIFY(!corePath.isEmpty());

    const auto startProbes = [&](int count, QObject *owner) {
        QList<RealDelayProbe *> probes;
        probes.reserve(count);
        for (int index = 0; index < count; ++index) {
            auto *probe = new RealDelayProbe(owner);
            probe->probe(corePath, loopbackProfile(),
                         QStringLiteral("http://127.0.0.1:9/"), 60000);
            probes.append(probe);
        }
        return probes;
    };

    {
        QObject owner;
        const QList<RealDelayProbe *> probes = startProbes(8, &owner);
        QTRY_COMPARE_WITH_TIMEOUT(runtimeDelayConfigs().size(), 8, 10000);

        QSet<int> reservedPorts;
        const QList<QPair<int, int>> pairs =
            readProbePortPairs(runtimeDelayConfigs(), &reservedPorts);
        QCOMPARE(pairs.size(), 8);
        QCOMPARE(reservedPorts.size(), 16);

        for (RealDelayProbe *probe : probes)
            probe->abort();
        QCOMPARE(runtimeDelayConfigs().size(), 0);
    }

    {
        QObject owner;
        const QList<RealDelayProbe *> probes = startProbes(16, &owner);
        QTRY_COMPARE_WITH_TIMEOUT(runtimeDelayConfigs().size(), 16, 12000);

        QSet<int> reservedPorts;
        const QList<QPair<int, int>> pairs =
            readProbePortPairs(runtimeDelayConfigs(), &reservedPorts);
        QCOMPARE(pairs.size(), 16);
        QCOMPARE(reservedPorts.size(), 32);

        for (RealDelayProbe *probe : probes)
            probe->abort();
        QCOMPARE(runtimeDelayConfigs().size(), 0);
    }
}

void RealDelayProbeTest::abortAndDestructionStopCoreAndRemoveConfig()
{
    const QByteArray script =
        "#!/bin/sh\n"
        "if [ -n \"$XRAYA_FAKE_CORE_PID_FILE\" ]; then\n"
        "  printf '%s\\n' \"$$\" > \"$XRAYA_FAKE_CORE_PID_FILE\"\n"
        "fi\n"
        "exec sleep 30\n";
    const QString corePath =
        writeExecutableScript(m_root->path(), QStringLiteral("pid-core.sh"), script);
    QVERIFY(!corePath.isEmpty());

    const QString pidFile = m_root->filePath(QStringLiteral("core.pid"));
    qputenv("XRAYA_FAKE_CORE_PID_FILE", pidFile.toLocal8Bit());

    const auto waitForPid = [&](int timeoutMs) {
        QElapsedTimer timer;
        timer.start();
        while (timer.elapsed() < timeoutMs) {
            const qint64 pid = readPidFile(pidFile);
            if (pid > 0)
                return pid;
            QCoreApplication::processEvents(QEventLoop::AllEvents, 25);
            QThread::msleep(20);
        }
        return qint64(-1);
    };

    {
        RealDelayProbe probe;
        QSignalSpy failedSpy(&probe, &RealDelayProbe::failed);
        QSignalSpy finishedSpy(&probe, &RealDelayProbe::finished);
        probe.probe(corePath, loopbackProfile(), QStringLiteral("http://127.0.0.1:9/"), 60000);

        const qint64 pid = waitForPid(5000);
        QVERIFY2(pid > 0, "fake core did not start");
        QVERIFY(processRunning(pid));
        QVERIFY(!runtimeDelayConfigs().isEmpty());

        probe.abort();
        QCOMPARE(failedSpy.count(), 0);
        QCOMPARE(finishedSpy.count(), 0);
        QTRY_VERIFY_WITH_TIMEOUT(!processRunning(pid), 3000);
        QVERIFY(runtimeDelayConfigs().isEmpty());
    }

    QFile::remove(pidFile);
    qint64 destructorPid = -1;
    {
        RealDelayProbe probe;
        probe.probe(corePath, loopbackProfile(), QStringLiteral("http://127.0.0.1:9/"), 60000);

        destructorPid = waitForPid(5000);
        QVERIFY2(destructorPid > 0, "fake core did not start before destruction");
        QVERIFY(processRunning(destructorPid));
    }

    QTRY_VERIFY_WITH_TIMEOUT(!processRunning(destructorPid), 3000);
    QVERIFY(runtimeDelayConfigs().isEmpty());
}

void RealDelayProbeTest::abortDoesNotWaitForUnresponsiveCore()
{
    const QString corePath = writeExecutableScript(
        m_root->path(), QStringLiteral("stubborn-core.sh"),
        "#!/bin/sh\ntrap '' TERM\necho $$ > \"$XRAYA_FAKE_CORE_PID_FILE\"\nexec sleep 30\n");
    QVERIFY(!corePath.isEmpty());
    const QString pidPath = m_root->filePath(QStringLiteral("stubborn.pid"));
    qputenv("XRAYA_FAKE_CORE_PID_FILE", pidPath.toLocal8Bit());
    RealDelayProbe probe;
    probe.probe(corePath, loopbackProfile(), QStringLiteral("http://127.0.0.1:9/"), 60000);
    QTRY_VERIFY_WITH_TIMEOUT(readPidFile(pidPath) > 0, 5000);
    const qint64 pid = readPidFile(pidPath);
    QElapsedTimer timer;
    timer.start();
    probe.abort();
    const auto elapsed = timer.elapsed();
    QVERIFY(runtimeDelayConfigs().isEmpty());
    QTRY_VERIFY_WITH_TIMEOUT(!processRunning(pid), 3000);
    QVERIFY2(elapsed < 250, qPrintable(QStringLiteral("Abort blocked for %1 ms").arg(elapsed)));
}

void RealDelayProbeTest::highFrequencyAbortAndDestructionStress()
{
    const QByteArray script =
        "#!/bin/sh\n"
        "if [ -n \"$XRAYA_FAKE_CORE_PID_FILE\" ]; then\n"
        "  printf '%s\\n' \"$$\" >> \"$XRAYA_FAKE_CORE_PID_FILE\"\n"
        "fi\n"
        "exec sleep 30\n";
    const QString corePath =
        writeExecutableScript(m_root->path(), QStringLiteral("stress-core.sh"),
                              script);
    QVERIFY(!corePath.isEmpty());

    const QString startFile = m_root->filePath(QStringLiteral("stress-starts.txt"));
    qputenv("XRAYA_FAKE_CORE_PID_FILE", startFile.toLocal8Bit());
    const auto waitForStarts = [&](int expected, int timeoutMs) {
        QElapsedTimer timer;
        timer.start();
        while (timer.elapsed() < timeoutMs) {
            QFile file(startFile);
            if (file.open(QIODevice::ReadOnly) && file.readAll().count('\n') >= expected)
                return true;
            QCoreApplication::processEvents(QEventLoop::AllEvents, 5);
            QThread::msleep(5);
        }
        return false;
    };

    for (int round = 0; round < 20; ++round) {
        QFile::remove(startFile);
        auto *owner = new QObject;
        QList<RealDelayProbe *> probes;
        probes.reserve(4);
        for (int index = 0; index < 4; ++index) {
            auto *probe = new RealDelayProbe(owner);
            probe->probe(corePath, loopbackProfile(),
                         QStringLiteral("http://127.0.0.1:9/"), 60000);
            probes.append(probe);
        }
        QVERIFY2(waitForStarts(4, 5000), "stress fake cores did not start");
        for (int index = 0; index < probes.size(); index += 2)
            probes.at(index)->abort();
        QCoreApplication::processEvents(QEventLoop::AllEvents, 5);
        delete owner;
        QCoreApplication::processEvents(QEventLoop::AllEvents, 5);
        QCOMPARE(runtimeDelayConfigs().size(), 0);
    }

    RealDelayProbe reused;
    for (int iteration = 0; iteration < 30; ++iteration) {
        QFile::remove(startFile);
        reused.probe(corePath, loopbackProfile(),
                     QStringLiteral("http://127.0.0.1:9/"), 60000);
        QVERIFY2(waitForStarts(1, 5000), "reused stress fake core did not start");
        reused.abort();
    }
    QCOMPARE(runtimeDelayConfigs().size(), 0);

    QTRY_VERIFY_WITH_TIMEOUT(QCoreApplication::instance()->findChildren<QProcess *>(
        QStringLiteral("retiringLatencyCore")).isEmpty(), 3000);
    QFile::remove(startFile);
    RealDelayProbe verifyRelease;
    verifyRelease.probe(corePath, loopbackProfile(),
                        QStringLiteral("http://127.0.0.1:9/"), 60000);
    QTRY_COMPARE_WITH_TIMEOUT(runtimeDelayConfigs().size(), 1, 5000);
    QVERIFY2(waitForStarts(1, 5000), "verification fake core did not start");
    const QList<QPair<int, int>> pairs = readProbePortPairs(runtimeDelayConfigs(), nullptr);
    QCOMPARE(pairs.size(), 1);
    QCOMPARE(pairs.first().first, 23000);
    QCOMPARE(pairs.first().second, 24000);
    verifyRelease.abort();
    QCOMPARE(runtimeDelayConfigs().size(), 0);
    qunsetenv("XRAYA_FAKE_CORE_PID_FILE");
}

void RealDelayProbeTest::linuxParentDeathKillsCore()
{
#ifndef Q_OS_LINUX
    QSKIP("PR_SET_PDEATHSIG is Linux-specific");
#else
    const QByteArray script =
        "#!/bin/sh\n"
        "if [ -n \"$XRAYA_FAKE_CORE_PID_FILE\" ]; then\n"
        "  printf '%s\\n' \"$$\" > \"$XRAYA_FAKE_CORE_PID_FILE\"\n"
        "fi\n"
        "exec sleep 30\n";
    const QString corePath =
        writeExecutableScript(m_root->path(), QStringLiteral("pdeath-core.sh"), script);
    QVERIFY(!corePath.isEmpty());

    const QString pidFile = m_root->filePath(QStringLiteral("pdeath.pid"));
    QProcess helper;
    helper.setProgram(QCoreApplication::applicationFilePath());
    helper.setArguments({QStringLiteral("RealDelayProbeTest")});
    QProcessEnvironment environment = QProcessEnvironment::systemEnvironment();
    environment.insert(QStringLiteral("XRAYA_REAL_DELAY_PDEATHSIG_HELPER"), QStringLiteral("1"));
    environment.insert(QStringLiteral("XRAYA_REAL_DELAY_TEST_ROOT"), m_root->path());
    environment.insert(QStringLiteral("XRAYA_REAL_DELAY_CORE"), corePath);
    environment.insert(QStringLiteral("XRAYA_FAKE_CORE_PID_FILE"), pidFile);
    helper.setProcessEnvironment(environment);
    helper.setProcessChannelMode(QProcess::MergedChannels);
    helper.start();
    QVERIFY2(helper.waitForStarted(5000), qPrintable(helper.errorString()));

    QElapsedTimer timer;
    timer.start();
    qint64 corePid = -1;
    while (timer.elapsed() < 10000) {
        corePid = readPidFile(pidFile);
        if (corePid > 0)
            break;
        if (helper.state() == QProcess::NotRunning)
            break;
        QCoreApplication::processEvents(QEventLoop::AllEvents, 25);
        QThread::msleep(20);
    }
    if (corePid <= 0) {
        const QString helperOutput = QString::fromUtf8(helper.readAll());
        helper.kill();
        helper.waitForFinished(3000);
        QFAIL(qPrintable(QStringLiteral("helper did not launch fake core (state=%1, output=%2)")
                             .arg(static_cast<int>(helper.state()))
                             .arg(helperOutput)));
    }

    QVERIFY(processRunning(corePid));
    helper.kill();
    QVERIFY(helper.waitForFinished(5000));

    QElapsedTimer deathTimer;
    deathTimer.start();
    while (deathTimer.elapsed() < 5000 && processRunning(corePid)) {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 25);
        QThread::msleep(20);
    }
    const bool coreStopped = !processRunning(corePid);
    if (!coreStopped) {
        QFile statusFile(QStringLiteral("/proc/%1/status").arg(corePid));
        QString statusText;
        if (statusFile.open(QIODevice::ReadOnly))
            statusText = QString::fromUtf8(statusFile.readAll()).left(600);
        QFile cmdlineFile(QStringLiteral("/proc/%1/cmdline").arg(corePid));
        QString cmdline;
        if (cmdlineFile.open(QIODevice::ReadOnly)) {
            cmdline = QString::fromUtf8(cmdlineFile.readAll()).replace(QLatin1Char('\0'),
                                                                       QLatin1Char(' '));
        }
        ::kill(static_cast<pid_t>(corePid), SIGKILL);
        QElapsedTimer reapTimer;
        reapTimer.start();
        while (reapTimer.elapsed() < 1000 && processRunning(corePid)) {
            QCoreApplication::processEvents(QEventLoop::AllEvents, 25);
            QThread::msleep(20);
        }
        QFAIL(qPrintable(QStringLiteral("temporary core survived helper process death "
                                        "(pid=%1 cmd=%2 status=%3)")
                             .arg(corePid)
                             .arg(cmdline, statusText)));
    }
    QVERIFY(coreStopped);
#endif
}

XRAYA_REGISTER_TEST(RealDelayProbeTest)
#include "test_real_delay_probe.moc"
