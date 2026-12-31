#include "CaptureMode.h"
#include "CaptureRules.h"

#include "test_registry.h"

#include <QtTest>

#include <QFile>
#include <QList>
#include <QProcess>
#include <QString>
#include <QStringList>
#include <QTemporaryDir>

namespace {

using Backend = CaptureMode::Backend;
using Command = CaptureMode::Command;
using Mode = CaptureMode::Mode;

CaptureMode::Options smokeOptions()
{
    CaptureMode::Options options;
    options.capturePort = 0;
    options.socksPort = 20808;
    options.httpPort = 20809;
    options.apiPort = 20085;
    options.xrayPath = QStringLiteral("/usr/bin/xray");
    return options;
}

QString shellQuote(const QString &value)
{
    QString quoted = value;
    quoted.replace(QStringLiteral("'"), QStringLiteral("'\\''"));
    return QStringLiteral("'") + quoted + QStringLiteral("'");
}

QString commandLine(const QStringList &argv)
{
    QStringList quoted;
    quoted.reserve(argv.size());
    for (const QString &arg : argv)
        quoted.append(shellQuote(arg));
    return quoted.join(QLatin1Char(' '));
}

void appendScriptCommand(QString *script, const Command &command)
{
    if (command.argv.isEmpty())
        return;
    const QString line = commandLine(command.argv);
    if (command.ignoreFailure)
        script->append(line + QStringLiteral(" || true\n"));
    else
        script->append(line + QLatin1Char('\n'));
}

void appendScriptCommands(QString *script, const QList<Command> &commands)
{
    for (const Command &command : commands)
        appendScriptCommand(script, command);
}

bool unshareAvailable()
{
    QProcess probe;
    probe.start(QStringLiteral("unshare"), { QStringLiteral("-rn"), QStringLiteral("true") });
    if (!probe.waitForStarted(3000))
        return false;
    if (!probe.waitForFinished(3000))
        return false;
    return probe.exitStatus() == QProcess::NormalExit && probe.exitCode() == 0;
}

struct ScriptResult {
    bool started = false;
    bool finished = false;
    int exitCode = -1;
    QString output;
};

ScriptResult runInIsolatedNetns(const QString &script)
{
    ScriptResult result;
    QTemporaryDir dir;
    if (!dir.isValid()) {
        result.output = QStringLiteral("failed to create temporary directory");
        return result;
    }
    const QString scriptPath = dir.filePath(QStringLiteral("smoke.sh"));
    QFile file(scriptPath);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        result.output = QStringLiteral("failed to write smoke script");
        return result;
    }
    file.write(script.toUtf8());
    file.close();

    QProcess process;
    process.setProcessChannelMode(QProcess::MergedChannels);
    process.start(QStringLiteral("unshare"),
                  { QStringLiteral("-rn"), QStringLiteral("/bin/sh"), scriptPath });
    result.started = process.waitForStarted(5000);
    if (!result.started) {
        result.output = QStringLiteral("failed to start unshare: %1").arg(process.errorString());
        return result;
    }
    result.finished = process.waitForFinished(30000);
    if (!result.finished) {
        process.kill();
        process.waitForFinished(5000);
        result.output = QString::fromUtf8(process.readAll())
                        + QStringLiteral("\nsmoke script timed out");
        return result;
    }
    result.exitCode = process.exitCode();
    result.output = QString::fromUtf8(process.readAll());
    return result;
}

void verifyScriptSucceeded(const ScriptResult &result)
{
    QVERIFY2(result.started, qPrintable(result.output));
    QVERIFY2(result.finished, qPrintable(result.output));
    QVERIFY2(result.exitCode == 0,
             qPrintable(QStringLiteral("smoke script failed with exit code %1:\n%2")
                            .arg(result.exitCode)
                            .arg(result.output)));
}

QString nftScript(const QString &rulesetPath, Mode mode, const CaptureMode::Options &options,
                  const QString &loadedNeedle, const QString &forbiddenNeedle)
{
    QString script;
    script += QStringLiteral("set -eu\n");
    script += QStringLiteral("ip link set lo up\n");
    script += QStringLiteral("nft -c -f %1\n").arg(shellQuote(rulesetPath));
    script += QStringLiteral("nft -f %1\n").arg(shellQuote(rulesetPath));
    script += QStringLiteral("nft list table inet xray_capture | grep -q %1\n")
                  .arg(shellQuote(loadedNeedle));
    if (!forbiddenNeedle.isEmpty()) {
        script += QStringLiteral("! nft list table inet xray_capture | grep -q %1\n")
                      .arg(shellQuote(forbiddenNeedle));
    }
    if (mode == Mode::Tproxy)
        appendScriptCommands(&script, CaptureRules::policyRoutingInstall(options));
    appendScriptCommands(&script,
                         CaptureRules::uninstall(mode, options, Backend::Nftables));
    script += QStringLiteral(
        "if nft list table inet xray_capture >/dev/null 2>&1; then\n"
        "  echo 'nft table remained after uninstall'\n"
        "  exit 1\n"
        "fi\n");
    if (mode == Mode::Tproxy) {
        script += QStringLiteral(
            "if ip rule show | grep -q 'fwmark 0x1f3'; then\n"
            "  echo 'policy routing rule remained after uninstall'\n"
            "  exit 1\n"
            "fi\n");
    }
    return script;
}

QString nftRulesetFile(QTemporaryDir &dir, Mode mode, const CaptureMode::Options &options)
{
    const QString path = dir.filePath(QStringLiteral("ruleset.nft"));
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate))
        return QString();
    file.write(CaptureRules::nftRuleset(mode, options).toUtf8());
    file.close();
    return path;
}

} // namespace

class CaptureNamespaceSmokeTest : public QObject
{
    Q_OBJECT

private slots:
    void tproxyNftLoadsAndUnloadsInIsolatedNetns()
    {
        if (!unshareAvailable())
            QSKIP("unshare -rn is unavailable in this environment");

        const CaptureMode::Options options = smokeOptions();
        QVERIFY2(CaptureMode::validateOptions(Mode::Tproxy, options) == CaptureMode::ErrorCode::None,
                 "smoke options must be valid");
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString rulesetPath = nftRulesetFile(dir, Mode::Tproxy, options);
        QVERIFY(!rulesetPath.isEmpty());

        const QString script = nftScript(rulesetPath, Mode::Tproxy, options,
                                         QStringLiteral("tproxy"), QString());
        verifyScriptSucceeded(runInIsolatedNetns(script));
    }

    void tproxyIptablesLoadsAndUnloadsInIsolatedNetns()
    {
        if (!unshareAvailable())
            QSKIP("unshare -rn is unavailable in this environment");

        const CaptureMode::Options options = smokeOptions();
        QVERIFY2(CaptureMode::validateOptions(Mode::Tproxy, options) == CaptureMode::ErrorCode::None,
                 "smoke options must be valid");
        const QString capturePort = QString::number(CaptureMode::effectiveCapturePort(options));

        QString script;
        script += QStringLiteral("set -eu\n");
        script += QStringLiteral("ip link set lo up\n");
        appendScriptCommands(&script,
                             CaptureRules::install(Mode::Tproxy, options, Backend::Iptables));
        script += QStringLiteral(
            "iptables -w 5 -t mangle -S XRAYA_TPROXY | grep -q -- %1\n"
            "ip6tables -w 5 -t mangle -S XRAYA_TPROXY | grep -q -- %1\n"
            "iptables -w 5 -t mangle -S XRAYA_TPROXY_OUT | grep -q '0x1f3b'\n"
            "ip rule show | grep -q 'fwmark 0x1f3b'\n")
                      .arg(shellQuote(QStringLiteral("--on-port ") + capturePort));
        appendScriptCommands(&script,
                             CaptureRules::uninstall(Mode::Tproxy, options, Backend::Iptables));
        script += QStringLiteral(
            "if iptables -w 5 -t mangle -S XRAYA_TPROXY >/dev/null 2>&1; then\n"
            "  echo 'iptables chain remained after uninstall'\n"
            "  exit 1\n"
            "fi\n"
            "if ip6tables -w 5 -t mangle -S XRAYA_TPROXY >/dev/null 2>&1; then\n"
            "  echo 'ip6tables chain remained after uninstall'\n"
            "  exit 1\n"
            "fi\n"
            "if ip rule show | grep -q 'fwmark 0x1f3'; then\n"
            "  echo 'policy routing rule remained after uninstall'\n"
            "  exit 1\n"
            "fi\n");
        verifyScriptSucceeded(runInIsolatedNetns(script));
    }

    void redirectNftLoadsAndUnloadsInIsolatedNetns()
    {
        if (!unshareAvailable())
            QSKIP("unshare -rn is unavailable in this environment");

        const CaptureMode::Options options = smokeOptions();
        QVERIFY2(CaptureMode::validateOptions(Mode::Redirect, options)
                     == CaptureMode::ErrorCode::None,
                 "smoke options must be valid");
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString rulesetPath = nftRulesetFile(dir, Mode::Redirect, options);
        QVERIFY(!rulesetPath.isEmpty());

        const QString script = nftScript(rulesetPath, Mode::Redirect, options,
                                         QStringLiteral("redirect to :"), QStringLiteral("tproxy"));
        verifyScriptSucceeded(runInIsolatedNetns(script));
    }

    void redirectIptablesLoadsAndUnloadsInIsolatedNetns()
    {
        if (!unshareAvailable())
            QSKIP("unshare -rn is unavailable in this environment");

        const CaptureMode::Options options = smokeOptions();
        QVERIFY2(CaptureMode::validateOptions(Mode::Redirect, options)
                     == CaptureMode::ErrorCode::None,
                 "smoke options must be valid");

        QString script;
        script += QStringLiteral("set -eu\n");
        script += QStringLiteral("ip link set lo up\n");
        appendScriptCommands(&script,
                             CaptureRules::install(Mode::Redirect, options, Backend::Iptables));
        script += QStringLiteral(
            "iptables -w 5 -t nat -S XRAYA_REDIRECT | grep -q 'REDIRECT'\n"
            "iptables -w 5 -t filter -S XRAYA_REJECT | grep -q 'REJECT'\n");
        appendScriptCommands(&script,
                             CaptureRules::uninstall(Mode::Redirect, options, Backend::Iptables));
        script += QStringLiteral(
            "if iptables -w 5 -t nat -S XRAYA_REDIRECT >/dev/null 2>&1; then\n"
            "  echo 'iptables nat chain remained after uninstall'\n"
            "  exit 1\n"
            "fi\n"
            "if iptables -w 5 -t filter -S XRAYA_REJECT >/dev/null 2>&1; then\n"
            "  echo 'iptables filter chain remained after uninstall'\n"
            "  exit 1\n"
            "fi\n");
        verifyScriptSucceeded(runInIsolatedNetns(script));
    }

    void tunRealXrayCreatesAndCleansInterfaceInIsolatedNetns()
    {
        if (!unshareAvailable())
            QSKIP("unshare -rn is unavailable in this environment");
        if (!QFile::exists(QStringLiteral("/usr/bin/xray")))
            QSKIP("real /usr/bin/xray is unavailable in this environment");

        QString script;
        script += QStringLiteral(R"SH(
set -eu
ip link set lo up
cfg=$(mktemp "$(dirname "$0")/xraya-tun-smoke.XXXXXX.json")
log=$(mktemp "$(dirname "$0")/xraya-tun-log.XXXXXX")
pid=
cleanup() {
  if [ -n "${pid:-}" ] && kill -0 "$pid" 2>/dev/null; then
    kill -TERM "$pid" 2>/dev/null || true
    for i in $(seq 1 50); do
      kill -0 "$pid" 2>/dev/null || break
      sleep 0.1
    done
    if kill -0 "$pid" 2>/dev/null; then
      kill -KILL "$pid" 2>/dev/null || true
    fi
  fi
  if [ -n "${pid:-}" ]; then
    wait "$pid" 2>/dev/null || true
  fi
  rm -f "$cfg" "$log"
}
trap cleanup EXIT
cat >"$cfg" <<'JSON'
{
  "log": {"loglevel": "warning"},
  "inbounds": [
    {"tag":"socks","protocol":"socks","listen":"127.0.0.1","port":20808,
     "settings":{"udp":true}},
    {"tag":"http","protocol":"http","listen":"127.0.0.1","port":20809},
    {"tag":"tun-in","protocol":"tun","settings":{
      "name":"xraya-tun","MTU":1500,"gateway":["198.18.0.1/15"],
      "dns":["198.18.0.2"],"autoRoute":true,
      "autoSystemRoutingTable":["0.0.0.0/0","::/0"],
      "autoOutboundsInterface":"auto",
      "autoSystemDnsToGateway":false,
      "strictRoute":false,"stack":"gvisor"}}
  ],
  "outbounds": [{"tag":"direct","protocol":"freedom","settings":{}}],
  "routing": {"domainStrategy":"AsIs","rules":[]}
}
JSON
/usr/bin/xray -test -c "$cfg" >"$log" 2>&1
/usr/bin/xray run -c "$cfg" >>"$log" 2>&1 &
pid=$!
ready=0
for i in $(seq 1 100); do
  if ip link show xraya-tun >/dev/null 2>&1; then
    ready=1
    break
  fi
  if ! kill -0 "$pid" 2>/dev/null; then
    break
  fi
  sleep 0.1
done
if [ "$ready" -ne 1 ]; then
  echo 'TUN interface did not become ready'
  cat "$log"
  exit 1
fi
ip route show | grep -q 'default dev xraya-tun'
kill -TERM "$pid"
for i in $(seq 1 50); do
  kill -0 "$pid" 2>/dev/null || break
  sleep 0.1
done
wait "$pid" 2>/dev/null || true
pid=
if ip link show xraya-tun >/dev/null 2>&1; then
  echo 'TUN interface remained after xray exit'
  exit 1
fi
if ip route show | grep -q 'xraya-tun'; then
  echo 'TUN route remained after xray exit'
  exit 1
fi
echo TUN_TEST_OK
)SH");
        const ScriptResult result = runInIsolatedNetns(script);
        verifyScriptSucceeded(result);
        QVERIFY2(result.output.contains(QStringLiteral("TUN_TEST_OK")),
                 qPrintable(result.output));
    }
};

XRAYA_REGISTER_TEST(CaptureNamespaceSmokeTest)

#include "test_capture_namespace.moc"
