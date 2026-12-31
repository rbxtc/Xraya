//
// xraya-capture-helper: controlled root helper entry point.
//
// Deployment shape (docs/capture-modes.md §2.2 / §2.3):
//   systemd socket activation (xraya-captured.socket) + service (xraya-captured.service)
//   ExecStart=/usr/local/libexec/xraya-capture-helper --socket /run/xraya/capture.sock
//                                                --state /run/xraya/capture-state.json
//
// This file lives only under helper/ and is not part of xraya_core (the root
// CMake src/*.cpp glob does not pick it up), otherwise its main() would clash
// with src/main.cpp.

#include "Helper.h"

#include <QCoreApplication>
#include <QCommandLineParser>
#include <QSocketNotifier>
#include <QTimer>

#include <csignal>
#include <cstdio>
#include <fcntl.h>
#include <unistd.h>

#include <sys/stat.h>

namespace {

CaptureHelper *g_helper = nullptr;
int g_signalPipeWrite = -1;
volatile sig_atomic_t g_shutdownRequested = 0;

// SIGTERM/SIGINT: notify the event loop through an async-signal-safe self-pipe.
void handleSignal(int)
{
    g_shutdownRequested = 1;
    if (g_signalPipeWrite >= 0) {
        const char byte = 1;
        const ssize_t ignored = ::write(g_signalPipeWrite, &byte, sizeof(byte));
        (void)ignored;
    }
}

void installSignalHandlers()
{
    struct sigaction action {};
    action.sa_handler = handleSignal;
    sigemptyset(&action.sa_mask);
    action.sa_flags = SA_RESTART;
    sigaction(SIGTERM, &action, nullptr);
    sigaction(SIGINT, &action, nullptr);
    // Reap killed xray children via waitpid so no zombies remain (§2.7 step 2).
    signal(SIGPIPE, SIG_IGN);
}

void requestShutdown()
{
    if (g_shutdownRequested == 0)
        return;
    g_shutdownRequested = 0;
    if (g_helper != nullptr)
        g_helper->shutdownForExit();
    QCoreApplication::quit();
}

} // namespace

int main(int argc, char *argv[])
{
    QCoreApplication app(argc, argv);
    QCoreApplication::setApplicationName(QStringLiteral("xraya-capture-helper"));
    QCoreApplication::setApplicationVersion(QStringLiteral(XRAYA_VERSION));

    QCommandLineParser parser;
    parser.setApplicationDescription(
        QStringLiteral("Xraya controlled root helper: TUN / TPROXY / REDIRECT capture"));
    parser.addHelpOption();
    parser.addVersionOption();
    const QCommandLineOption socketOption(
        QStringLiteral("socket"),
        QStringLiteral("Unix socket path (default /run/xraya/capture.sock)"),
        QStringLiteral("path"), QString::fromLatin1(CaptureMode::kSocketPath));
    const QCommandLineOption stateOption(
        QStringLiteral("state"),
        QStringLiteral("State file path (default /run/xraya/capture-state.json)"),
        QStringLiteral("path"), QString::fromLatin1(CaptureMode::kStatePath));
    const QCommandLineOption selfTestOption(
        QStringLiteral("self-test"),
        QStringLiteral("Read-only self-test: verify installation items without touching rules"));
    const QCommandLineOption cleanupOnlyOption(
        QStringLiteral("cleanup-only"),
        QStringLiteral("Clean residual rules and exit (used by install/uninstall scripts)"));
    parser.addOption(socketOption);
    parser.addOption(stateOption);
    parser.addOption(selfTestOption);
    parser.addOption(cleanupOnlyOption);
    parser.process(app);

    if (parser.isSet(selfTestOption))
        return CaptureHelper::selfTest();

    // Accept absolute paths only: the helper must not be pointed at arbitrary locations (§2.9).
    const QString socketPath = parser.value(socketOption);
    const QString statePath = parser.value(stateOption);
    for (const QString &path : {socketPath, statePath}) {
        if (!path.startsWith(QLatin1Char('/'))) {
            fprintf(stderr, "Path must be absolute: %s\n", qPrintable(path));
            return 2;
        }
    }

    CaptureHelper helper(socketPath, statePath);
    if (parser.isSet(cleanupOnlyOption))
        return helper.cleanupOnly();

    QString error;
    if (!helper.prepare(&error)) {
        // Exit code 4 = second instance detected (§6.2 b); systemd logs it but
        // does not restart forever.
        fprintf(stderr, "%s\n", qPrintable(error));
        return 4;
    }

    if (!helper.listen(&error)) {
        fprintf(stderr, "%s\n", qPrintable(error));
        return 3;
    }

    g_helper = &helper;

    int signalPipe[2] = {-1, -1};
    if (::pipe2(signalPipe, O_NONBLOCK | O_CLOEXEC) == 0) {
        g_signalPipeWrite = signalPipe[1];
        const int readFd = signalPipe[0];
        auto *notifier = new QSocketNotifier(signalPipe[0], QSocketNotifier::Read, &app);
        QObject::connect(notifier, &QSocketNotifier::activated, &app, [readFd]() {
            char drain[32];
            while (::read(readFd, drain, sizeof(drain)) > 0) {
            }
            requestShutdown();
        });
    } else {
        auto *shutdownTimer = new QTimer(&app);
        shutdownTimer->setInterval(100);
        QObject::connect(shutdownTimer, &QTimer::timeout, &app, []() { requestShutdown(); });
        shutdownTimer->start();
    }
    installSignalHandlers();

    fprintf(stderr, "xraya-capture-helper started: socket=%s state=%s\n",
            qPrintable(socketPath), qPrintable(statePath));

    return app.exec();
}
