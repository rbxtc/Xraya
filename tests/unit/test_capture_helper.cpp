
#include "CaptureIpc.h"
#include "CaptureMode.h"
#include "ConfigBuilder.h"
#include "Helper.h"
#include "Profile.h"

#include "test_registry.h"

#include <QtTest>

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonArray>
#include <QJsonObject>
#include <QJsonValue>
#include <QList>
#include <QLocalServer>
#include <QLocalSocket>
#include <QPointer>
#include <QProcess>
#include <QString>
#include <QStringList>
#include <QHostAddress>
#include <QTcpServer>
#include <QTemporaryDir>

#include <QSocketNotifier>
#include <QScopeGuard>
#include <QTcpSocket>
#include <grp.h>
#include <sched.h>
#include <fcntl.h>
#include <pwd.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <unistd.h>

namespace {

CaptureMode::Options makeOptions()
{
    CaptureMode::Options options;
    options.capturePort = 23456;
    options.socksPort = 20808;
    options.httpPort = 20809;
    options.apiPort = 20085;
    options.xrayPath = QStringLiteral("/usr/bin/xray");
    options.mark = 12345;
    options.tproxyMark = 23456;
    options.routeTable = 8888;
    options.tunDevice = QStringLiteral("tun9");
    options.tunMtu = 1400;
    options.tunGateway = QStringLiteral("198.19.0.1/15");
    options.tunAutoSystemRoutingTable = { QStringLiteral("0.0.0.0/0"),
                                          QStringLiteral("10.0.0.0/8"),
                                          QStringLiteral("::/0") };
    options.tunOutboundsInterface = QStringLiteral("eth0");
    options.tunSystemDnsToGateway = false;
    options.excludeCidrs = { QStringLiteral("203.0.113.0/24"),
                             QStringLiteral("2001:db8::/32") };
    options.redirectRejectQuic = false;
    options.redirectRejectAllUdp = true;
    return options;
}

bool currentUserInWheel()
{
    const struct group *wheel = ::getgrnam("wheel");
    if (wheel == nullptr)
        return false;
    const gid_t wheelGid = wheel->gr_gid;
    if (::getgid() == wheelGid || ::getegid() == wheelGid)
        return true;
    const struct passwd *pw = ::getpwuid(::getuid());
    if (pw == nullptr || pw->pw_name == nullptr)
        return false;
    QList<gid_t> groups;
    groups.resize(32);
    int ngroups = groups.size();
    for (int attempt = 0; attempt < 8; ++attempt) {
        const int result = ::getgrouplist(pw->pw_name, pw->pw_gid, groups.data(), &ngroups);
        if (result >= 0) {
            const int filled = (ngroups > 0 && ngroups <= groups.size()) ? ngroups : result;
            for (int i = 0; i < filled && i < groups.size(); ++i) {
                if (groups.at(i) == wheelGid)
                    return true;
            }
            return false;
        }
        if (ngroups <= 0 || ngroups > 65536)
            break;
        groups.resize(ngroups);
    }
    return false;
}

Profile makeHelperProfile()
{
    Profile p;
    p.id = QStringLiteral("11111111-2222-3333-4444-555555555555");
    p.subscriptionId = QStringLiteral("test-sub");
    p.name = QStringLiteral("helper-test-node");
    p.protocol = Protocol::Trojan;
    p.server = QStringLiteral("node.example.com");
    p.port = 443;
    p.credentialPw = QStringLiteral("mypassword");
    p.transport = Transport::Tcp;
    p.security = Security::Tls;
    p.sni = QStringLiteral("node.example.com");
    p.supported = true;
    return p;
}

quint16 pickFreeLocalPort()
{
    QTcpServer server;
    if (!server.listen(QHostAddress::LocalHost, 0))
        return 0;
    const quint16 port = server.serverPort();
    server.close();
    return port;
}

CaptureMode::Options makeEnableTunOptions()
{
    CaptureMode::Options options;
    options.capturePort = 0;
    const quint16 socks = pickFreeLocalPort();
    quint16 http = pickFreeLocalPort();
    if (http == socks)
        http = pickFreeLocalPort();
    options.socksPort = socks > 0 ? static_cast<int>(socks) : 43108;
    options.httpPort = http > 0 ? static_cast<int>(http) : 43109;
    options.apiPort = 43085;
    options.xrayPath = QStringLiteral("/usr/bin/xray");
    options.mark = CaptureMode::kDefaultMark;
    options.tproxyMark = CaptureMode::kDefaultTproxyMark;
    options.routeTable = CaptureMode::kDefaultRouteTable;
    options.tunDevice = QStringLiteral("xraya-tun");
    options.tunMtu = CaptureMode::kTunMtu;
    options.tunGateway = QStringLiteral("198.18.0.1/15");
    options.tunAutoSystemRoutingTable = { QStringLiteral("0.0.0.0/0"),
                                          QStringLiteral("::/0") };
    options.tunOutboundsInterface = QStringLiteral("auto");
    options.tunSystemDnsToGateway = true;
    options.redirectRejectQuic = true;
    options.redirectRejectAllUdp = false;
    options.backend = CaptureMode::Backend::Auto;
    return options;
}

QJsonObject makeEnableTunConfig(const CaptureMode::Options &options)
{
    BuildOptions builder;
    builder.socksPort = options.socksPort;
    builder.httpPort = options.httpPort;
    builder.apiPort = options.apiPort;
    builder.statsEnabled = false;
    builder.captureMode = static_cast<int>(CaptureMode::Mode::Tun);
    builder.capturePort = 0;
    builder.mark = options.mark;
    builder.tunDevice = options.tunDevice;
    builder.tunMtu = options.tunMtu;
    builder.tunGateway = options.tunGateway;
    builder.tunAutoSystemRoutingTable = options.tunAutoSystemRoutingTable;
    builder.tunOutboundsInterface = options.tunOutboundsInterface;
    builder.tunSystemDnsToGateway = options.tunSystemDnsToGateway;
    const BuildResult built = ConfigBuilder::build(makeHelperProfile(), builder);
    if (!built.ok)
        qWarning("helper fixture build failed: %s %s", qPrintable(built.errorCode),
                 qPrintable(built.errorDetail));
    return built.config;
}

bool writeExecutableScript(const QString &path, const QByteArray &body)
{
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate))
        return false;
    file.write(body);
    file.close();
    return QFile::setPermissions(path, QFileDevice::ReadOwner | QFileDevice::WriteOwner
                                           | QFileDevice::ExeOwner);
}

struct TestingOverridesReset {
    ~TestingOverridesReset() { Helper::clearTestingOverrides(); }
};

struct EnvironmentVariableGuard {
    EnvironmentVariableGuard(const char *name, const QByteArray &value)
        : m_name(name)
        , m_wasSet(qEnvironmentVariableIsSet(name))
        , m_previous(m_wasSet ? qgetenv(name) : QByteArray())
    {
        qputenv(m_name, value);
    }

    ~EnvironmentVariableGuard()
    {
        if (m_wasSet)
            qputenv(m_name, m_previous);
        else
            qunsetenv(m_name);
    }

    QByteArray m_name;
    bool m_wasSet = false;
    QByteArray m_previous;
};

struct HelperSocketClient {
    QLocalSocket socket;
    QByteArray buffer;
    QList<QJsonObject> frames;

    void pump()
    {
        buffer.append(socket.readAll());
        int newline = buffer.indexOf('\n');
        while (newline >= 0) {
            QJsonObject object;
            QString error;
            if (CaptureIpc::parseResponse(buffer.left(newline), &object, &error))
                frames.append(object);
            buffer.remove(0, newline + 1);
            newline = buffer.indexOf('\n');
        }
    }

    QJsonObject response(quint64 id) const
    {
        for (const QJsonObject &frame : frames) {
            if (frame.contains(QStringLiteral("event")))
                continue;
            if (static_cast<quint64>(frame.value(QStringLiteral("id")).toDouble()) == id)
                return frame;
        }
        return {};
    }

    QJsonObject event(const QString &name) const
    {
        for (const QJsonObject &frame : frames) {
            if (frame.value(QStringLiteral("event")).toString() == name)
                return frame;
        }
        return {};
    }

    QStringList logMessages() const
    {
        QStringList messages;
        for (const QJsonObject &frame : frames) {
            if (frame.value(QStringLiteral("event")).toString() == QLatin1String("log"))
                messages.append(frame.value(QStringLiteral("message")).toString());
        }
        return messages;
    }
};

} // namespace

class CaptureStateTest : public QObject
{
    Q_OBJECT

private slots:
    void fromOptionsJsonRoundTripPreservesEverything()
    {
        const CaptureMode::Options options = makeOptions();
        Helper::CaptureState state = Helper::CaptureState::fromOptions(
            options, CaptureMode::Mode::Tproxy, CaptureMode::Backend::Nftables, 23456);

        QCOMPARE(state.schemaVersion, 1);
        QCOMPARE(state.active, true);
        QCOMPARE(state.dirty, false);
        QCOMPARE(state.modeKey, QStringLiteral("tproxy"));
        QCOMPARE(state.modeValue, static_cast<int>(CaptureMode::Mode::Tproxy));
        QCOMPARE(state.backendKey, QStringLiteral("nft"));
        QCOMPARE(state.capturePort, 23456);
        QCOMPARE(state.mark, options.mark);
        QCOMPARE(state.tproxyMark, options.tproxyMark);
        QCOMPARE(state.routeTable, options.routeTable);
        QCOMPARE(state.tunDevice, options.tunDevice);
        QCOMPARE(state.tunMtu, options.tunMtu);
        QCOMPARE(state.tunGateway, options.tunGateway);
        QCOMPARE(state.tunAutoSystemRoutingTable, options.tunAutoSystemRoutingTable);
        QCOMPARE(state.tunOutboundsInterface, options.tunOutboundsInterface);
        QCOMPARE(state.tunSystemDnsToGateway, options.tunSystemDnsToGateway);
        QCOMPARE(state.socksPort, options.socksPort);
        QCOMPARE(state.httpPort, options.httpPort);
        QCOMPARE(state.apiPort, options.apiPort);
        QCOMPARE(state.excludeCidrs, options.excludeCidrs);
        QCOMPARE(state.redirectRejectQuic, options.redirectRejectQuic);
        QCOMPARE(state.redirectRejectAllUdp, options.redirectRejectAllUdp);
        QVERIFY(state.objects.contains(QStringLiteral("nft:inet xray_capture")));
        QVERIFY(state.objects.contains(QStringLiteral("iprule:0x1f3b/7994")));
        QVERIFY(state.objects.contains(QStringLiteral("iproute:7994")));
        QCOMPARE(state.configPath, QString::fromLatin1(CaptureMode::kRuntimeConfigPath));
        QCOMPARE(state.xrayPath, options.xrayPath);
        QVERIFY(state.helperPid > 0);
        QVERIFY(state.installedAt > 0);

        state.corePid = 4321;
        state.lastError = QStringLiteral("E-TEST");
        state.xrayDevice = 111;
        state.xrayInode = 222;

        const QJsonObject json = state.toJson();
        QVERIFY(json.value(QStringLiteral("active")).isBool());
        QVERIFY(json.value(QStringLiteral("dirty")).isBool());
        QVERIFY(json.value(QStringLiteral("mode")).isString());
        QVERIFY(json.value(QStringLiteral("backend")).isString());
        QVERIFY(json.value(QStringLiteral("capturePort")).isDouble());
        QVERIFY(json.value(QStringLiteral("tunAutoSystemRoutingTable")).isArray());
        QVERIFY(json.value(QStringLiteral("excludeCidrs")).isArray());
        QVERIFY(json.value(QStringLiteral("objects")).isArray());
        QCOMPARE(json.value(QStringLiteral("mode")).toString(), QStringLiteral("tproxy"));
        QCOMPARE(json.value(QStringLiteral("backend")).toString(), QStringLiteral("nft"));

        const Helper::CaptureState restored = Helper::CaptureState::fromJson(json);
        QCOMPARE(restored.schemaVersion, state.schemaVersion);
        QCOMPARE(restored.active, state.active);
        QCOMPARE(restored.dirty, state.dirty);
        QVERIFY(restored.rulesMayExist);
        auto previousState = json;
        previousState.remove(QStringLiteral("rulesMayExist"));
        QVERIFY(Helper::CaptureState::fromJson(previousState).rulesMayExist);
        previousState.insert(QStringLiteral("rulesMayExist"), false);
        QVERIFY(!Helper::CaptureState::fromJson(previousState).rulesMayExist);
        QCOMPARE(restored.modeKey, state.modeKey);
        QCOMPARE(restored.modeValue, state.modeValue);
        QCOMPARE(restored.backendKey, state.backendKey);
        QCOMPARE(restored.capturePort, state.capturePort);
        QCOMPARE(restored.mark, state.mark);
        QCOMPARE(restored.tproxyMark, state.tproxyMark);
        QCOMPARE(restored.routeTable, state.routeTable);
        QCOMPARE(restored.tunDevice, state.tunDevice);
        QCOMPARE(restored.tunMtu, state.tunMtu);
        QCOMPARE(restored.tunGateway, state.tunGateway);
        QCOMPARE(restored.tunAutoSystemRoutingTable, state.tunAutoSystemRoutingTable);
        QCOMPARE(restored.tunOutboundsInterface, state.tunOutboundsInterface);
        QCOMPARE(restored.tunSystemDnsToGateway, state.tunSystemDnsToGateway);
        QCOMPARE(restored.socksPort, state.socksPort);
        QCOMPARE(restored.httpPort, state.httpPort);
        QCOMPARE(restored.apiPort, state.apiPort);
        QCOMPARE(restored.excludeCidrs, state.excludeCidrs);
        QCOMPARE(restored.redirectRejectQuic, state.redirectRejectQuic);
        QCOMPARE(restored.redirectRejectAllUdp, state.redirectRejectAllUdp);
        QCOMPARE(restored.objects, state.objects);
        QCOMPARE(restored.configPath, state.configPath);
        QCOMPARE(restored.corePid, state.corePid);
        QCOMPARE(restored.helperPid, state.helperPid);
        QCOMPARE(restored.installedAt, state.installedAt);
        QCOMPARE(restored.lastError, state.lastError);
        QCOMPARE(restored.xrayPath, state.xrayPath);
        QCOMPARE(restored.xrayDevice, state.xrayDevice);
        QCOMPARE(restored.xrayInode, state.xrayInode);
        QCOMPARE(restored.toJson(), state.toJson());

        const CaptureMode::Options optionsBack = restored.toOptions();
        QCOMPARE(optionsBack.capturePort, options.capturePort);
        QCOMPARE(optionsBack.socksPort, options.socksPort);
        QCOMPARE(optionsBack.httpPort, options.httpPort);
        QCOMPARE(optionsBack.apiPort, options.apiPort);
        QCOMPARE(optionsBack.xrayPath, options.xrayPath);
        QCOMPARE(optionsBack.mark, options.mark);
        QCOMPARE(optionsBack.tproxyMark, options.tproxyMark);
        QCOMPARE(optionsBack.routeTable, options.routeTable);
        QCOMPARE(optionsBack.tunDevice, options.tunDevice);
        QCOMPARE(optionsBack.tunMtu, options.tunMtu);
        QCOMPARE(optionsBack.tunGateway, options.tunGateway);
        QCOMPARE(optionsBack.tunAutoSystemRoutingTable, options.tunAutoSystemRoutingTable);
        QCOMPARE(optionsBack.tunOutboundsInterface, options.tunOutboundsInterface);
        QCOMPARE(optionsBack.tunSystemDnsToGateway, options.tunSystemDnsToGateway);
        QCOMPARE(optionsBack.excludeCidrs, options.excludeCidrs);
        QCOMPARE(optionsBack.redirectRejectQuic, options.redirectRejectQuic);
        QCOMPARE(optionsBack.redirectRejectAllUdp, options.redirectRejectAllUdp);
    }

    void modeObjectsAndDefaultsAreCorrect()
    {
        const CaptureMode::Options options = makeOptions();
        const Helper::CaptureState redirect = Helper::CaptureState::fromOptions(
            options, CaptureMode::Mode::Redirect, CaptureMode::Backend::Iptables, 26000);
        QCOMPARE(redirect.modeKey, QStringLiteral("redirect"));
        QCOMPARE(redirect.backendKey, QStringLiteral("iptables"));
        QVERIFY(redirect.objects.contains(QStringLiteral("ipt:nat:XRAYA_REDIRECT")));
        QVERIFY(redirect.objects.contains(QStringLiteral("ipt:filter:XRAYA_REJECT")));
        QVERIFY(redirect.objects.contains(QStringLiteral("ipt6:filter:XRAYA_REJECT6")));
        for (const QString &object : redirect.objects) {
            QVERIFY(!object.startsWith(QStringLiteral("iprule:")));
            QVERIFY(!object.startsWith(QStringLiteral("iproute:")));
        }

        const Helper::CaptureState tun = Helper::CaptureState::fromOptions(
            options, CaptureMode::Mode::Tun, CaptureMode::Backend::None, 0);
        QCOMPARE(tun.modeKey, QStringLiteral("tun"));
        QCOMPARE(tun.backendKey, QStringLiteral("none"));
        QVERIFY(tun.objects.isEmpty());

        const Helper::CaptureState defaults = Helper::CaptureState::fromJson(QJsonObject());
        QCOMPARE(defaults.schemaVersion, 1);
        QCOMPARE(defaults.active, false);
        QCOMPARE(defaults.dirty, false);
        QCOMPARE(defaults.backendKey, QStringLiteral("none"));
        QCOMPARE(defaults.mark, CaptureMode::kDefaultMark);
        QCOMPARE(defaults.tproxyMark, CaptureMode::kDefaultTproxyMark);
        QCOMPARE(defaults.routeTable, CaptureMode::kDefaultRouteTable);
        QCOMPARE(defaults.tunMtu, CaptureMode::kTunMtu);
        QCOMPARE(defaults.tunGateway, QStringLiteral("198.18.0.1/15"));
        QCOMPARE(defaults.tunOutboundsInterface, QStringLiteral("auto"));
        QCOMPARE(defaults.tunSystemDnsToGateway, true);
        QCOMPARE(defaults.socksPort, 10808);
        QCOMPARE(defaults.httpPort, 10809);
        QCOMPARE(defaults.apiPort, 10085);
        QCOMPARE(defaults.redirectRejectQuic, true);
        QCOMPARE(defaults.redirectRejectAllUdp, false);
        QCOMPARE(defaults.toOptions().tunDevice, QStringLiteral("xraya-tun"));
    }

    void stateFileWriteReadPermissionsAndCorruption()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString statePath = dir.filePath(QStringLiteral("capture-state.json"));

        const CaptureMode::Options options = makeOptions();
        Helper::CaptureState state = Helper::CaptureState::fromOptions(
            options, CaptureMode::Mode::Tproxy, CaptureMode::Backend::Nftables, 23456);
        state.corePid = 9876;

        QString error;
        QVERIFY2(Helper::writeStateFile(statePath, state, &error), qPrintable(error));
        QVERIFY(QFileInfo::exists(statePath));
        QVERIFY2(!QFileInfo::exists(statePath + QStringLiteral(".tmp")),
                 "Atomic write must not leave a .tmp file behind");

        struct stat st{};
        QCOMPARE(::stat(QFile::encodeName(statePath).constData(), &st), 0);
        QVERIFY2((st.st_mode & 0077) == 0,
                 qPrintable(QStringLiteral("State file is accessible to group/other: %1")
                                .arg(static_cast<uint>(st.st_mode & 0777), 0, 8)));
        QVERIFY2((st.st_mode & 0600) == 0600,
                 qPrintable(QStringLiteral("State file mode is not 0600: %1")
                                .arg(static_cast<uint>(st.st_mode & 0777), 0, 8)));
        const QFile::Permissions perms = QFileInfo(statePath).permissions();
        QVERIFY(perms.testFlag(QFileDevice::ReadOwner));
        QVERIFY(perms.testFlag(QFileDevice::WriteOwner));
        QVERIFY(!perms.testFlag(QFileDevice::ReadGroup));
        QVERIFY(!perms.testFlag(QFileDevice::WriteGroup));
        QVERIFY(!perms.testFlag(QFileDevice::ReadOther));
        QVERIFY(!perms.testFlag(QFileDevice::WriteOther));

        Helper::CaptureState readBack;
        error.clear();
        QVERIFY2(Helper::readStateFile(statePath, &readBack, &error), qPrintable(error));
        QCOMPARE(readBack.toJson(), state.toJson());
        QCOMPARE(readBack.capturePort, 23456);
        QCOMPARE(readBack.corePid, 9876);
        QCOMPARE(readBack.tunAutoSystemRoutingTable, options.tunAutoSystemRoutingTable);
        QCOMPARE(readBack.excludeCidrs, options.excludeCidrs);
        QCOMPARE(readBack.redirectRejectAllUdp, true);

        // Overwriting must atomically replace the old content.
        Helper::CaptureState state2 = state;
        state2.capturePort = 33333;
        state2.dirty = true;
        error.clear();
        QVERIFY2(Helper::writeStateFile(statePath, state2, &error), qPrintable(error));
        QVERIFY(!QFileInfo::exists(statePath + QStringLiteral(".tmp")));
        error.clear();
        QVERIFY2(Helper::readStateFile(statePath, &readBack, &error), qPrintable(error));
        QCOMPARE(readBack.capturePort, 33333);
        QCOMPARE(readBack.dirty, true);

        // Corrupt/non-object JSON must fail with a reason.
        {
            QFile file(statePath);
            QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Truncate));
            file.write("{ this is not json");
            file.close();
            QString readError;
            Helper::CaptureState broken;
            QVERIFY(!Helper::readStateFile(statePath, &broken, &readError));
            QVERIFY(!readError.isEmpty());
        }
        for (const QByteArray &nonObject :
             { QByteArray("[]"), QByteArray("null"), QByteArray("\"text\"") }) {
            QFile file(statePath);
            QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Truncate));
            file.write(nonObject);
            file.close();
            QString readError;
            Helper::CaptureState broken;
            QVERIFY2(!Helper::readStateFile(statePath, &broken, &readError),
                     qPrintable(QStringLiteral("Non-object JSON must be rejected: %1")
                                    .arg(QString::fromUtf8(nonObject))));
            QVERIFY(!readError.isEmpty());
        }

        {
            QString missingError;
            Helper::CaptureState missing;
            QVERIFY(!Helper::readStateFile(dir.filePath(QStringLiteral("missing.json")), &missing,
                                           &missingError));
            QVERIFY(!missingError.isEmpty());
        }
        {
            QString writeError;
            QVERIFY2(!Helper::writeStateFile(dir.filePath(QStringLiteral("no-such-dir/state.json")),
                                             state, &writeError),
                     "Writing to a missing directory must fail");
            QVERIFY(!writeError.isEmpty());
        }

        QString removeError;
        QVERIFY2(Helper::removeStateFile(statePath, &removeError), qPrintable(removeError));
        QVERIFY(!QFileInfo::exists(statePath));
        QVERIFY2(Helper::removeStateFile(statePath, &removeError),
                 "Repeated removeStateFile must succeed idempotently");
        QVERIFY(Helper::removeStateFile(QString(), &removeError));
        QVERIFY(Helper::removeStateFile(dir.filePath(QStringLiteral("never-existed.json")),
                                        &removeError));
    }

    void ignoreFailureDoesNotSwallowRealErrors()
    {
        CaptureMode::Command failing;
        failing.argv = {QStringLiteral("false")};
        failing.ignoreFailure = true;
        QString failed;
        QString output;
        QVERIFY2(!Helper::runCommands({failing}, &failed, &output),
                 "ignoreFailure must only swallow idempotent missing-object errors, not real failures");
        QCOMPARE(failed, QStringLiteral("false"));
        QVERIFY(!output.isEmpty());
    }

    void ignoreFailureToleratesMissingIpRoute()
    {
        CaptureMode::Command missingRoute;
        missingRoute.argv = {QStringLiteral("/bin/sh"), QStringLiteral("-c"),
                             QStringLiteral("printf 'RTNETLINK answers: No such process\\n' >&2; exit 2")};
        missingRoute.ignoreFailure = true;
        QString failed;
        QString output;
        QVERIFY2(Helper::runCommands({missingRoute}, &failed, &output),
                 qPrintable(output));
    }
};

class XrayBinaryValidationTest : public QObject
{
    Q_OBJECT

private slots:
    void pathStringRejectsUnsafeInputs()
    {
        QString message;
        for (const QString &valid :
             { QStringLiteral("/usr/bin/xray"),
               QStringLiteral("/usr/local/bin/xray"),
               QStringLiteral("/usr/local/libexec/xray"),
               QStringLiteral("/opt/xraya/bin/xray") }) {
            message.clear();
            QVERIFY2(CaptureIpc::validateXrayPathString(valid, &message).isEmpty(),
                     qPrintable(QStringLiteral("Valid path rejected: %1 (%2)").arg(valid, message)));
        }

        const QStringList invalid = {
            QString(),
            QStringLiteral("xray"),
            QStringLiteral("./xray"),
            QStringLiteral("usr/bin/xray"),
            QStringLiteral("/usr/bin/../bin/xray"),
            QStringLiteral("/usr/bin/./xray"),
            QStringLiteral("/usr/bin/xray~"),
            QStringLiteral("~/xray"),
            QStringLiteral("/tmp/xray"),
            QStringLiteral("/usr/bin-evil/xray"),
            QStringLiteral("/usr/local/bin-evil/xray"),
        };
        for (const QString &path : invalid) {
            message.clear();
            const QString code = CaptureIpc::validateXrayPathString(path, &message);
            QVERIFY2(!code.isEmpty(),
                     qPrintable(QStringLiteral("Invalid path accepted: %1").arg(path)));
            QVERIFY2(!message.isEmpty(), "Rejecting a path must include a reason");
        }

        QString withNul = QStringLiteral("/usr/bin/xray");
        withNul.append(QChar(0));
        message.clear();
        QVERIFY(!CaptureIpc::validateXrayPathString(withNul, &message).isEmpty());
    }

    void binaryValidationRejectsRelativeWhitelistSymlinkAndNonRegular()
    {
        {
            const Helper::XrayBinary relative =
                Helper::validateXrayBinary(QStringLiteral("usr/bin/xray"));
            QVERIFY(!relative.ok);
            QCOMPARE(relative.errorCode, QString::fromLatin1(CaptureIpc::kErrParam));
            QVERIFY(!relative.message.isEmpty());
        }
        {
            const Helper::XrayBinary dotdot =
                Helper::validateXrayBinary(QStringLiteral("/usr/bin/../bin/xray"));
            QVERIFY(!dotdot.ok);
            QCOMPARE(dotdot.errorCode, QString::fromLatin1(CaptureIpc::kErrParam));
        }
        {
            const Helper::XrayBinary tmp =
                Helper::validateXrayBinary(QStringLiteral("/tmp/xray"));
            QVERIFY(!tmp.ok);
            QCOMPARE(tmp.errorCode, QString::fromLatin1(CaptureIpc::kErrParam));
        }
        {
            const Helper::XrayBinary evil =
                Helper::validateXrayBinary(QStringLiteral("/usr/bin-evil/xray"));
            QVERIFY(!evil.ok);
            QCOMPARE(evil.errorCode, QString::fromLatin1(CaptureIpc::kErrParam));
        }
        {
            const Helper::XrayBinary missing = Helper::validateXrayBinary(
                QStringLiteral("/usr/bin/xraya-no-such-binary-9f3c"));
            QVERIFY(!missing.ok);
            QCOMPARE(missing.errorCode, QString::fromLatin1(CaptureIpc::kErrCore));
            QVERIFY(!missing.message.isEmpty());
        }

        const QStringList whitelistDirs = {
            QStringLiteral("/usr/bin"),
            QStringLiteral("/usr/local/bin"),
            QStringLiteral("/usr/local/libexec"),
        };
        QString symlinkPath;
        QString directoryPath;
        for (const QString &dirPath : whitelistDirs) {
            QDir dir(dirPath);
            if (!dir.exists())
                continue;
            if (symlinkPath.isEmpty()) {
                const QFileInfoList entries = dir.entryInfoList(
                    QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden | QDir::System);
                for (const QFileInfo &entry : entries) {
                    if (entry.isSymLink()) {
                        symlinkPath = entry.absoluteFilePath();
                        break;
                    }
                }
            }
            if (directoryPath.isEmpty()) {
                const QFileInfoList entries = dir.entryInfoList(
                    QDir::Dirs | QDir::NoDotAndDotDot | QDir::Hidden | QDir::System);
                for (const QFileInfo &entry : entries) {
                    if (entry.isSymLink())
                        continue;
                    directoryPath = entry.absoluteFilePath();
                    break;
                }
            }
        }
        QVERIFY2(!symlinkPath.isEmpty(),
                 "No symlink sample in whitelisted dirs; cannot verify lstat symlink rejection");
        {
            const Helper::XrayBinary symlink = Helper::validateXrayBinary(symlinkPath);
            QVERIFY2(!symlink.ok,
                     qPrintable(QStringLiteral("Symlink must be rejected: %1").arg(symlinkPath)));
            QCOMPARE(symlink.errorCode, QString::fromLatin1(CaptureIpc::kErrParam));
            QVERIFY2(symlink.message.contains(QStringLiteral("symlink")),
                     qPrintable(symlink.message));
        }
        QVERIFY2(!directoryPath.isEmpty(),
                 "No subdirectory sample in whitelisted dirs; cannot verify non-regular rejection");
        {
            const Helper::XrayBinary directory = Helper::validateXrayBinary(directoryPath);
            QVERIFY2(!directory.ok,
                     qPrintable(QStringLiteral("Directory must be rejected: %1").arg(directoryPath)));
            QCOMPARE(directory.errorCode, QString::fromLatin1(CaptureIpc::kErrCore));
            QVERIFY2(directory.message.contains(QStringLiteral("regular file")),
                     qPrintable(directory.message));
        }
    }

    void realXrayBinaryValidatesWhenEligible()
    {
        const QString path = QStringLiteral("/usr/bin/xray");
        struct stat st{};
        if (::lstat(QFile::encodeName(path).constData(), &st) != 0)
            QSKIP("No /usr/bin/xray in this environment");
        const bool eligible = S_ISREG(st.st_mode) && !S_ISLNK(st.st_mode)
                              && st.st_uid == 0 && st.st_gid == 0
                              && (st.st_mode & 022) == 0 && (st.st_mode & 0111) != 0;
        if (!eligible)
            QSKIP("/usr/bin/xray exists but is not root:root, non-writable and executable; skipping positive check");

        const Helper::XrayBinary binary = Helper::validateXrayBinary(path);
        QVERIFY2(binary.ok, qPrintable(binary.errorCode + QStringLiteral(": ")
                                           + binary.message));
        QCOMPARE(binary.canonicalPath, QFileInfo(path).canonicalFilePath());
        QVERIFY(binary.device != 0);
        QVERIFY(binary.inode != 0);
        QVERIFY(binary.errorCode.isEmpty());
    }

    void validatedFdExecutesViaProcSelfFd()
    {
        const QString path = QStringLiteral("/usr/bin/xray");
        struct stat st{};
        if (::lstat(QFile::encodeName(path).constData(), &st) != 0)
            QSKIP("No /usr/bin/xray in this environment");
        const bool eligible = S_ISREG(st.st_mode) && !S_ISLNK(st.st_mode)
                              && st.st_uid == 0 && st.st_gid == 0
                              && (st.st_mode & 022) == 0 && (st.st_mode & 0111) != 0;
        if (!eligible)
            QSKIP("/usr/bin/xray cannot be used for the exec binding test");

        Helper::XrayBinary binary = Helper::validateXrayBinary(path);
        QVERIFY2(binary.ok, qPrintable(binary.errorCode + QStringLiteral(": ")
                                           + binary.message));
        QVERIFY(binary.fd >= 0);

        const int fd = binary.fd;
        QProcess process;
        process.setProgram(QStringLiteral("/proc/self/fd/%1").arg(fd));
        process.setArguments({QStringLiteral("version")});
        process.setChildProcessModifier([fd]() {
            ::setsid();
            const int flags = ::fcntl(fd, F_GETFD);
            if (flags >= 0)
                ::fcntl(fd, F_SETFD, flags & ~FD_CLOEXEC);
        });
        process.start();
        QVERIFY2(process.waitForStarted(5000), qPrintable(process.errorString()));
        QVERIFY2(process.waitForFinished(5000), qPrintable(process.errorString()));
        QCOMPARE(process.exitStatus(), QProcess::NormalExit);
        QCOMPARE(process.exitCode(), 0);
        const QByteArray output = process.readAllStandardOutput()
                                  + process.readAllStandardError();
        QVERIFY2(output.contains("Xray"), output.constData());
    }
};

class PeerValidationTest : public QObject
{
    Q_OBJECT

private slots:
    void socketPairPeerCredentialsAreChecked()
    {
        int fds[2] = { -1, -1 };
        QCOMPARE(::socketpair(AF_UNIX, SOCK_STREAM, 0, fds), 0);
        const Helper::PeerIdentity peer = Helper::validatePeer(fds[0]);
        ::close(fds[0]);
        ::close(fds[1]);

        if (::getuid() == 0) {
            QVERIFY(!peer.ok);
            QCOMPARE(peer.errorCode, QString::fromLatin1(CaptureIpc::kErrPeer));
        } else if (currentUserInWheel()) {
            QVERIFY2(peer.ok, qPrintable(peer.errorCode + QStringLiteral(": ")
                                             + peer.message));
            QCOMPARE(static_cast<pid_t>(peer.pid), ::getpid());
            QCOMPARE(peer.uid, static_cast<quint32>(::getuid()));
        } else {
            QVERIFY(!peer.ok);
            QCOMPARE(peer.errorCode, QString::fromLatin1(CaptureIpc::kErrPeerGroup));
            QVERIFY(!peer.message.isEmpty());
        }
    }

    void invalidDescriptorIsRejected()
    {
        const Helper::PeerIdentity peer = Helper::validatePeer(-1);
        QVERIFY(!peer.ok);
        QCOMPARE(peer.errorCode, QString::fromLatin1(CaptureIpc::kErrPeer));
        QVERIFY(!peer.message.isEmpty());
    }
};

class HelperLifecycleTest : public QObject
{
    Q_OBJECT

private slots:
    void timeoutsFitWithinClientEnableBudget()
    {
        QVERIFY(Helper::kCoreTestTimeoutMs + Helper::kCoreReadyTimeoutMs
                <= CaptureMode::kEnableTimeoutMs);
        QVERIFY(Helper::kCoreTestTimeoutMs + Helper::kCoreReadyTimeoutMs <= 25000);
    }

    void systemdSocketPathSurvivesHelperExit()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString socketPath = dir.filePath(QStringLiteral("capture.sock"));
        const QString statePath = dir.filePath(QStringLiteral("capture-state.json"));

        QLocalServer supervisor;
        QVERIFY2(supervisor.listen(socketPath), qPrintable(supervisor.errorString()));
        // Simulate the supervisor handing off the listener without accepting.
        for (auto *notifier : supervisor.findChildren<QSocketNotifier *>())
            notifier->setEnabled(false);
        struct stat before{};
        QCOMPARE(::stat(QFile::encodeName(socketPath).constData(), &before), 0);
        const int inheritedFd =
            ::dup(static_cast<int>(supervisor.socketDescriptor()));
        QVERIFY(inheritedFd >= 0);

        TestingOverridesReset resetGuard;
        Helper::TestingOverrides overrides;
        overrides.runtimeConfigPath = dir.filePath(QStringLiteral("runtime-config.json"));
        overrides.rulesetPath = dir.filePath(QStringLiteral("ruleset.nft"));
        overrides.systemdListenFd = inheritedFd;
        Helper::setTestingOverrides(overrides);

        {
            CaptureHelper helper(socketPath, statePath);
            QString error;
            QVERIFY2(helper.listen(&error), qPrintable(error));

            QLocalSocket first;
            first.connectToServer(socketPath);
            QVERIFY2(first.waitForConnected(1000), qPrintable(first.errorString()));
            first.write(CaptureIpc::encodeFrame(
                CaptureIpc::buildSimpleRequest(7, QStringLiteral("hello"))));
            first.flush();
            QTRY_VERIFY_WITH_TIMEOUT(first.canReadLine(), 2000);
            QJsonObject reply;
            QVERIFY2(CaptureIpc::parseResponse(first.readLine(), &reply, &error), qPrintable(error));
            if (::getuid() != 0 && currentUserInWheel()) {
                QCOMPARE(reply.value("id").toInt(), 7);
                QVERIFY(reply.value("ok").toBool());
            } else {
                QVERIFY(!reply.value("ok").toBool(true));
                QVERIFY(reply.contains("error"));
            }
            first.abort();
        }

        errno = 0;
        QCOMPARE(::fcntl(inheritedFd, F_GETFD), -1);
        QCOMPARE(errno, EBADF);
        QVERIFY2(QFileInfo::exists(socketPath),
                 "systemd-owned socket pathname must survive helper exit");
        struct stat after{};
        QCOMPARE(::stat(QFile::encodeName(socketPath).constData(), &after), 0);
        QCOMPARE(after.st_ino, before.st_ino);
        QCOMPARE(after.st_dev, before.st_dev);

        QLocalSocket retry;
        retry.connectToServer(socketPath);
        QVERIFY2(retry.waitForConnected(1000), qPrintable(retry.errorString()));
        retry.abort();
    }

    void helloAndStatusReportVersionAndDirtyState()
    {
        if (!currentUserInWheel() || ::getuid() == 0)
            QSKIP("Helper peer validation requires an unprivileged wheel user");

        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        TestingOverridesReset resetGuard;
        Helper::TestingOverrides overrides;
        overrides.runtimeConfigPath = dir.filePath(QStringLiteral("runtime-config.json"));
        overrides.rulesetPath = dir.filePath(QStringLiteral("ruleset.nft"));
        Helper::setTestingOverrides(overrides);

        CaptureHelper helper(dir.filePath(QStringLiteral("capture.sock")),
                             dir.filePath(QStringLiteral("state.json")));
        QString error;
        QVERIFY2(helper.listen(&error), qPrintable(error));

        HelperSocketClient client;
        client.socket.connectToServer(helper.socketPath());
        QTRY_COMPARE_WITH_TIMEOUT(client.socket.state(), QLocalSocket::ConnectedState, 2000);

        client.socket.write(CaptureIpc::encodeFrame(
            CaptureIpc::buildSimpleRequest(10, QStringLiteral("hello"))));
        client.socket.flush();
        auto hasResponse = [&client](quint64 id) {
            client.pump();
            return !client.response(id).isEmpty();
        };
        QTRY_VERIFY_WITH_TIMEOUT(hasResponse(10), 2000);
        const QJsonObject hello = client.response(10);
        QVERIFY(hello.value(QStringLiteral("ok")).toBool());
        QCOMPARE(hello.value(QStringLiteral("v")).toInt(), CaptureMode::kProtocolVersion);
        QCOMPARE(hello.value(QStringLiteral("helperVersion")).toString(),
                 QStringLiteral(XRAYA_VERSION));
        QVERIFY(hello.value(QStringLiteral("dirty")).isBool());
        QCOMPARE(hello.value(QStringLiteral("dirty")).toBool(), false);
        QCOMPARE(hello.value(QStringLiteral("active")).toBool(), false);
        QCOMPARE(hello.value(QStringLiteral("state")).toString(),
                 QStringLiteral("disconnected"));

        client.socket.write(CaptureIpc::encodeFrame(
            CaptureIpc::buildSimpleRequest(11, QStringLiteral("status"))));
        client.socket.flush();
        QTRY_VERIFY_WITH_TIMEOUT(hasResponse(11), 2000);
        const QJsonObject status = client.response(11);
        QVERIFY(status.value(QStringLiteral("ok")).toBool());
        QCOMPARE(status.value(QStringLiteral("v")).toInt(), CaptureMode::kProtocolVersion);
        QCOMPARE(status.value(QStringLiteral("helperVersion")).toString(),
                 QStringLiteral(XRAYA_VERSION));
        QVERIFY(status.value(QStringLiteral("dirty")).isBool());
        QCOMPARE(status.value(QStringLiteral("dirty")).toBool(), false);

        client.socket.disconnectFromServer();
    }

    void helloReportsDirtyStateRetainedAfterFailedCleanup()
    {
        if (!currentUserInWheel() || ::getuid() == 0)
            QSKIP("Helper peer validation requires an unprivileged wheel user");

        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString statePath = dir.filePath(QStringLiteral("state.json"));
        const QString blockedConfigPath = dir.filePath(QStringLiteral("runtime-config-dir"));
        QVERIFY(QDir().mkpath(blockedConfigPath));
        QFile blocker(QDir(blockedConfigPath).filePath(QStringLiteral("keep")));
        QVERIFY(blocker.open(QIODevice::WriteOnly));
        blocker.close();

        Helper::CaptureState dirtyState;
        dirtyState.schemaVersion = 1;
        dirtyState.active = false;
        dirtyState.dirty = true;
        dirtyState.modeKey = QStringLiteral("tun");
        dirtyState.modeValue = static_cast<int>(CaptureMode::Mode::Tun);
        dirtyState.helperPid = 0;
        dirtyState.corePid = 0;
        dirtyState.lastError = QString::fromLatin1(CaptureIpc::kErrRollback);
        QString writeError;
        QVERIFY2(Helper::writeStateFile(statePath, dirtyState, &writeError),
                 qPrintable(writeError));

        TestingOverridesReset resetGuard;
        Helper::TestingOverrides overrides;
        overrides.runtimeConfigPath = blockedConfigPath;
        overrides.rulesetPath = dir.filePath(QStringLiteral("ruleset.nft"));
        Helper::setTestingOverrides(overrides);

        CaptureHelper helper(dir.filePath(QStringLiteral("capture.sock")), statePath);
        QString prepareError;
        QVERIFY(helper.prepare(&prepareError));
        QVERIFY2(QFileInfo::exists(statePath),
                 "failed cleanup must retain the dirty state file");
        QVERIFY2(helper.listen(&prepareError), qPrintable(prepareError));

        HelperSocketClient client;
        client.socket.connectToServer(helper.socketPath());
        QTRY_COMPARE_WITH_TIMEOUT(client.socket.state(), QLocalSocket::ConnectedState, 2000);
        client.socket.write(CaptureIpc::encodeFrame(
            CaptureIpc::buildSimpleRequest(20, QStringLiteral("hello"))));
        client.socket.flush();

        auto hasHello = [&client]() {
            client.pump();
            return !client.response(20).isEmpty();
        };
        QTRY_VERIFY_WITH_TIMEOUT(hasHello(), 2000);
        const QJsonObject hello = client.response(20);
        QVERIFY(hello.value(QStringLiteral("ok")).toBool());
        QCOMPARE(hello.value(QStringLiteral("dirty")).toBool(), true);
        QCOMPARE(hello.value(QStringLiteral("active")).toBool(), false);
        QCOMPARE(hello.value(QStringLiteral("state")).toString(), QStringLiteral("failed"));
        QCOMPARE(hello.value(QStringLiteral("lastError")).toString(),
                 QString::fromLatin1(CaptureIpc::kErrRollback));
        const auto sendBye = [&client](quint64 id) {
            client.socket.write(CaptureIpc::encodeFrame(
                CaptureIpc::buildSimpleRequest(id, QStringLiteral("bye"))));
            client.socket.flush();
        };
        const auto received = [&client](quint64 id) {
            client.pump();
            return !client.response(id).isEmpty();
        };
        sendBye(21);
        QTRY_VERIFY_WITH_TIMEOUT(received(21), 2000);
        const auto reply = client.response(21);
        QVERIFY(!reply.value(QStringLiteral("ok")).toBool(true));
        QCOMPARE(reply.value(QStringLiteral("error")).toObject().value(QStringLiteral("code")).toString(),
                 QString::fromLatin1(CaptureIpc::kErrRollback));
        QVERIFY(QFileInfo::exists(statePath));
        QCOMPARE(client.socket.state(), QLocalSocket::ConnectedState);
        QVERIFY(blocker.remove());
        QVERIFY(QDir().rmdir(blockedConfigPath));
        sendBye(22);
        QTRY_VERIFY_WITH_TIMEOUT(received(22), 2000);
        QVERIFY(client.response(22).value(QStringLiteral("ok")).toBool());
        QTRY_COMPARE_WITH_TIMEOUT(client.socket.state(), QLocalSocket::UnconnectedState, 2000);
        QVERIFY(!QFileInfo::exists(statePath));
        client.socket.disconnectFromServer();
    }

    void startupFailureReleasesRuntimeFilesAndAllowsRetry()
    {
        if (!currentUserInWheel() || ::getuid() == 0)
            QSKIP("Helper peer validation requires an unprivileged wheel user");
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        TestingOverridesReset resetGuard;
        Helper::TestingOverrides overrides;
        overrides.runtimeConfigPath = dir.filePath(QStringLiteral("runtime-config.json"));
        overrides.rulesetPath = dir.filePath(QStringLiteral("ruleset.nft"));
        overrides.xrayExecutable = dir.filePath(QStringLiteral("early-exit.sh"));
        QVERIFY(writeExecutableScript(overrides.xrayExecutable,
            "#!/bin/sh\n[ \"$1\" = -test ] && exit 0\necho startup-failed >&2\nexit 23\n"));
        Helper::setTestingOverrides(overrides);
        CaptureHelper helper(dir.filePath(QStringLiteral("capture.sock")),
                             dir.filePath(QStringLiteral("state.json")));
        QString error;
        QVERIFY2(helper.listen(&error), qPrintable(error));
        HelperSocketClient client;
        client.socket.connectToServer(helper.socketPath());
        QTRY_COMPARE_WITH_TIMEOUT(client.socket.state(), QLocalSocket::ConnectedState, 2000);
        QTcpServer occupied;
        QVERIFY(occupied.listen(QHostAddress::LocalHost));
        auto options = makeEnableTunOptions();
        options.socksPort = occupied.serverPort();
        const auto config = makeEnableTunConfig(options);
        QVERIFY(!config.isEmpty());
        for (quint64 id : {51, 52}) {
            client.socket.write(CaptureIpc::encodeFrame(CaptureIpc::buildEnableRequest(
                id, CaptureMode::Mode::Tun, options, config)));
            client.socket.flush();
            QTRY_VERIFY_WITH_TIMEOUT((client.pump(), !client.response(id).isEmpty()), 5000);
            const auto reply = client.response(id);
            QVERIFY(!reply.value(QStringLiteral("ok")).toBool(true));
            const auto failure = reply.value(QStringLiteral("error")).toObject();
            QCOMPARE(failure.value(QStringLiteral("code")).toString(),
                     QString::fromLatin1(CaptureIpc::kErrCore));
            const auto message = failure.value(QStringLiteral("message")).toString();
            if (id == 51) {
                QVERIFY2(message.contains(QStringLiteral("already in use")), qPrintable(message));
                QVERIFY(!helper.findChild<QProcess *>());
                occupied.close();
            } else {
                QVERIFY2(message.contains(QStringLiteral("exitCode=23")), qPrintable(message));
                QVERIFY(message.contains(QStringLiteral("startup-failed")));
                auto *core = helper.findChild<QProcess *>();
                QVERIFY(core);
                QCOMPARE(core->state(), QProcess::NotRunning);
            }
            QVERIFY(client.event(QStringLiteral("ready")).isEmpty());
            QVERIFY(!QFileInfo::exists(overrides.runtimeConfigPath));
            QVERIFY(!QFileInfo::exists(overrides.rulesetPath));
            QVERIFY(!QFileInfo::exists(helper.statePath()));
        }
    }

    void transparentRulesFollowLiveCore_data()
    {
        QTest::addColumn<int>("modeValue");
        QTest::newRow("redirect") << int(CaptureMode::Redirect);
        QTest::newRow("tproxy") << int(CaptureMode::Tproxy);
    }

    void transparentRulesFollowLiveCore()
    {
        if (!currentUserInWheel() || ::getuid() == 0)
            QSKIP("Helper peer validation requires an unprivileged wheel user");
        if (!QFileInfo(QStringLiteral("/usr/bin/xray")).isExecutable())
            QSKIP("Real Xray is unavailable");
        const int previous = ::open("/proc/self/ns/net", O_RDONLY | O_CLOEXEC);
        QVERIFY(previous >= 0);
        if (::unshare(CLONE_NEWNET) != 0) {
            ::close(previous);
            QSKIP("A private user namespace with CAP_SYS_ADMIN is required");
        }
        const auto restore = qScopeGuard([previous] {
            if (::setns(previous, CLONE_NEWNET) != 0)
                qFatal("Cannot restore the test network namespace");
            ::close(previous);
        });
        QVERIFY(Helper::runCommand({"ip", "link", "set", "lo", "up"}).ok);
        const auto tables = [] { return Helper::runCommand({"nft", "list", "tables"}); };
        QVERIFY(tables().ok);
        QVERIFY(tables().output.isEmpty());
        QFETCH(int, modeValue);
        const auto mode = static_cast<CaptureMode::Mode>(modeValue);
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        TestingOverridesReset resetGuard;
        Helper::TestingOverrides overrides;
        overrides.runtimeConfigPath = dir.filePath(QStringLiteral("runtime-config.json"));
        overrides.rulesetPath = dir.filePath(QStringLiteral("ruleset.nft"));
        overrides.xrayExecutable = dir.filePath(QStringLiteral("check-before-listen.sh"));
        QVERIFY(writeExecutableScript(overrides.xrayExecutable,
            "#!/bin/sh\nset -eu\n"
            "if [ \"$1\" = run ]; then\n"
            "  tables=$(nft list tables)\n"
            "  if [ -n \"$tables\" ]; then echo premature-capture >&2; exit 24; fi\n"
            "fi\nexec /usr/bin/xray \"$@\"\n"));
        Helper::setTestingOverrides(overrides);
        CaptureHelper helper(dir.filePath(QStringLiteral("capture.sock")),
                             dir.filePath(QStringLiteral("state.json")));
        QString error;
        QVERIFY2(helper.listen(&error), qPrintable(error));
        HelperSocketClient client;
        client.socket.connectToServer(helper.socketPath());
        QTRY_COMPARE_WITH_TIMEOUT(client.socket.state(), QLocalSocket::ConnectedState, 2000);
        auto options = makeEnableTunOptions();
        options.backend = CaptureMode::Backend::Nftables;
        options.capturePort = CaptureMode::effectiveCapturePort(options);
        BuildOptions builder;
        builder.socksPort = options.socksPort;
        builder.httpPort = options.httpPort;
        builder.apiPort = options.apiPort;
        builder.captureMode = modeValue;
        builder.capturePort = options.capturePort;
        const auto built = ConfigBuilder::build(makeHelperProfile(), builder);
        QVERIFY2(built.ok, qPrintable(built.errorDetail));
        client.socket.write(CaptureIpc::encodeFrame(CaptureIpc::buildEnableRequest(
            60, mode, options, built.config)));
        client.socket.flush();
        QTRY_VERIFY_WITH_TIMEOUT((client.pump(), !client.response(60).isEmpty()), 15000);
        const auto reply = client.response(60);
        QVERIFY2(reply.value("ok").toBool(), qPrintable(reply.value("error").toObject().value("message").toString()));
        QVERIFY(tables().output.contains(QStringLiteral("inet xray_capture")));
        const auto rules = Helper::runCommand({"ip", "rule", "show"});
        QVERIFY(rules.ok);
        QCOMPARE(rules.output.contains("fwmark 0x1f3b"), mode == CaptureMode::Tproxy);
        const auto pid = reply.value("corePid").toInt();
        QVERIFY(pid > 0 && Helper::processAlive(pid));
        QTcpSocket socks;
        socks.connectToHost(QHostAddress::LocalHost, options.socksPort);
        QVERIFY(socks.waitForConnected(2000));
        QCOMPARE(socks.write(QByteArray::fromHex("050100")), 3);
        QVERIFY(socks.waitForReadyRead(2000));
        QCOMPARE(socks.readAll(), QByteArray::fromHex("0500"));
        client.socket.disconnectFromServer();
        QTRY_VERIFY_WITH_TIMEOUT(!Helper::processAlive(pid), 5000);
        QVERIFY(tables().ok);
        QVERIFY(tables().output.isEmpty());
        const auto after = Helper::runCommand({"ip", "rule", "show"});
        QVERIFY(after.ok);
        QVERIFY(!after.output.contains("fwmark 0x1f3"));
        QVERIFY(!QFileInfo::exists(helper.statePath()));
        QVERIFY(!QFileInfo::exists(overrides.rulesetPath));
        QVERIFY(!QFileInfo::exists(overrides.runtimeConfigPath));

        // Simulate an interruption between applying the table and installing
        // policy routes. A pre-install cleanup must leave the table alone.
        QVERIFY(Helper::writeRulesetFile(overrides.rulesetPath,
                                         CaptureRules::nftRuleset(mode, options), &error));
        QVERIFY(Helper::runCommand({"nft", "-f", overrides.rulesetPath}).ok);
        auto interrupted = Helper::CaptureState::fromOptions(
            options, mode, options.backend, options.capturePort);
        interrupted.active = false;
        interrupted.dirty = true;
        interrupted.rulesMayExist = false;
        QVERIFY(Helper::writeStateFile(helper.statePath(), interrupted, &error));
        QVERIFY2(helper.prepare(&error), qPrintable(error));
        QVERIFY(!QFileInfo::exists(helper.statePath()));
        QVERIFY(tables().output.contains(QStringLiteral("inet xray_capture")));
        interrupted.rulesMayExist = true;
        QVERIFY(Helper::writeStateFile(helper.statePath(), interrupted, &error));
        QVERIFY2(helper.prepare(&error), qPrintable(error));
        QVERIFY(!QFileInfo::exists(helper.statePath()));
        QVERIFY(tables().ok);
        QVERIFY(tables().output.isEmpty());
    }

    void disconnectedStarterCannotTransferItsRequest_data()
    {
        QTest::addColumn<int>("attempt");
        for (int attempt = 0; attempt < 16; ++attempt)
            QTest::newRow(qPrintable(QStringLiteral("attempt-%1").arg(attempt))) << attempt;
    }

    void disconnectedStarterCannotTransferItsRequest()
    {
        QFETCH(int, attempt);
        if (!currentUserInWheel() || ::getuid() == 0)
            QSKIP("Helper peer validation requires an unprivileged wheel user");
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        TestingOverridesReset resetGuard;
        Helper::TestingOverrides overrides;
        overrides.runtimeConfigPath = dir.filePath(QStringLiteral("runtime-config.json"));
        overrides.rulesetPath = dir.filePath(QStringLiteral("ruleset.nft"));
        overrides.xrayExecutable = dir.filePath(QStringLiteral("waiting-core-%1.sh").arg(attempt));
        QVERIFY(writeExecutableScript(overrides.xrayExecutable,
            "#!/bin/sh\n[ \"$1\" = -test ] && exit 0\necho starting\nexec /bin/sleep 3\n"));
        Helper::setTestingOverrides(overrides);
        CaptureHelper helper(dir.filePath(QStringLiteral("capture.sock")),
                             dir.filePath(QStringLiteral("state.json")));
        QString error;
        QVERIFY2(helper.listen(&error), qPrintable(error));
        HelperSocketClient first, second;
        first.socket.connectToServer(helper.socketPath());
        QTRY_COMPARE_WITH_TIMEOUT(first.socket.state(), QLocalSocket::ConnectedState, 2000);
        QTRY_COMPARE_WITH_TIMEOUT(helper.findChildren<QLocalSocket *>().size(), 1, 2000);
        auto *peer = helper.findChild<QLocalSocket *>();
        QVERIFY(peer);
        const QPointer<QLocalSocket> originalPeer(peer);
        // Registered after the helper's slot. The readyRead notification must
        // reach this observer before core startup pumps a nested event loop.
        QSignalSpy readNotifications(peer, &QLocalSocket::readyRead);
        bool notifiedBeforeStartupLog = false;
        qint64 pid = 0;
        connect(peer, &QLocalSocket::disconnected, &second.socket, [&] {
            second.socket.connectToServer(helper.socketPath());
        });
        connect(&first.socket, &QLocalSocket::readyRead, &first.socket, [&] {
            first.pump();
            if (!first.logMessages().contains(QStringLiteral("starting")))
                return;
            notifiedBeforeStartupLog = !readNotifications.isEmpty();
            if (auto *core = helper.findChild<QProcess *>())
                pid = core->processId();
            first.socket.abort();
        });
        const auto options = makeEnableTunOptions();
        first.socket.write(CaptureIpc::encodeFrame(CaptureIpc::buildEnableRequest(
            41, CaptureMode::Mode::Tun, options, makeEnableTunConfig(options))));
        first.socket.flush();
        QTRY_VERIFY_WITH_TIMEOUT(pid > 0, 5000);
        QVERIFY(notifiedBeforeStartupLog);
        QTRY_VERIFY_WITH_TIMEOUT(!Helper::processAlive(pid), 5000);
        QTRY_VERIFY_WITH_TIMEOUT(originalPeer.isNull(), 2000);
        QTRY_VERIFY_WITH_TIMEOUT(!QFileInfo::exists(overrides.runtimeConfigPath), 2000);
        QVERIFY(!QFileInfo::exists(helper.statePath()));
        QTRY_VERIFY_WITH_TIMEOUT((second.pump(), !second.response(0).isEmpty()), 2000);
        QVERIFY(second.response(41).isEmpty());
        QVERIFY(second.event(QStringLiteral("ready")).isEmpty());
        QCOMPARE(second.response(0).value(QStringLiteral("error")).toObject()
                     .value(QStringLiteral("code")).toString(),
                 QString::fromLatin1(CaptureIpc::kErrBusy));
        QTRY_COMPARE_WITH_TIMEOUT(second.socket.state(), QLocalSocket::UnconnectedState, 2000);
        second.socket.connectToServer(helper.socketPath());
        QTRY_COMPARE_WITH_TIMEOUT(second.socket.state(), QLocalSocket::ConnectedState, 2000);
        second.socket.write(CaptureIpc::encodeFrame(
            CaptureIpc::buildSimpleRequest(42, QStringLiteral("status"))));
        second.socket.flush();
        QTRY_VERIFY_WITH_TIMEOUT((second.pump(), !second.response(42).isEmpty()), 2000);
        QVERIFY(second.response(42).value(QStringLiteral("ok")).toBool());
        QVERIFY(!second.response(42).value(QStringLiteral("active")).toBool(true));
        QVERIFY(!second.response(42).value(QStringLiteral("dirty")).toBool(true));
    }

    void coreChildEnvironmentIncludesGeoAssetsAndStaysAllowlisted()
    {
        if (!currentUserInWheel() || ::getuid() == 0)
            QSKIP("Helper peer validation requires an unprivileged wheel user");

        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString assetDir = dir.filePath(QStringLiteral("assets"));
        QVERIFY(QDir().mkpath(assetDir));
        for (const QString &name : { QStringLiteral("geoip.dat"),
                                     QStringLiteral("geosite.dat") }) {
            QFile asset(QDir(assetDir).filePath(name));
            QVERIFY(asset.open(QIODevice::WriteOnly));
            asset.close();
        }

        const QString scriptPath = dir.filePath(QStringLiteral("fake-xray-env.sh"));
        const QByteArray script =
            "#!/bin/sh\n"
            "if [ \"$1\" = \"-test\" ]; then\n"
            "  exit 0\n"
            "fi\n"
            "/bin/echo \"asset=$XRAY_LOCATION_ASSET\"\n"
            "/bin/echo \"secret=${XRAYA_TEST_SECRET:-unset}\"\n"
            "/bin/sleep 30\n";
        QVERIFY2(writeExecutableScript(scriptPath, script), "failed to write fake xray script");

        EnvironmentVariableGuard assetGuard("XRAY_LOCATION_ASSET", QFile::encodeName(assetDir));
        EnvironmentVariableGuard secretGuard("XRAYA_TEST_SECRET", QByteArray("must-not-leak"));
        TestingOverridesReset resetGuard;
        Helper::TestingOverrides overrides;
        overrides.xrayExecutable = scriptPath;
        overrides.runtimeConfigPath = dir.filePath(QStringLiteral("runtime-config.json"));
        overrides.rulesetPath = dir.filePath(QStringLiteral("ruleset.nft"));
        overrides.readyImmediately = true;
        Helper::setTestingOverrides(overrides);

        CaptureHelper helper(dir.filePath(QStringLiteral("capture.sock")),
                             dir.filePath(QStringLiteral("state.json")));
        QString error;
        QVERIFY2(helper.listen(&error), qPrintable(error));

        HelperSocketClient client;
        client.socket.connectToServer(helper.socketPath());
        QTRY_COMPARE_WITH_TIMEOUT(client.socket.state(), QLocalSocket::ConnectedState, 2000);
        const CaptureMode::Options options = makeEnableTunOptions();
        const QJsonObject config = makeEnableTunConfig(options);
        QVERIFY(!config.isEmpty());
        client.socket.write(CaptureIpc::encodeFrame(
            CaptureIpc::buildEnableRequest(30, CaptureMode::Mode::Tun, options, config)));
        client.socket.flush();

        auto hasResponse = [&client](quint64 id) {
            client.pump();
            return !client.response(id).isEmpty();
        };
        QTRY_VERIFY_WITH_TIMEOUT(hasResponse(30), 6000);
        QVERIFY(client.response(30).value(QStringLiteral("ok")).toBool());

        auto sawLog = [&client](const QString &needle) {
            client.pump();
            for (const QString &message : client.logMessages()) {
                if (message.contains(needle))
                    return true;
            }
            return false;
        };
        QTRY_VERIFY_WITH_TIMEOUT(sawLog(QStringLiteral("asset=") + assetDir), 3000);
        QTRY_VERIFY_WITH_TIMEOUT(sawLog(QStringLiteral("secret=unset")), 3000);

        client.socket.write(CaptureIpc::encodeFrame(
            CaptureIpc::buildSimpleRequest(31, QStringLiteral("disable"))));
        client.socket.flush();
        QTRY_VERIFY_WITH_TIMEOUT(hasResponse(31), 5000);
        QVERIFY(client.response(31).value(QStringLiteral("ok")).toBool());
        client.socket.disconnectFromServer();
    }

    void coreOutputIsForwardedAsLogEvents()
    {
        if (!currentUserInWheel() || ::getuid() == 0)
            QSKIP("Helper peer validation requires an unprivileged wheel user");

        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString scriptPath = dir.filePath(QStringLiteral("fake-xray.sh"));
        const QByteArray script =
            "#!/bin/sh\n"
            "if [ \"$1\" = \"-test\" ]; then\n"
            "  /bin/echo \"fake-xray test ok\"\n"
            "  exit 0\n"
            "fi\n"
            "/bin/echo \"stdout line one\"\n"
            "/bin/echo \"stderr line two\" >&2\n"
            "/usr/bin/printf 'long '\n"
            "/usr/bin/awk 'BEGIN { for (i = 0; i < 6000; i++) printf \"A\" }'\n"
            "/usr/bin/printf '\\n'\n"
            "/bin/echo \"stdout line three\"\n"
            "/bin/sleep 30\n";
        QVERIFY2(writeExecutableScript(scriptPath, script), "failed to write fake xray script");

        TestingOverridesReset resetGuard;
        Helper::TestingOverrides overrides;
        overrides.xrayExecutable = scriptPath;
        overrides.runtimeConfigPath = dir.filePath(QStringLiteral("runtime-config.json"));
        overrides.readyImmediately = true;
        Helper::setTestingOverrides(overrides);

        CaptureHelper helper(dir.filePath(QStringLiteral("capture.sock")),
                             dir.filePath(QStringLiteral("state.json")));
        QString error;
        QVERIFY2(helper.listen(&error), qPrintable(error));

        HelperSocketClient client;
        client.socket.connectToServer(helper.socketPath());
        QTRY_COMPARE_WITH_TIMEOUT(client.socket.state(), QLocalSocket::ConnectedState, 2000);

        const CaptureMode::Options options = makeEnableTunOptions();
        const QJsonObject config = makeEnableTunConfig(options);
        QVERIFY2(!config.isEmpty(), "TUN fixture config build failed");
        client.socket.write(CaptureIpc::encodeFrame(
            CaptureIpc::buildEnableRequest(1, CaptureMode::Mode::Tun, options, config)));
        client.socket.flush();

        auto hasResponse = [&client](quint64 id) {
            client.pump();
            return !client.response(id).isEmpty();
        };
        QTRY_VERIFY_WITH_TIMEOUT(hasResponse(1), 6000);
        const QJsonObject enableResponse = client.response(1);
        QVERIFY2(enableResponse.value(QStringLiteral("ok")).toBool(),
                 "helper must accept the TUN enable request with test overrides");

        auto sawLog = [&client](const QString &needle) {
            client.pump();
            for (const QString &message : client.logMessages()) {
                if (message.contains(needle))
                    return true;
            }
            return false;
        };
        QTRY_VERIFY_WITH_TIMEOUT(sawLog(QStringLiteral("stdout line one")), 3000);
        QTRY_VERIFY_WITH_TIMEOUT(sawLog(QStringLiteral("stderr line two")), 3000);
        QTRY_VERIFY_WITH_TIMEOUT(sawLog(QStringLiteral("stdout line three")), 3000);
        QTRY_VERIFY_WITH_TIMEOUT(sawLog(QStringLiteral("long ")), 3000);

        bool checkedLongLine = false;
        for (const QString &message : client.logMessages()) {
            if (!message.startsWith(QStringLiteral("long ")))
                continue;
            checkedLongLine = true;
            QVERIFY2(message.toUtf8().size() <= CaptureIpc::kMaxLogMessageBytes,
                     "forwarded log line must respect the IPC limit");
            QVERIFY2(message.contains(QStringLiteral("[truncated]")),
                     "overly long log line must be marked truncated");
        }
        QVERIFY(checkedLongLine);

        client.socket.write(CaptureIpc::encodeFrame(
            CaptureIpc::buildSimpleRequest(2, QStringLiteral("disable"))));
        client.socket.flush();
        QTRY_VERIFY_WITH_TIMEOUT(hasResponse(2), 5000);
        QVERIFY(client.response(2).value(QStringLiteral("ok")).toBool());

        client.socket.disconnectFromServer();
    }

    void coreExitEventIncludesTailAndExitCode()
    {
        if (!currentUserInWheel() || ::getuid() == 0)
            QSKIP("Helper peer validation requires an unprivileged wheel user");

        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString scriptPath = dir.filePath(QStringLiteral("fake-xray-crash.sh"));
        const QByteArray script =
            "#!/bin/sh\n"
            "if [ \"$1\" = \"-test\" ]; then\n"
            "  /bin/echo \"fake-xray test ok\"\n"
            "  exit 0\n"
            "fi\n"
            "/usr/bin/printf 'core starting\\n'\n"
            "/usr/bin/printf 'warning: something happened\\n' >&2\n"
            "/usr/bin/printf 'partial tail without newline'\n"
            "/bin/sleep 1\n"
            "exit 7\n";
        QVERIFY(writeExecutableScript(scriptPath, script));

        TestingOverridesReset resetGuard;
        Helper::TestingOverrides overrides;
        overrides.xrayExecutable = scriptPath;
        overrides.runtimeConfigPath = dir.filePath(QStringLiteral("runtime-config.json"));
        overrides.readyImmediately = true;
        Helper::setTestingOverrides(overrides);

        CaptureHelper helper(dir.filePath(QStringLiteral("capture.sock")),
                             dir.filePath(QStringLiteral("state.json")));
        QString error;
        QVERIFY2(helper.listen(&error), qPrintable(error));

        HelperSocketClient client;
        client.socket.connectToServer(helper.socketPath());
        QTRY_COMPARE_WITH_TIMEOUT(client.socket.state(), QLocalSocket::ConnectedState, 2000);

        const CaptureMode::Options options = makeEnableTunOptions();
        const QJsonObject config = makeEnableTunConfig(options);
        QVERIFY(!config.isEmpty());
        client.socket.write(CaptureIpc::encodeFrame(
            CaptureIpc::buildEnableRequest(1, CaptureMode::Mode::Tun, options, config)));
        client.socket.flush();

        auto hasResponse = [&client](quint64 id) {
            client.pump();
            return !client.response(id).isEmpty();
        };
        QTRY_VERIFY_WITH_TIMEOUT(hasResponse(1), 3000);
        QVERIFY(client.response(1).value(QStringLiteral("ok")).toBool());

        auto hasCoreExited = [&client]() {
            client.pump();
            return !client.event(QStringLiteral("coreExited")).isEmpty();
        };
        QTRY_VERIFY_WITH_TIMEOUT(hasCoreExited(), 5000);
        const QJsonObject event = client.event(QStringLiteral("coreExited"));
        QCOMPARE(event.value(QStringLiteral("exitCode")).toInt(), 7);
        QCOMPARE(event.value(QStringLiteral("rollbackOk")).toBool(), true);
        const QString tail = event.value(QStringLiteral("tail")).toString();
        QVERIFY2(tail.contains(QStringLiteral("core starting")), qPrintable(tail));
        QVERIFY2(tail.contains(QStringLiteral("warning: something happened")), qPrintable(tail));
        QVERIFY2(tail.contains(QStringLiteral("partial tail without newline")), qPrintable(tail));

        auto sawPartialLog = [&client]() {
            client.pump();
            for (const QString &message : client.logMessages()) {
                if (message.contains(QStringLiteral("partial tail without newline")))
                    return true;
            }
            return false;
        };
        QTRY_VERIFY_WITH_TIMEOUT(sawPartialLog(), 2000);

        auto hasRollback = [&client]() {
            client.pump();
            return !client.event(QStringLiteral("rollback")).isEmpty();
        };
        QTRY_VERIFY_WITH_TIMEOUT(hasRollback(), 2000);
        QCOMPARE(client.event(QStringLiteral("rollback")).value(QStringLiteral("ok")).toBool(),
                 true);
        QTRY_VERIFY_WITH_TIMEOUT(
            !QFileInfo::exists(dir.filePath(QStringLiteral("state.json"))), 2000);

        client.socket.disconnectFromServer();
    }
};

XRAYA_REGISTER_TEST(CaptureStateTest)
XRAYA_REGISTER_TEST(XrayBinaryValidationTest)
XRAYA_REGISTER_TEST(PeerValidationTest)
XRAYA_REGISTER_TEST(HelperLifecycleTest)

#include "test_capture_helper.moc"
