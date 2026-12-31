#include "SystemProxy.h"

#include "JsonStore.h"
#include "Paths.h"

#include <QFile>
#include <QJsonObject>
#include <QProcess>
#include <QRegularExpression>
#include <QStandardPaths>
#include <QStringList>

namespace {

constexpr const char *kActive = "active";
constexpr const char *kDesktop = "desktop";
constexpr const char *kPreviousMode = "previousMode";
constexpr const char *kPreviousKdeType = "previousKdeType";
constexpr const char *kHttpPort = "httpPort";
constexpr const char *kSocksPort = "socksPort";
constexpr const char *kSnapHttpHost = "gnomeHttpHost";
constexpr const char *kSnapHttpPort = "gnomeHttpPort";
constexpr const char *kSnapHttpsHost = "gnomeHttpsHost";
constexpr const char *kSnapHttpsPort = "gnomeHttpsPort";
constexpr const char *kSnapSocksHost = "gnomeSocksHost";
constexpr const char *kSnapSocksPort = "gnomeSocksPort";
constexpr const char *kSnapIgnoreHosts = "gnomeIgnoreHosts";
constexpr const char *kSnapKdeHttp = "kdeHttpProxy";
constexpr const char *kSnapKdeHttps = "kdeHttpsProxy";
constexpr const char *kSnapKdeSocks = "kdeSocksProxy";
constexpr const char *kSnapKdeNoProxy = "kdeNoProxyFor";

constexpr const char *kGnomeSchema = "org.gnome.system.proxy";

QJsonObject readState()
{
    auto result = JsonStore::readObject(SystemProxy::stateFilePath());
    if (!result)
        return QJsonObject();
    return *result;
}

bool writeState(const QJsonObject &state, QString *error = nullptr)
{
    auto result = JsonStore::writeObject(SystemProxy::stateFilePath(), state);
    if (!result) {
        if (error)
            *error = result.error();
        return false;
    }
    if (error)
        error->clear();
    return true;
}

QString eventBody(const QString &raw)
{
    QString value = raw.trimmed();
    if (value.size() >= 2 && value.startsWith(QLatin1Char('\''))
        && value.endsWith(QLatin1Char('\''))) {
        value = value.mid(1, value.size() - 2);
    }
    return value;
}

bool qprocessRun(const QStringList &argv, QString *stdoutText, QString *errorText)
{
    if (argv.isEmpty()) {
        if (errorText)
            *errorText = QStringLiteral("空命令");
        return false;
    }
    QProcess process;
    process.setProgram(argv.first());
    process.setArguments(argv.mid(1));
    process.start();
    if (!process.waitForStarted(3000)) {
        if (errorText)
            *errorText = QStringLiteral("无法启动 %1：%2").arg(argv.first(), process.errorString());
        return false;
    }
    if (!process.waitForFinished(5000)) {
        process.kill();
        process.waitForFinished(500);
        if (errorText)
            *errorText = QStringLiteral("%1 超时").arg(argv.first());
        return false;
    }
    if (stdoutText)
        *stdoutText = QString::fromUtf8(process.readAllStandardOutput());
    if (process.exitStatus() != QProcess::NormalExit || process.exitCode() != 0) {
        if (errorText) {
            const QString err = QString::fromUtf8(process.readAllStandardError()).trimmed();
            *errorText = err.isEmpty()
                             ? QStringLiteral("%1 退出码 %2").arg(argv.first()).arg(process.exitCode())
                             : err;
        }
        return false;
    }
    return true;
}

QStringList gnomeSetCommand(const QString &schema, const QString &key, const QString &value)
{
    return {QStringLiteral("gsettings"), QStringLiteral("set"), schema, key, value};
}

QList<QStringList> gnomeRestoreCommands(const QJsonObject &state)
{
    const auto snapshot = [&state](const char *key, const QString &fallback) -> QString {
        if (!state.contains(QLatin1String(key)))
            return fallback;
        const QJsonValue value = state.value(QLatin1String(key));
        return value.isString() && !value.toString().isEmpty() ? value.toString() : fallback;
    };
    const QString previousMode = state.value(QLatin1String(kPreviousMode)).toString().trimmed();
    const QString mode = previousMode.isEmpty() ? QStringLiteral("'none'") : previousMode;
    return {
        gnomeSetCommand(QStringLiteral("org.gnome.system.proxy.http"), QStringLiteral("host"),
                        snapshot(kSnapHttpHost, QStringLiteral("''"))),
        gnomeSetCommand(QStringLiteral("org.gnome.system.proxy.http"), QStringLiteral("port"),
                        snapshot(kSnapHttpPort, QStringLiteral("0"))),
        gnomeSetCommand(QStringLiteral("org.gnome.system.proxy.https"), QStringLiteral("host"),
                        snapshot(kSnapHttpsHost, QStringLiteral("''"))),
        gnomeSetCommand(QStringLiteral("org.gnome.system.proxy.https"), QStringLiteral("port"),
                        snapshot(kSnapHttpsPort, QStringLiteral("0"))),
        gnomeSetCommand(QStringLiteral("org.gnome.system.proxy.socks"), QStringLiteral("host"),
                        snapshot(kSnapSocksHost, QStringLiteral("''"))),
        gnomeSetCommand(QStringLiteral("org.gnome.system.proxy.socks"), QStringLiteral("port"),
                        snapshot(kSnapSocksPort, QStringLiteral("0"))),
        gnomeSetCommand(QString::fromLatin1(kGnomeSchema), QStringLiteral("ignore-hosts"),
                        snapshot(kSnapIgnoreHosts, QStringLiteral("[]"))),
        gnomeSetCommand(QString::fromLatin1(kGnomeSchema), QStringLiteral("mode"), mode),
    };
}

QStringList kdeSetCommand(const QString &tool, const QString &key, const QString &value)
{
    return {tool, QStringLiteral("--file"), QStringLiteral("kioslaverc"), QStringLiteral("--group"),
            QStringLiteral("Proxy Settings"), QStringLiteral("--key"), key, value};
}

QList<QStringList> kdeRestoreCommands(const QString &tool, const QJsonObject &state)
{
    QList<QStringList> commands;
    const QList<QPair<const char *, const char *>> endpoints = {
        {kSnapKdeHttp, "httpProxy"},
        {kSnapKdeHttps, "httpsProxy"},
        {kSnapKdeSocks, "socksProxy"},
        {kSnapKdeNoProxy, "NoProxyFor"},
    };
    for (const auto &[stateKey, configKey] : endpoints) {
        if (!state.contains(QLatin1String(stateKey)))
            continue;
        commands.append(kdeSetCommand(tool, QString::fromLatin1(configKey),
                                      state.value(QLatin1String(stateKey)).toString()));
    }
    commands.append(kdeSetCommand(
        tool, QStringLiteral("ProxyType"),
        QString::number(state.value(QLatin1String(kPreviousKdeType)).toInt(0))));
    return commands;
}

} // namespace

SystemProxy::SystemProxy(QObject *parent)
    : QObject(parent)
{
}

SystemProxy::~SystemProxy() = default;

QString SystemProxy::stateFilePath()
{
    return Paths::runtimeDir() + QStringLiteral("/system-proxy.json");
}

SystemProxy::Desktop SystemProxy::detectDesktopFromEnv(const QString &currentDesktop,
                                                       const QString &sessionDesktop,
                                                       bool hasGsettings, bool hasKwriteconfig6,
                                                       bool hasKwriteconfig5)
{
    const QString desktop = (currentDesktop + QLatin1Char(':') + sessionDesktop).toLower();
    const bool kdeWord = desktop.contains(QStringLiteral("kde"))
                         || desktop.contains(QStringLiteral("plasma"));
    const bool gnomeWord = desktop.contains(QStringLiteral("gnome"))
                           || desktop.contains(QStringLiteral("unity"))
                           || desktop.contains(QStringLiteral("ubuntu"))
                           || desktop.contains(QStringLiteral("cinnamon"))
                           || desktop.contains(QStringLiteral("mate"))
                           || desktop.contains(QStringLiteral("budgie"));
    if (kdeWord && (hasKwriteconfig6 || hasKwriteconfig5))
        return Desktop::Kde;
    if (gnomeWord && hasGsettings)
        return Desktop::Gnome;
    if (hasKwriteconfig6 || hasKwriteconfig5)
        return Desktop::Kde;
    if (hasGsettings)
        return Desktop::Gnome;
    return Desktop::Unknown;
}

QStringList SystemProxy::normalizeBypass(const QString &bypass)
{
    QStringList out;
    const QStringList parts = bypass.split(QRegularExpression(QStringLiteral("[,;\\s]+")),
                                           Qt::SkipEmptyParts);
    for (const QString &part : parts) {
        const QString value = part.trimmed();
        if (!value.isEmpty() && !out.contains(value))
            out << value;
    }
    if (out.isEmpty()) {
        out = {QStringLiteral("localhost"), QStringLiteral("127.0.0.0/8"),
               QStringLiteral("10.0.0.0/8"), QStringLiteral("172.16.0.0/12"),
               QStringLiteral("192.168.0.0/16"), QStringLiteral("::1")};
    }
    return out;
}

QString SystemProxy::gnomeIgnoreHostsValue(const QString &bypass)
{
    QStringList quoted;
    const QStringList hosts = normalizeBypass(bypass);
    quoted.reserve(hosts.size());
    for (QString host : hosts) {
        host.replace(QLatin1Char('\\'), QStringLiteral("\\\\"));
        host.replace(QLatin1Char('\''), QStringLiteral("\\'"));
        quoted << QStringLiteral("'%1'").arg(host);
    }
    return QStringLiteral("[%1]").arg(quoted.join(QStringLiteral(", ")));
}

QList<QStringList> SystemProxy::gnomeEnableCommands(int httpPort, int socksPort,
                                                    const QString &bypass)
{
    const QString http = QString::number(httpPort);
    const QString socks = QString::number(socksPort);
    return {
        {QStringLiteral("gsettings"), QStringLiteral("set"), QString::fromLatin1(kGnomeSchema),
         QStringLiteral("mode"), QStringLiteral("'manual'")},
        {QStringLiteral("gsettings"), QStringLiteral("set"),
         QStringLiteral("org.gnome.system.proxy.http"), QStringLiteral("host"),
         QStringLiteral("'127.0.0.1'")},
        {QStringLiteral("gsettings"), QStringLiteral("set"),
         QStringLiteral("org.gnome.system.proxy.http"), QStringLiteral("port"), http},
        {QStringLiteral("gsettings"), QStringLiteral("set"),
         QStringLiteral("org.gnome.system.proxy.https"), QStringLiteral("host"),
         QStringLiteral("'127.0.0.1'")},
        {QStringLiteral("gsettings"), QStringLiteral("set"),
         QStringLiteral("org.gnome.system.proxy.https"), QStringLiteral("port"), http},
        {QStringLiteral("gsettings"), QStringLiteral("set"),
         QStringLiteral("org.gnome.system.proxy.socks"), QStringLiteral("host"),
         QStringLiteral("'127.0.0.1'")},
        {QStringLiteral("gsettings"), QStringLiteral("set"),
         QStringLiteral("org.gnome.system.proxy.socks"), QStringLiteral("port"), socks},
        {QStringLiteral("gsettings"), QStringLiteral("set"), QString::fromLatin1(kGnomeSchema),
         QStringLiteral("ignore-hosts"), gnomeIgnoreHostsValue(bypass)},
    };
}

QList<QStringList> SystemProxy::gnomeDisableCommands(const QString &previousMode)
{
    QString mode = previousMode.trimmed();
    if (mode.isEmpty())
        mode = QStringLiteral("'none'");
    return {
        {QStringLiteral("gsettings"), QStringLiteral("set"), QString::fromLatin1(kGnomeSchema),
         QStringLiteral("mode"), mode},
    };
}

QList<QStringList> SystemProxy::kdeEnableCommands(const QString &tool, int httpPort, int socksPort,
                                                  const QString &bypass)
{
    const QString httpHost = QStringLiteral("http://127.0.0.1 %1").arg(httpPort);
    const QString socksHost = QStringLiteral("socks://127.0.0.1 %1").arg(socksPort);
    const QString noProxy = normalizeBypass(bypass).join(QLatin1Char(','));
    return {
        kdeSetCommand(tool, QStringLiteral("ProxyType"), QStringLiteral("1")),
        kdeSetCommand(tool, QStringLiteral("httpProxy"), httpHost),
        kdeSetCommand(tool, QStringLiteral("httpsProxy"), httpHost),
        kdeSetCommand(tool, QStringLiteral("socksProxy"), socksHost),
        kdeSetCommand(tool, QStringLiteral("NoProxyFor"), noProxy),
    };
}

QList<QStringList> SystemProxy::kdeDisableCommands(const QString &tool, int previousType)
{
    return {kdeSetCommand(tool, QStringLiteral("ProxyType"), QString::number(previousType))};
}

QString SystemProxy::gnomeModeFromOutput(const QString &output)
{
    const QString value = eventBody(output);
    if (value == QLatin1String("manual") || value == QLatin1String("auto")
        || value == QLatin1String("none")) {
        return value;
    }
    return QStringLiteral("none");
}

QString SystemProxy::desktopKey(Desktop desktop)
{
    switch (desktop) {
    case Desktop::Gnome:
        return QStringLiteral("gnome");
    case Desktop::Kde:
        return QStringLiteral("kde");
    case Desktop::Unknown:
        break;
    }
    return QStringLiteral("unknown");
}

SystemProxy::Desktop SystemProxy::desktopFromKey(const QString &key)
{
    if (key == QLatin1String("gnome"))
        return Desktop::Gnome;
    if (key == QLatin1String("kde"))
        return Desktop::Kde;
    return Desktop::Unknown;
}

void SystemProxy::setRunnerForTesting(CommandRunner runner)
{
    m_runner = std::move(runner);
}

void SystemProxy::setDesktopForTesting(Desktop desktop, const QString &kdeTool,
                                       const QString &kdeReadTool)
{
    m_hasDesktopOverride = true;
    m_desktopOverride = desktop;
    m_kdeToolOverride = kdeTool;
    m_kdeReadToolOverride = kdeReadTool;
}

SystemProxy::Desktop SystemProxy::desktop() const
{
    if (m_hasDesktopOverride)
        return m_desktopOverride;
    const bool hasGsettings =
        !QStandardPaths::findExecutable(QStringLiteral("gsettings")).isEmpty();
    const QString kde6 = QStandardPaths::findExecutable(QStringLiteral("kwriteconfig6"));
    const QString kde5 = QStandardPaths::findExecutable(QStringLiteral("kwriteconfig5"));
    return detectDesktopFromEnv(qEnvironmentVariable("XDG_CURRENT_DESKTOP"),
                                qEnvironmentVariable("XDG_SESSION_DESKTOP"), hasGsettings,
                                !kde6.isEmpty(), !kde5.isEmpty());
}

QString SystemProxy::kwriteTool() const
{
    if (!m_kdeToolOverride.isEmpty())
        return m_kdeToolOverride;
    const QString kde6 = QStandardPaths::findExecutable(QStringLiteral("kwriteconfig6"));
    if (!kde6.isEmpty())
        return kde6;
    return QStandardPaths::findExecutable(QStringLiteral("kwriteconfig5"));
}

QString SystemProxy::kreadTool() const
{
    if (!m_kdeReadToolOverride.isEmpty())
        return m_kdeReadToolOverride;
    const QString kde6 = QStandardPaths::findExecutable(QStringLiteral("kreadconfig6"));
    if (!kde6.isEmpty())
        return kde6;
    return QStandardPaths::findExecutable(QStringLiteral("kreadconfig5"));
}

bool SystemProxy::active() const
{
    return readState().value(QLatin1String(kActive)).toBool();
}

bool SystemProxy::run(const QStringList &argv, QString *out, QString *err) const
{
    if (m_runner)
        return m_runner(argv, out, err);
    return qprocessRun(argv, out, err);
}

bool SystemProxy::runAll(const QList<QStringList> &commands, QString *err) const
{
    for (const QStringList &command : commands) {
        QString out;
        QString commandError;
        if (!run(command, &out, &commandError)) {
            if (err)
                *err = commandError.isEmpty()
                           ? QStringLiteral("命令失败：%1").arg(command.join(QLatin1Char(' ')))
                           : commandError;
            return false;
        }
    }
    return true;
}

bool SystemProxy::runAllBestEffort(const QList<QStringList> &commands, QString *err) const
{
    bool ok = true;
    QString firstError;
    for (const QStringList &command : commands) {
        QString out;
        QString commandError;
        if (!run(command, &out, &commandError)) {
            if (ok) {
                ok = false;
                firstError = commandError.isEmpty()
                                 ? QStringLiteral("命令失败：%1").arg(command.join(QLatin1Char(' ')))
                                 : commandError;
            }
        }
    }
    if (err)
        *err = firstError;
    return ok;
}

bool SystemProxy::enable(int httpPort, int socksPort, const QString &bypass, QString *error)
{
    auto fail = [this, error](const QString &message) {
        m_lastError = message;
        if (error)
            *error = message;
        return false;
    };

    const Desktop d = desktop();
    if (d == Desktop::Unknown) {
        return fail(QStringLiteral(
            "未检测到受支持的 Linux 桌面（GNOME / KDE）。\n"
            "可以在浏览器或系统设置里手动填写代理：HTTP/HTTPS 127.0.0.1:%1，"
            "SOCKS5 127.0.0.1:%2。")
                        .arg(httpPort)
                        .arg(socksPort));
    }

    const QString kdeTool = d == Desktop::Kde ? kwriteTool() : QString();
    if (d == Desktop::Kde && kdeTool.isEmpty())
        return fail(QStringLiteral("未找到 kwriteconfig6 / kwriteconfig5，无法接管 KDE 代理设置。"));
    const QString kdeReadTool = d == Desktop::Kde ? kreadTool() : QString();

    const QJsonObject old = readState();
    const bool alreadyActive = old.value(QLatin1String(kActive)).toBool();

    QJsonObject state;
    state.insert(QLatin1String(kActive), true);
    state.insert(QLatin1String(kDesktop), desktopKey(d));
    state.insert(QLatin1String(kHttpPort), httpPort);
    state.insert(QLatin1String(kSocksPort), socksPort);

    QList<QStringList> commands;
    if (d == Desktop::Gnome) {
        if (alreadyActive
            && old.value(QLatin1String(kDesktop)).toString() == QLatin1String("gnome")) {
            const QStringList keep = {QLatin1String(kPreviousMode), QLatin1String(kSnapHttpHost),
                                      QLatin1String(kSnapHttpPort), QLatin1String(kSnapHttpsHost),
                                      QLatin1String(kSnapHttpsPort), QLatin1String(kSnapSocksHost),
                                      QLatin1String(kSnapSocksPort), QLatin1String(kSnapIgnoreHosts)};
            for (const QString &key : keep) {
                if (old.contains(key))
                    state.insert(key, old.value(key));
            }
        } else {
            const QList<QPair<QString, QString>> reads = {
                {QStringLiteral("mode"), QLatin1String(kPreviousMode)},
                {QStringLiteral("org.gnome.system.proxy.http host"), QLatin1String(kSnapHttpHost)},
                {QStringLiteral("org.gnome.system.proxy.http port"), QLatin1String(kSnapHttpPort)},
                {QStringLiteral("org.gnome.system.proxy.https host"), QLatin1String(kSnapHttpsHost)},
                {QStringLiteral("org.gnome.system.proxy.https port"), QLatin1String(kSnapHttpsPort)},
                {QStringLiteral("org.gnome.system.proxy.socks host"), QLatin1String(kSnapSocksHost)},
                {QStringLiteral("org.gnome.system.proxy.socks port"), QLatin1String(kSnapSocksPort)},
                {QStringLiteral("ignore-hosts"), QLatin1String(kSnapIgnoreHosts)},
            };
            for (const auto &[keyAndMaybeSchema, stateKey] : reads) {
                QString schema = QString::fromLatin1(kGnomeSchema);
                QString key = keyAndMaybeSchema;
                const int space = keyAndMaybeSchema.indexOf(QLatin1Char(' '));
                if (space > 0) {
                    schema = keyAndMaybeSchema.left(space);
                    key = keyAndMaybeSchema.mid(space + 1);
                }
                QString value;
                QString ignored;
                if (run({QStringLiteral("gsettings"), QStringLiteral("get"), schema, key}, &value,
                        &ignored)) {
                    state.insert(stateKey, value.trimmed());
                }
            }
            if (!state.contains(QLatin1String(kPreviousMode)))
                state.insert(QLatin1String(kPreviousMode), QStringLiteral("'none'"));
        }
        commands = gnomeEnableCommands(httpPort, socksPort, bypass);
    } else {
        if (alreadyActive && old.value(QLatin1String(kDesktop)).toString() == QLatin1String("kde")) {
            const QStringList keep = {QLatin1String(kPreviousKdeType), QLatin1String(kSnapKdeHttp),
                                      QLatin1String(kSnapKdeHttps), QLatin1String(kSnapKdeSocks),
                                      QLatin1String(kSnapKdeNoProxy)};
            for (const QString &key : keep) {
                if (old.contains(key))
                    state.insert(key, old.value(key));
            }
        } else {
            int previousType = 0;
            if (!kdeReadTool.isEmpty()) {
                QString value;
                QString ignored;
                if (run({kdeReadTool, QStringLiteral("--file"), QStringLiteral("kioslaverc"),
                         QStringLiteral("--group"), QStringLiteral("Proxy Settings"),
                         QStringLiteral("--key"), QStringLiteral("ProxyType")},
                        &value, &ignored)) {
                    bool ok = false;
                    const int parsed = value.trimmed().toInt(&ok);
                    if (ok)
                        previousType = parsed;
                }
            }
            state.insert(QLatin1String(kPreviousKdeType), previousType);
            if (!kdeReadTool.isEmpty()) {
                const QList<QPair<QString, QString>> reads = {
                    {QStringLiteral("httpProxy"), QLatin1String(kSnapKdeHttp)},
                    {QStringLiteral("httpsProxy"), QLatin1String(kSnapKdeHttps)},
                    {QStringLiteral("socksProxy"), QLatin1String(kSnapKdeSocks)},
                    {QStringLiteral("NoProxyFor"), QLatin1String(kSnapKdeNoProxy)},
                };
                for (const auto &[key, stateKey] : reads) {
                    QString value;
                    QString ignored;
                    if (run({kdeReadTool, QStringLiteral("--file"), QStringLiteral("kioslaverc"),
                             QStringLiteral("--group"), QStringLiteral("Proxy Settings"),
                             QStringLiteral("--key"), key},
                            &value, &ignored)) {
                        state.insert(stateKey, value.trimmed());
                    }
                }
            }
        }
        commands = kdeEnableCommands(kdeTool, httpPort, socksPort, bypass);
    }

    auto rollback = [&](QString *rollbackError) {
        const QList<QStringList> restore = d == Desktop::Gnome
                                               ? gnomeRestoreCommands(state)
                                               : kdeRestoreCommands(kdeTool, state);
        return runAllBestEffort(restore, rollbackError);
    };

    QString commandError;
    if (!runAll(commands, &commandError)) {
        QString rollbackError;
        if (!rollback(&rollbackError)) {
            return fail(QStringLiteral("写入系统代理失败：%1；恢复原设置也失败：%2")
                            .arg(commandError, rollbackError));
        }
        return fail(QStringLiteral("写入系统代理失败，已恢复原设置：%1").arg(commandError));
    }

    QString stateError;
    if (!writeState(state, &stateError)) {
        QString rollbackError;
        if (!rollback(&rollbackError)) {
            return fail(QStringLiteral("系统代理已写入，但状态文件保存失败：%1；恢复原设置也失败：%2")
                            .arg(stateError, rollbackError));
        }
        return fail(QStringLiteral("系统代理已写入，但状态文件保存失败，已恢复原设置：%1")
                        .arg(stateError));
    }

    m_lastError.clear();
    emit activeChanged(true);
    emit message(QStringLiteral("系统代理已开启（HTTP/HTTPS 127.0.0.1:%1 · SOCKS5 127.0.0.1:%2）")
                     .arg(httpPort)
                     .arg(socksPort));
    return true;
}

bool SystemProxy::disable(QString *error)
{
    auto fail = [this, error](const QString &message) {
        m_lastError = message;
        if (error)
            *error = message;
        return false;
    };

    const QJsonObject state = readState();
    const bool wasActive = state.value(QLatin1String(kActive)).toBool();
    Desktop d = desktopFromKey(state.value(QLatin1String(kDesktop)).toString());
    if (d == Desktop::Unknown)
        d = desktop();
    if (d == Desktop::Unknown) {
        return fail(QStringLiteral(
            "未检测到受支持的 Linux 桌面（GNOME / KDE），无法自动恢复系统代理；"
            "请到系统设置里把代理改回「无」。"));
    }

    QList<QStringList> commands;
    if (d == Desktop::Gnome) {
        commands = gnomeRestoreCommands(state);
    } else {
        const QString tool = kwriteTool();
        if (tool.isEmpty())
            return fail(QStringLiteral("未找到 kwriteconfig6 / kwriteconfig5，无法恢复 KDE 代理设置。"));
        commands = kdeRestoreCommands(tool, state);
    }

    QString commandError;
    if (!runAll(commands, &commandError))
        return fail(QStringLiteral("恢复系统代理失败：%1").arg(commandError));

    QFile stateFile(stateFilePath());
    if (stateFile.exists() && !stateFile.remove()) {
        return fail(QStringLiteral("系统代理已恢复，但无法删除状态文件：%1")
                        .arg(stateFile.errorString()));
    }
    m_lastError.clear();
    if (wasActive) {
        emit activeChanged(false);
        emit message(QStringLiteral("系统代理已恢复"));
    }
    return true;
}

bool SystemProxy::cleanupResidual(SystemProxy *proxy, QString *error)
{
    if (proxy == nullptr)
        return false;
    const QJsonObject state = readState();
    if (!state.value(QLatin1String(kActive)).toBool())
        return false;
    if (proxy->disable(error)) {
        emit proxy->message(QStringLiteral("检测到上次异常退出残留的系统代理，已自动恢复。"));
        return true;
    }
    return false;
}
