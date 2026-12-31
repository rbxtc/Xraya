
#include "CaptureIpc.h"
#include "CaptureMode.h"
#include "ConfigBuilder.h"
#include "Profile.h"

#include "test_registry.h"

#include <QtTest>

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonValue>
#include <QLocalServer>
#include <QLocalSocket>
#include <QTemporaryDir>
#include <QString>
#include <QStringList>

#include <cstring>
#include <functional>

#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>

namespace {

using Mode = CaptureMode::Mode;

Profile makeTrojan()
{
    Profile p;
    p.id = QStringLiteral("11111111-2222-3333-4444-555555555555");
    p.subscriptionId = QStringLiteral("test-sub");
    p.name = QStringLiteral("test node");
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

struct Fixture {
    Mode mode = Mode::LocalOnly;
    CaptureMode::Options options;
    QJsonObject config;
    QJsonObject request;
};

Fixture makeFixture(Mode mode)
{
    BuildOptions builder;
    builder.socksPort = 10808;
    builder.httpPort = 10809;
    builder.apiPort = 10085;
    builder.statsEnabled = false;
    builder.captureMode = static_cast<int>(mode);
    builder.capturePort = 0;
    builder.mark = CaptureMode::kDefaultMark;
    builder.tunDevice = QStringLiteral("xraya-tun");
    builder.tunMtu = 1500;
    builder.tunGateway = QStringLiteral("198.18.0.1/15");
    builder.tunAutoSystemRoutingTable = { QStringLiteral("0.0.0.0/0"),
                                          QStringLiteral("::/0") };
    builder.tunOutboundsInterface = QStringLiteral("auto");
    builder.tunSystemDnsToGateway = true;

    const BuildResult built = ConfigBuilder::build(makeTrojan(), builder);
    if (!built.ok) {
        qWarning("fixture build failed: %s %s", qPrintable(built.errorCode),
                 qPrintable(built.errorDetail));
    }

    Fixture fixture;
    fixture.mode = mode;
    fixture.config = built.config;

    CaptureMode::Options options;
    options.capturePort = 0;
    options.socksPort = 10808;
    options.httpPort = 10809;
    options.apiPort = 10085;
    options.xrayPath = QStringLiteral("/usr/bin/xray");
    options.mark = CaptureMode::kDefaultMark;
    options.tproxyMark = CaptureMode::kDefaultTproxyMark;
    options.routeTable = CaptureMode::kDefaultRouteTable;
    options.tunDevice = QStringLiteral("xraya-tun");
    options.tunMtu = 1500;
    options.tunGateway = QStringLiteral("198.18.0.1/15");
    options.tunAutoSystemRoutingTable = { QStringLiteral("0.0.0.0/0"),
                                          QStringLiteral("::/0") };
    options.tunOutboundsInterface = QStringLiteral("auto");
    options.tunSystemDnsToGateway = true;
    options.excludeCidrs = { QStringLiteral("203.0.113.0/24"),
                             QStringLiteral("2001:db8::/32") };
    options.redirectRejectQuic = false;
    options.redirectRejectAllUdp = true;
    options.backend = CaptureMode::Backend::Nftables;
    fixture.options = options;
    fixture.request = CaptureIpc::buildEnableRequest(77, mode, options, built.config);
    return fixture;
}

void replaceInbound(QJsonObject *config, const QString &tag,
                    const std::function<void(QJsonObject *)> &mutate)
{
    QJsonArray inbounds = config->value(QStringLiteral("inbounds")).toArray();
    for (int i = 0; i < inbounds.size(); ++i) {
        QJsonObject inbound = inbounds.at(i).toObject();
        if (inbound.value(QStringLiteral("tag")).toString() == tag) {
            mutate(&inbound);
            inbounds.replace(i, inbound);
            break;
        }
    }
    config->insert(QStringLiteral("inbounds"), inbounds);
}

void removeInbound(QJsonObject *config, const QString &tag)
{
    QJsonArray inbounds = config->value(QStringLiteral("inbounds")).toArray();
    for (int i = inbounds.size() - 1; i >= 0; --i) {
        if (inbounds.at(i).toObject().value(QStringLiteral("tag")).toString() == tag)
            inbounds.removeAt(i);
    }
    config->insert(QStringLiteral("inbounds"), inbounds);
}

void replaceOutbound(QJsonObject *config,
                     const std::function<bool(const QJsonObject &)> &match,
                     const std::function<void(QJsonObject *)> &mutate)
{
    QJsonArray outbounds = config->value(QStringLiteral("outbounds")).toArray();
    for (int i = 0; i < outbounds.size(); ++i) {
        QJsonObject outbound = outbounds.at(i).toObject();
        if (match(outbound)) {
            mutate(&outbound);
            outbounds.replace(i, outbound);
            break;
        }
    }
    config->insert(QStringLiteral("outbounds"), outbounds);
}

void setConfig(QJsonObject *request, const QJsonObject &config)
{
    request->insert(QStringLiteral("config"), config);
}

bool requestRejected(const QJsonObject &request, QString *detail)
{
    Mode mode = Mode::LocalOnly;
    CaptureMode::Options options;
    QJsonObject config;
    QString message;
    const QString error =
        CaptureIpc::validateEnableRequest(request, &mode, &options, &config, &message);
    if (error.isEmpty()) {
        if (detail)
            *detail = QStringLiteral("request unexpectedly passed validation");
        return false;
    }
    if (message.isEmpty()) {
        if (detail)
            *detail = QStringLiteral("rejection did not include a reason");
        return false;
    }
    if (detail)
        *detail = error + QStringLiteral(" / ") + message;
    return true;
}

} // namespace

class CaptureIpcTest : public QObject
{
    Q_OBJECT

private slots:
    void buildEnableRequestRoundTrips_data()
    {
        QTest::addColumn<int>("mode");
        QTest::newRow("tun") << static_cast<int>(Mode::Tun);
        QTest::newRow("tproxy") << static_cast<int>(Mode::Tproxy);
        QTest::newRow("redirect") << static_cast<int>(Mode::Redirect);
    }

    void buildEnableRequestRoundTrips()
    {
        QFETCH(int, mode);
        const Mode expectedMode = static_cast<Mode>(mode);
        const Fixture fixture = makeFixture(expectedMode);
        QVERIFY2(!fixture.config.isEmpty(), "fixture config generation failed");
        QCOMPARE(fixture.request.value(QStringLiteral("v")).toInt(),
                 CaptureMode::kProtocolVersion);
        QCOMPARE(fixture.request.value(QStringLiteral("id")).toInt(), 77);
        QCOMPARE(fixture.request.value(QStringLiteral("op")).toString(),
                 QStringLiteral("enable"));
        QCOMPARE(fixture.request.value(QStringLiteral("clientPid")).toInt(),
                 static_cast<int>(QCoreApplication::applicationPid()));

        Mode parsedMode = Mode::LocalOnly;
        CaptureMode::Options parsedOptions;
        QJsonObject parsedConfig;
        QString message;
        const QString error = CaptureIpc::validateEnableRequest(
            fixture.request, &parsedMode, &parsedOptions, &parsedConfig, &message);
        QVERIFY2(error.isEmpty(), qPrintable(error + QStringLiteral(": ") + message));
        QCOMPARE(parsedMode, expectedMode);
        QCOMPARE(parsedConfig, fixture.config);

        QCOMPARE(parsedOptions.socksPort, fixture.options.socksPort);
        QCOMPARE(parsedOptions.httpPort, fixture.options.httpPort);
        QCOMPARE(parsedOptions.apiPort, fixture.options.apiPort);
        QCOMPARE(parsedOptions.xrayPath, fixture.options.xrayPath);
        QCOMPARE(parsedOptions.mark, fixture.options.mark);
        QCOMPARE(parsedOptions.tproxyMark, fixture.options.tproxyMark);
        QCOMPARE(parsedOptions.routeTable, fixture.options.routeTable);
        QCOMPARE(parsedOptions.tunDevice, fixture.options.tunDevice);
        QCOMPARE(parsedOptions.tunMtu, fixture.options.tunMtu);
        QCOMPARE(parsedOptions.tunGateway, fixture.options.tunGateway);
        QCOMPARE(parsedOptions.tunAutoSystemRoutingTable,
                 fixture.options.tunAutoSystemRoutingTable);
        QCOMPARE(parsedOptions.tunOutboundsInterface, fixture.options.tunOutboundsInterface);
        QCOMPARE(parsedOptions.tunSystemDnsToGateway, fixture.options.tunSystemDnsToGateway);
        QCOMPARE(parsedOptions.excludeCidrs, fixture.options.excludeCidrs);
        QCOMPARE(parsedOptions.redirectRejectQuic, fixture.options.redirectRejectQuic);
        QCOMPARE(parsedOptions.redirectRejectAllUdp, fixture.options.redirectRejectAllUdp);
        QCOMPARE(parsedOptions.backend, fixture.options.backend);
        if (expectedMode == Mode::Tun) {
            QCOMPARE(fixture.request.value(QStringLiteral("capturePort")).toInt(), 0);
            QCOMPARE(parsedOptions.capturePort, 0);
        } else {
            QCOMPARE(parsedOptions.capturePort,
                     CaptureMode::effectiveCapturePort(fixture.options));
        }
    }

    void tamperedModePortAndIdentityAreRejected()
    {
        const Fixture fixture = makeFixture(Mode::Tproxy);
        QString detail;

        auto rejected = [&](const QString &label, const std::function<void(QJsonObject &)> &mutate) {
            QJsonObject request = fixture.request;
            mutate(request);
            QVERIFY2(requestRejected(request, &detail), qPrintable(label + QStringLiteral(": ") + detail));
        };

        rejected(QStringLiteral("mode=0"), [](QJsonObject &r) {
            r.insert(QStringLiteral("mode"), 0);
        });
        rejected(QStringLiteral("mode=1"), [](QJsonObject &r) {
            r.insert(QStringLiteral("mode"), 1);
        });
        rejected(QStringLiteral("mode=5"), [](QJsonObject &r) {
            r.insert(QStringLiteral("mode"), 5);
        });
        rejected(QStringLiteral("mode=2.5"), [](QJsonObject &r) {
            r.insert(QStringLiteral("mode"), 2.5);
        });
        rejected(QStringLiteral("mode string"), [](QJsonObject &r) {
            r.insert(QStringLiteral("mode"), QStringLiteral("3"));
        });
        rejected(QStringLiteral("mode missing"), [](QJsonObject &r) {
            r.remove(QStringLiteral("mode"));
        });

        rejected(QStringLiteral("port out of range"), [](QJsonObject &r) {
            r.insert(QStringLiteral("capturePort"), 70000);
        });
        rejected(QStringLiteral("port negative"), [](QJsonObject &r) {
            r.insert(QStringLiteral("capturePort"), -1);
        });
        rejected(QStringLiteral("port 1.5"), [](QJsonObject &r) {
            r.insert(QStringLiteral("capturePort"), 1.5);
        });
        rejected(QStringLiteral("port string"), [](QJsonObject &r) {
            r.insert(QStringLiteral("capturePort"), QStringLiteral("10810"));
        });
        rejected(QStringLiteral("port conflict socks"), [](QJsonObject &r) {
            r.insert(QStringLiteral("capturePort"), 10808);
        });
        rejected(QStringLiteral("port conflict http"), [](QJsonObject &r) {
            r.insert(QStringLiteral("capturePort"), 10809);
        });
        rejected(QStringLiteral("port conflict api"), [](QJsonObject &r) {
            r.insert(QStringLiteral("capturePort"), 10085);
        });

        rejected(QStringLiteral("clientPid missing"), [](QJsonObject &r) {
            r.remove(QStringLiteral("clientPid"));
        });
        rejected(QStringLiteral("clientPid string"), [](QJsonObject &r) {
            r.insert(QStringLiteral("clientPid"), QStringLiteral("123"));
        });
        rejected(QStringLiteral("clientPid 1.5"), [](QJsonObject &r) {
            r.insert(QStringLiteral("clientPid"), 1.5);
        });
        rejected(QStringLiteral("clientPid bool"), [](QJsonObject &r) {
            r.insert(QStringLiteral("clientPid"), true);
        });

        rejected(QStringLiteral("mark 1.5"), [](QJsonObject &r) {
            r.insert(QStringLiteral("mark"), 1.5);
        });
        rejected(QStringLiteral("mark 0"), [](QJsonObject &r) {
            r.insert(QStringLiteral("mark"), 0);
        });
        rejected(QStringLiteral("mark custom"), [](QJsonObject &r) {
            r.insert(QStringLiteral("mark"), 0x1f3c);
        });
        rejected(QStringLiteral("mark == tproxyMark"), [](QJsonObject &r) {
            r.insert(QStringLiteral("tproxyMark"),
                     r.value(QStringLiteral("mark")).toInt());
        });
        rejected(QStringLiteral("routeTable reserved 254"), [](QJsonObject &r) {
            r.insert(QStringLiteral("routeTable"), 254);
        });
        rejected(QStringLiteral("routeTable custom 8888"), [](QJsonObject &r) {
            r.insert(QStringLiteral("routeTable"), 8888);
        });
        rejected(QStringLiteral("tproxyMark custom"), [](QJsonObject &r) {
            r.insert(QStringLiteral("tproxyMark"), 0x1f3c);
        });
        rejected(QStringLiteral("xrayPath non-whitelist"), [](QJsonObject &r) {
            r.insert(QStringLiteral("xrayPath"), QStringLiteral("/tmp/xray"));
        });
        rejected(QStringLiteral("xrayPath relative"), [](QJsonObject &r) {
            r.insert(QStringLiteral("xrayPath"), QStringLiteral("xray"));
        });
        rejected(QStringLiteral("xrayPath missing"), [](QJsonObject &r) {
            r.remove(QStringLiteral("xrayPath"));
        });
        rejected(QStringLiteral("excludeCidrs injection"), [](QJsonObject &r) {
            r.insert(QStringLiteral("excludeCidrs"),
                     QJsonArray{ QStringLiteral("1.2.3.4/32;rm -rf /") });
        });
        rejected(QStringLiteral("excludeCidrs not array"), [](QJsonObject &r) {
            r.insert(QStringLiteral("excludeCidrs"), QStringLiteral("203.0.113.0/24"));
        });
        rejected(QStringLiteral("op not enable"), [](QJsonObject &r) {
            r.insert(QStringLiteral("op"), QStringLiteral("disable"));
        });
        rejected(QStringLiteral("protocol version mismatch"), [](QJsonObject &r) {
            r.insert(QStringLiteral("v"), 99);
        });
    }

    void tamperedTransparentConfigsAreRejected()
    {
        const Fixture tproxyFixture = makeFixture(Mode::Tproxy);
        const Fixture redirectFixture = makeFixture(Mode::Redirect);
        QString detail;

        auto rejectedTproxy = [&](const QString &label,
                                  const std::function<void(QJsonObject &)> &mutate) {
            QJsonObject request = tproxyFixture.request;
            QJsonObject config = tproxyFixture.config;
            mutate(config);
            setConfig(&request, config);
            QVERIFY2(requestRejected(request, &detail),
                     qPrintable(label + QStringLiteral(": ") + detail));
        };
        auto rejectedRedirect = [&](const QString &label,
                                    const std::function<void(QJsonObject &)> &mutate) {
            QJsonObject request = redirectFixture.request;
            QJsonObject config = redirectFixture.config;
            mutate(config);
            setConfig(&request, config);
            QVERIFY2(requestRejected(request, &detail),
                     qPrintable(label + QStringLiteral(": ") + detail));
        };

        rejectedTproxy(QStringLiteral("settings.tproxy injected"), [](QJsonObject &c) {
            replaceInbound(&c, QStringLiteral("tproxy-in"), [](QJsonObject *in) {
                QJsonObject settings = in->value(QStringLiteral("settings")).toObject();
                settings.insert(QStringLiteral("tproxy"), true);
                in->insert(QStringLiteral("settings"), settings);
            });
        });
        rejectedTproxy(QStringLiteral("nested settings.tproxy injected"), [](QJsonObject &c) {
            QJsonObject extra;
            QJsonObject settings;
            settings.insert(QStringLiteral("tproxy"), QStringLiteral("tproxy"));
            extra.insert(QStringLiteral("settings"), settings);
            c.insert(QStringLiteral("extra"), extra);
        });
        rejectedTproxy(QStringLiteral("extra settings key"), [](QJsonObject &c) {
            replaceInbound(&c, QStringLiteral("tproxy-in"), [](QJsonObject *in) {
                QJsonObject settings = in->value(QStringLiteral("settings")).toObject();
                settings.insert(QStringLiteral("extra"), true);
                in->insert(QStringLiteral("settings"), settings);
            });
        });
        rejectedTproxy(QStringLiteral("network missing udp"), [](QJsonObject &c) {
            replaceInbound(&c, QStringLiteral("tproxy-in"), [](QJsonObject *in) {
                QJsonObject settings = in->value(QStringLiteral("settings")).toObject();
                settings.insert(QStringLiteral("network"), QStringLiteral("tcp"));
                in->insert(QStringLiteral("settings"), settings);
            });
        });
        rejectedTproxy(QStringLiteral("followRedirect false"), [](QJsonObject &c) {
            replaceInbound(&c, QStringLiteral("tproxy-in"), [](QJsonObject *in) {
                QJsonObject settings = in->value(QStringLiteral("settings")).toObject();
                settings.insert(QStringLiteral("followRedirect"), false);
                in->insert(QStringLiteral("settings"), settings);
            });
        });
        rejectedTproxy(QStringLiteral("followRedirect string"), [](QJsonObject &c) {
            replaceInbound(&c, QStringLiteral("tproxy-in"), [](QJsonObject *in) {
                QJsonObject settings = in->value(QStringLiteral("settings")).toObject();
                settings.insert(QStringLiteral("followRedirect"), QStringLiteral("true"));
                in->insert(QStringLiteral("settings"), settings);
            });
        });
        rejectedTproxy(QStringLiteral("sockopt.tproxy wrong"), [](QJsonObject &c) {
            replaceInbound(&c, QStringLiteral("tproxy-in"), [](QJsonObject *in) {
                QJsonObject stream = in->value(QStringLiteral("streamSettings")).toObject();
                QJsonObject sockopt = stream.value(QStringLiteral("sockopt")).toObject();
                sockopt.insert(QStringLiteral("tproxy"), QStringLiteral("redirect"));
                stream.insert(QStringLiteral("sockopt"), sockopt);
                in->insert(QStringLiteral("streamSettings"), stream);
            });
        });
        rejectedTproxy(QStringLiteral("sockopt not object"), [](QJsonObject &c) {
            replaceInbound(&c, QStringLiteral("tproxy-in"), [](QJsonObject *in) {
                QJsonObject stream = in->value(QStringLiteral("streamSettings")).toObject();
                stream.insert(QStringLiteral("sockopt"), QStringLiteral("invalid"));
                in->insert(QStringLiteral("streamSettings"), stream);
            });
        });
        rejectedTproxy(QStringLiteral("listen not wildcard"), [](QJsonObject &c) {
            replaceInbound(&c, QStringLiteral("tproxy-in"), [](QJsonObject *in) {
                in->insert(QStringLiteral("listen"), QStringLiteral("127.0.0.1"));
            });
        });
        rejectedTproxy(QStringLiteral("inbound port tampered"), [](QJsonObject &c) {
            replaceInbound(&c, QStringLiteral("tproxy-in"), [](QJsonObject *in) {
                in->insert(QStringLiteral("port"), 12345);
            });
        });
        rejectedTproxy(QStringLiteral("tproxy-in missing"), [](QJsonObject &c) {
            removeInbound(&c, QStringLiteral("tproxy-in"));
        });
        rejectedTproxy(QStringLiteral("socks inbound missing"), [](QJsonObject &c) {
            removeInbound(&c, QStringLiteral("socks"));
        });
        rejectedTproxy(QStringLiteral("http inbound missing"), [](QJsonObject &c) {
            removeInbound(&c, QStringLiteral("http"));
        });
        rejectedTproxy(QStringLiteral("outbounds empty"), [](QJsonObject &c) {
            c.insert(QStringLiteral("outbounds"), QJsonArray());
        });
        rejectedTproxy(QStringLiteral("missing outbound mark"), [](QJsonObject &c) {
            replaceOutbound(
                &c,
                [](const QJsonObject &o) {
                    return o.value(QStringLiteral("protocol")).toString()
                           == QLatin1String("freedom");
                },
                [](QJsonObject *o) {
                    QJsonObject stream =
                        o->value(QStringLiteral("streamSettings")).toObject();
                    stream.remove(QStringLiteral("sockopt"));
                    if (stream.isEmpty())
                        o->remove(QStringLiteral("streamSettings"));
                    else
                        o->insert(QStringLiteral("streamSettings"), stream);
                });
        });
        rejectedTproxy(QStringLiteral("missing proxy mark"), [](QJsonObject &c) {
            replaceOutbound(
                &c,
                [](const QJsonObject &o) {
                    return o.value(QStringLiteral("tag")).toString()
                           == QLatin1String("proxy");
                },
                [](QJsonObject *o) {
                    QJsonObject stream =
                        o->value(QStringLiteral("streamSettings")).toObject();
                    QJsonObject sockopt = stream.value(QStringLiteral("sockopt")).toObject();
                    sockopt.remove(QStringLiteral("mark"));
                    stream.insert(QStringLiteral("sockopt"), sockopt);
                    o->insert(QStringLiteral("streamSettings"), stream);
                });
        });
        rejectedTproxy(QStringLiteral("blackhole has mark"), [](QJsonObject &c) {
            replaceOutbound(
                &c,
                [](const QJsonObject &o) {
                    return o.value(QStringLiteral("protocol")).toString()
                           == QLatin1String("blackhole");
                },
                [](QJsonObject *o) {
                    QJsonObject stream;
                    QJsonObject sockopt;
                    sockopt.insert(QStringLiteral("mark"), CaptureMode::kDefaultMark);
                    stream.insert(QStringLiteral("sockopt"), sockopt);
                    o->insert(QStringLiteral("streamSettings"), stream);
                });
        });
        rejectedTproxy(QStringLiteral("mark string in config"), [](QJsonObject &c) {
            replaceOutbound(
                &c,
                [](const QJsonObject &o) {
                    return o.value(QStringLiteral("tag")).toString()
                           == QLatin1String("proxy");
                },
                [](QJsonObject *o) {
                    QJsonObject stream =
                        o->value(QStringLiteral("streamSettings")).toObject();
                    QJsonObject sockopt = stream.value(QStringLiteral("sockopt")).toObject();
                    sockopt.insert(QStringLiteral("mark"), QStringLiteral("7994"));
                    stream.insert(QStringLiteral("sockopt"), sockopt);
                    o->insert(QStringLiteral("streamSettings"), stream);
                });
        });
        rejectedTproxy(QStringLiteral("mark fractional in config"), [](QJsonObject &c) {
            replaceOutbound(
                &c,
                [](const QJsonObject &o) {
                    return o.value(QStringLiteral("tag")).toString()
                           == QLatin1String("direct");
                },
                [](QJsonObject *o) {
                    QJsonObject stream =
                        o->value(QStringLiteral("streamSettings")).toObject();
                    QJsonObject sockopt = stream.value(QStringLiteral("sockopt")).toObject();
                    sockopt.insert(QStringLiteral("mark"), 7994.5);
                    stream.insert(QStringLiteral("sockopt"), sockopt);
                    o->insert(QStringLiteral("streamSettings"), stream);
                });
        });
        rejectedTproxy(QStringLiteral("mark wrong value"), [](QJsonObject &c) {
            replaceOutbound(
                &c,
                [](const QJsonObject &o) {
                    return o.value(QStringLiteral("tag")).toString()
                           == QLatin1String("direct");
                },
                [](QJsonObject *o) {
                    QJsonObject stream =
                        o->value(QStringLiteral("streamSettings")).toObject();
                    QJsonObject sockopt = stream.value(QStringLiteral("sockopt")).toObject();
                    sockopt.insert(QStringLiteral("mark"), 1234);
                    stream.insert(QStringLiteral("sockopt"), sockopt);
                    o->insert(QStringLiteral("streamSettings"), stream);
                });
        });
        rejectedTproxy(QStringLiteral("echSockopt mark mismatch"), [](QJsonObject &c) {
            replaceOutbound(
                &c,
                [](const QJsonObject &o) {
                    return o.value(QStringLiteral("tag")).toString()
                           == QLatin1String("proxy");
                },
                [](QJsonObject *o) {
                    QJsonObject stream =
                        o->value(QStringLiteral("streamSettings")).toObject();
                    QJsonObject tls = stream.value(QStringLiteral("tlsSettings")).toObject();
                    QJsonObject echSockopt;
                    echSockopt.insert(QStringLiteral("mark"), 1);
                    tls.insert(QStringLiteral("echSockopt"), echSockopt);
                    stream.insert(QStringLiteral("tlsSettings"), tls);
                    o->insert(QStringLiteral("streamSettings"), stream);
                });
        });

        rejectedRedirect(QStringLiteral("redirect network contains udp"), [](QJsonObject &c) {
            replaceInbound(&c, QStringLiteral("redirect-in"), [](QJsonObject *in) {
                QJsonObject settings = in->value(QStringLiteral("settings")).toObject();
                settings.insert(QStringLiteral("network"), QStringLiteral("tcp,udp"));
                in->insert(QStringLiteral("settings"), settings);
            });
        });
        rejectedRedirect(QStringLiteral("redirect network udp only"), [](QJsonObject &c) {
            replaceInbound(&c, QStringLiteral("redirect-in"), [](QJsonObject *in) {
                QJsonObject settings = in->value(QStringLiteral("settings")).toObject();
                settings.insert(QStringLiteral("network"), QStringLiteral("udp"));
                in->insert(QStringLiteral("settings"), settings);
            });
        });
        rejectedRedirect(QStringLiteral("redirect settings extra key"), [](QJsonObject &c) {
            replaceInbound(&c, QStringLiteral("redirect-in"), [](QJsonObject *in) {
                QJsonObject settings = in->value(QStringLiteral("settings")).toObject();
                settings.insert(QStringLiteral("tproxy"), false);
                in->insert(QStringLiteral("settings"), settings);
            });
        });
        rejectedRedirect(QStringLiteral("redirect sockopt.tproxy tproxy"), [](QJsonObject &c) {
            replaceInbound(&c, QStringLiteral("redirect-in"), [](QJsonObject *in) {
                QJsonObject stream = in->value(QStringLiteral("streamSettings")).toObject();
                QJsonObject sockopt = stream.value(QStringLiteral("sockopt")).toObject();
                sockopt.insert(QStringLiteral("tproxy"), QStringLiteral("tproxy"));
                stream.insert(QStringLiteral("sockopt"), sockopt);
                in->insert(QStringLiteral("streamSettings"), stream);
            });
        });
        rejectedRedirect(QStringLiteral("redirect missing outbound mark"), [](QJsonObject &c) {
            replaceOutbound(
                &c,
                [](const QJsonObject &o) {
                    return o.value(QStringLiteral("tag")).toString()
                           == QLatin1String("proxy");
                },
                [](QJsonObject *o) {
                    QJsonObject stream =
                        o->value(QStringLiteral("streamSettings")).toObject();
                    QJsonObject sockopt = stream.value(QStringLiteral("sockopt")).toObject();
                    sockopt.remove(QStringLiteral("mark"));
                    stream.insert(QStringLiteral("sockopt"), sockopt);
                    o->insert(QStringLiteral("streamSettings"), stream);
                });
        });
        rejectedRedirect(QStringLiteral("redirect blackhole mark"), [](QJsonObject &c) {
            replaceOutbound(
                &c,
                [](const QJsonObject &o) {
                    return o.value(QStringLiteral("protocol")).toString()
                           == QLatin1String("blackhole");
                },
                [](QJsonObject *o) {
                    QJsonObject stream;
                    QJsonObject sockopt;
                    sockopt.insert(QStringLiteral("mark"), CaptureMode::kDefaultMark);
                    stream.insert(QStringLiteral("sockopt"), sockopt);
                    o->insert(QStringLiteral("streamSettings"), stream);
                });
        });
        rejectedRedirect(QStringLiteral("redirect ipv6 mark mismatch"), [](QJsonObject &c) {
            replaceOutbound(
                &c,
                [](const QJsonObject &o) {
                    return o.value(QStringLiteral("protocol")).toString()
                           == QLatin1String("freedom");
                },
                [](QJsonObject *o) {
                    QJsonObject stream =
                        o->value(QStringLiteral("streamSettings")).toObject();
                    QJsonObject sockopt = stream.value(QStringLiteral("sockopt")).toObject();
                    sockopt.insert(QStringLiteral("mark"), 1);
                    stream.insert(QStringLiteral("sockopt"), sockopt);
                    o->insert(QStringLiteral("streamSettings"), stream);
                });
        });
    }

    void tamperedTunConfigAndRequestAreRejected()
    {
        const Fixture tunFixture = makeFixture(Mode::Tun);
        QString detail;

        auto rejectedConfig = [&](const QString &label,
                                  const std::function<void(QJsonObject &)> &mutate) {
            QJsonObject request = tunFixture.request;
            QJsonObject config = tunFixture.config;
            mutate(config);
            setConfig(&request, config);
            QVERIFY2(requestRejected(request, &detail),
                     qPrintable(label + QStringLiteral(": ") + detail));
        };
        auto rejectedRequest = [&](const QString &label,
                                   const std::function<void(QJsonObject &)> &mutate) {
            QJsonObject request = tunFixture.request;
            mutate(request);
            QVERIFY2(requestRejected(request, &detail),
                     qPrintable(label + QStringLiteral(": ") + detail));
        };
        auto replaceTunSettings = [](QJsonObject *config,
                                     const std::function<void(QJsonObject *)> &mutate) {
            replaceInbound(config, QStringLiteral("tun-in"), [&](QJsonObject *in) {
                QJsonObject settings = in->value(QStringLiteral("settings")).toObject();
                mutate(&settings);
                in->insert(QStringLiteral("settings"), settings);
            });
        };

        rejectedConfig(QStringLiteral("gateway as string"), [&](QJsonObject &c) {
            replaceTunSettings(&c, [](QJsonObject *s) {
                s->insert(QStringLiteral("gateway"),
                          QStringLiteral("198.18.0.1/15"));
            });
        });
        rejectedConfig(QStringLiteral("gateway empty array"), [&](QJsonObject &c) {
            replaceTunSettings(&c, [](QJsonObject *s) {
                s->insert(QStringLiteral("gateway"), QJsonArray());
            });
        });
        rejectedConfig(QStringLiteral("gateway non-string element"), [&](QJsonObject &c) {
            replaceTunSettings(&c, [](QJsonObject *s) {
                s->insert(QStringLiteral("gateway"), QJsonArray{ 123 });
            });
        });
        rejectedConfig(QStringLiteral("routing table as string"), [&](QJsonObject &c) {
            replaceTunSettings(&c, [](QJsonObject *s) {
                s->insert(QStringLiteral("autoSystemRoutingTable"),
                          QStringLiteral("0.0.0.0/0"));
            });
        });
        rejectedConfig(QStringLiteral("routing table non-string"), [&](QJsonObject &c) {
            replaceTunSettings(&c, [](QJsonObject *s) {
                s->insert(QStringLiteral("autoSystemRoutingTable"), QJsonArray{ true });
            });
        });
        rejectedConfig(QStringLiteral("autoOutboundsInterface bool"), [&](QJsonObject &c) {
            replaceTunSettings(&c, [](QJsonObject *s) {
                s->insert(QStringLiteral("autoOutboundsInterface"), true);
            });
        });
        rejectedConfig(QStringLiteral("autoSystemDnsToGateway string"), [&](QJsonObject &c) {
            replaceTunSettings(&c, [](QJsonObject *s) {
                s->insert(QStringLiteral("autoSystemDnsToGateway"),
                          QStringLiteral("true"));
            });
        });
        rejectedConfig(QStringLiteral("autoRoute false"), [&](QJsonObject &c) {
            replaceTunSettings(&c, [](QJsonObject *s) {
                s->insert(QStringLiteral("autoRoute"), false);
            });
        });
        rejectedConfig(QStringLiteral("autoRoute string"), [&](QJsonObject &c) {
            replaceTunSettings(&c, [](QJsonObject *s) {
                s->insert(QStringLiteral("autoRoute"), QStringLiteral("true"));
            });
        });
        rejectedConfig(QStringLiteral("MTU out of range"), [&](QJsonObject &c) {
            replaceTunSettings(&c, [](QJsonObject *s) {
                s->insert(QStringLiteral("MTU"), 575);
            });
        });
        rejectedConfig(QStringLiteral("MTU string"), [&](QJsonObject &c) {
            replaceTunSettings(&c, [](QJsonObject *s) {
                s->insert(QStringLiteral("MTU"), QStringLiteral("1500"));
            });
        });
        rejectedConfig(QStringLiteral("device name mismatch"), [&](QJsonObject &c) {
            replaceTunSettings(&c, [](QJsonObject *s) {
                s->insert(QStringLiteral("name"), QStringLiteral("other0"));
            });
        });
        rejectedConfig(QStringLiteral("dns as string"), [&](QJsonObject &c) {
            replaceTunSettings(&c, [](QJsonObject *s) {
                s->insert(QStringLiteral("dns"), QStringLiteral("1.1.1.1"));
            });
        });
        rejectedConfig(QStringLiteral("dns DoH URL"), [&](QJsonObject &c) {
            replaceTunSettings(&c, [](QJsonObject *s) {
                s->insert(QStringLiteral("dns"),
                          QJsonArray{ QStringLiteral("https://1.1.1.1/dns-query") });
            });
        });
        rejectedConfig(QStringLiteral("tun mark injected"), [&](QJsonObject &c) {
            replaceOutbound(
                &c,
                [](const QJsonObject &o) {
                    return o.value(QStringLiteral("protocol")).toString()
                           == QLatin1String("freedom");
                },
                [](QJsonObject *o) {
                    QJsonObject stream;
                    QJsonObject sockopt;
                    sockopt.insert(QStringLiteral("mark"), CaptureMode::kDefaultMark);
                    stream.insert(QStringLiteral("sockopt"), sockopt);
                    o->insert(QStringLiteral("streamSettings"), stream);
                });
        });
        rejectedConfig(QStringLiteral("tun inbound mark injected"), [&](QJsonObject &c) {
            replaceInbound(&c, QStringLiteral("tun-in"), [](QJsonObject *in) {
                QJsonObject stream;
                QJsonObject sockopt;
                sockopt.insert(QStringLiteral("mark"), CaptureMode::kDefaultMark);
                stream.insert(QStringLiteral("sockopt"), sockopt);
                in->insert(QStringLiteral("streamSettings"), stream);
            });
        });
        rejectedConfig(QStringLiteral("tun echSockopt mark injected"), [&](QJsonObject &c) {
            replaceOutbound(
                &c,
                [](const QJsonObject &o) {
                    return o.value(QStringLiteral("tag")).toString()
                           == QLatin1String("proxy");
                },
                [](QJsonObject *o) {
                    QJsonObject stream =
                        o->value(QStringLiteral("streamSettings")).toObject();
                    QJsonObject tls = stream.value(QStringLiteral("tlsSettings")).toObject();
                    QJsonObject echSockopt;
                    echSockopt.insert(QStringLiteral("mark"), CaptureMode::kDefaultMark);
                    tls.insert(QStringLiteral("echSockopt"), echSockopt);
                    stream.insert(QStringLiteral("tlsSettings"), tls);
                    o->insert(QStringLiteral("streamSettings"), stream);
                });
        });
        rejectedConfig(QStringLiteral("missing socks inbound"), [&](QJsonObject &c) {
            removeInbound(&c, QStringLiteral("socks"));
        });
        rejectedConfig(QStringLiteral("tun protocol tampered"), [&](QJsonObject &c) {
            replaceInbound(&c, QStringLiteral("tun-in"), [](QJsonObject *in) {
                in->insert(QStringLiteral("protocol"), QStringLiteral("socks"));
            });
        });
        rejectedConfig(QStringLiteral("tun-in missing"), [&](QJsonObject &c) {
            removeInbound(&c, QStringLiteral("tun-in"));
        });

        rejectedRequest(QStringLiteral("tunGateway number"), [](QJsonObject &r) {
            r.insert(QStringLiteral("tunGateway"), 123);
        });
        rejectedRequest(QStringLiteral("tunDevice malicious"), [](QJsonObject &r) {
            r.insert(QStringLiteral("tunDevice"), QStringLiteral("xraya-tun;rm -rf /"));
        });
        rejectedRequest(QStringLiteral("tunDevice space"), [](QJsonObject &r) {
            r.insert(QStringLiteral("tunDevice"), QStringLiteral("eth 0"));
        });
        rejectedRequest(QStringLiteral("tunMtu 575"), [](QJsonObject &r) {
            r.insert(QStringLiteral("tunMtu"), 575);
        });
        rejectedRequest(QStringLiteral("tunMtu 1.5"), [](QJsonObject &r) {
            r.insert(QStringLiteral("tunMtu"), 1.5);
        });
        rejectedRequest(QStringLiteral("routing table string"), [](QJsonObject &r) {
            r.insert(QStringLiteral("tunAutoSystemRoutingTable"),
                     QStringLiteral("0.0.0.0/0"));
        });
        rejectedRequest(QStringLiteral("routing table empty"), [](QJsonObject &r) {
            r.insert(QStringLiteral("tunAutoSystemRoutingTable"), QJsonArray());
        });
        rejectedRequest(QStringLiteral("routing table element number"), [](QJsonObject &r) {
            r.insert(QStringLiteral("tunAutoSystemRoutingTable"), QJsonArray{ 1 });
        });
        rejectedRequest(QStringLiteral("tunOutboundsInterface malicious"), [](QJsonObject &r) {
            r.insert(QStringLiteral("tunOutboundsInterface"),
                     QStringLiteral("eth 0"));
        });
        rejectedRequest(QStringLiteral("tunSystemDnsToGateway string"), [](QJsonObject &r) {
            r.insert(QStringLiteral("tunSystemDnsToGateway"), QStringLiteral("true"));
        });
        rejectedRequest(QStringLiteral("tunDevice newline"), [](QJsonObject &r) {
            r.insert(QStringLiteral("tunDevice"), QStringLiteral("tun\nin"));
        });
        rejectedRequest(QStringLiteral("tunDevice too long"), [](QJsonObject &r) {
            r.insert(QStringLiteral("tunDevice"), QStringLiteral("abcdefghijklmnop"));
        });
        rejectedRequest(QStringLiteral("TUN capturePort nonzero"), [](QJsonObject &r) {
            r.insert(QStringLiteral("capturePort"), 10810);
        });
    }

    void simpleRequestsAndResponsesValidate()
    {
        QString message;
        QString op;
        quint64 id = 0;
        const QJsonObject hello = CaptureIpc::buildSimpleRequest(9, QStringLiteral("hello"));
        QVERIFY(CaptureIpc::validateSimpleRequest(hello, &op, &id, &message).isEmpty());
        QCOMPARE(op, QStringLiteral("hello"));
        QCOMPARE(id, quint64(9));
        QVERIFY(message.isEmpty());

        QJsonObject badVersion = hello;
        badVersion.insert(QStringLiteral("v"), 2);
        QCOMPARE(CaptureIpc::validateSimpleRequest(badVersion, &op, &id, &message),
                 QString::fromLatin1(CaptureIpc::kErrProto));
        QVERIFY(!message.isEmpty());

        QJsonObject badOp = hello;
        badOp.insert(QStringLiteral("op"), QStringLiteral("exec"));
        QCOMPARE(CaptureIpc::validateSimpleRequest(badOp, &op, &id, &message),
                 QString::fromLatin1(CaptureIpc::kErrProto));

        QJsonObject badId = hello;
        badId.insert(QStringLiteral("id"), -1);
        QCOMPARE(CaptureIpc::validateSimpleRequest(badId, &op, &id, &message),
                 QString::fromLatin1(CaptureIpc::kErrProto));

        Mode mode = Mode::LocalOnly;
        CaptureMode::Options options;
        QJsonObject config;
        const QString enableError = CaptureIpc::validateEnableRequest(
            hello, &mode, &options, &config, &message);
        QVERIFY2(!enableError.isEmpty(), "validateEnableRequest must reject non-enable requests");

        QJsonObject parsed;
        QString parseError;
        const QByteArray frame =
            CaptureIpc::encodeFrame(QJsonObject{ { QStringLiteral("id"), 12 },
                                                 { QStringLiteral("ok"), true } });
        QVERIFY(frame.endsWith('\n'));
        QVERIFY(CaptureIpc::parseResponse(frame, &parsed, &parseError));
        QCOMPARE(parsed.value(QStringLiteral("id")).toInt(), 12);
        QCOMPARE(parsed.value(QStringLiteral("ok")).toBool(), true);
        QVERIFY(parseError.isEmpty());

        for (const QByteArray &invalid :
             { QByteArray(), QByteArray("{"), QByteArray("not json"),
               QByteArray("[]"), QByteArray("null"), QByteArray("\"text\"") }) {
            QJsonObject response;
            QString error;
            QVERIFY2(!CaptureIpc::parseResponse(invalid, &response, &error),
                     qPrintable(QStringLiteral("Invalid JSON was not rejected: %1")
                                    .arg(QString::fromUtf8(invalid))));
            QVERIFY2(!error.isEmpty(), "parseResponse rejection must include a reason");
        }

        const QByteArray exactLimit(CaptureMode::kMaxFrameBytes, ' ');
        QVERIFY(CaptureIpc::frameWithinLimit(exactLimit));
        const QByteArray overLimit(CaptureMode::kMaxFrameBytes + 1, ' ');
        QVERIFY(!CaptureIpc::frameWithinLimit(overLimit));
        QJsonObject response;
        QString error;
        QVERIFY(!CaptureIpc::parseResponse(overLimit, &response, &error));
        QVERIFY2(error.contains(QStringLiteral("65536")), qPrintable(error));
    }

    void logEventPayloadIsValidatedAndTruncatedSafely()
    {
        const QJsonObject event = CaptureIpc::buildEvent(
            QStringLiteral("log"),
            { { QStringLiteral("message"), QStringLiteral("helper line") } });
        QCOMPARE(event.value(QStringLiteral("id")).toInt(), 0);
        QCOMPARE(event.value(QStringLiteral("event")).toString(), QStringLiteral("log"));
        QString message;
        QString error;
        QVERIFY(CaptureIpc::validateLogEvent(event, &message, &error).isEmpty());
        QCOMPARE(message, QStringLiteral("helper line"));
        QVERIFY(error.isEmpty());

        QJsonObject missing = event;
        missing.remove(QStringLiteral("message"));
        error.clear();
        QCOMPARE(CaptureIpc::validateLogEvent(missing, &message, &error),
                 QString::fromLatin1(CaptureIpc::kErrParam));
        QVERIFY(!error.isEmpty());

        QJsonObject wrongType = event;
        wrongType.insert(QStringLiteral("message"), 123);
        QCOMPARE(CaptureIpc::validateLogEvent(wrongType, &message, &error),
                 QString::fromLatin1(CaptureIpc::kErrParam));

        QJsonObject wrongEvent = event;
        wrongEvent.insert(QStringLiteral("event"), QStringLiteral("ready"));
        QCOMPARE(CaptureIpc::validateLogEvent(wrongEvent, &message, &error),
                 QString::fromLatin1(CaptureIpc::kErrProto));

        QJsonObject tooLong = CaptureIpc::buildEvent(
            QStringLiteral("log"),
            { { QStringLiteral("message"),
                QString(CaptureIpc::kMaxLogMessageBytes + 1, QLatin1Char('x')) } });
        error.clear();
        QCOMPARE(CaptureIpc::validateLogEvent(tooLong, &message, &error),
                 QString::fromLatin1(CaptureIpc::kErrParam));
        QVERIFY(error.contains(QString::number(CaptureIpc::kMaxLogMessageBytes)));

        QCOMPARE(CaptureIpc::truncateLogMessage(QStringLiteral("short line"), 64),
                 QStringLiteral("short line"));
        const QString longAscii = CaptureIpc::truncateLogMessage(
            QString(5000, QLatin1Char('a')), CaptureIpc::kMaxLogMessageBytes);
        QVERIFY(longAscii.toUtf8().size() <= CaptureIpc::kMaxLogMessageBytes);
        QVERIFY(longAscii.endsWith(QStringLiteral("[truncated]")));

        const QString multibyteSource = QString(QChar(0x00E9)).repeated(3000);
        const QString longUtf8 = CaptureIpc::truncateLogMessage(
            multibyteSource, CaptureIpc::kMaxLogMessageBytes);
        QVERIFY(longUtf8.toUtf8().size() <= CaptureIpc::kMaxLogMessageBytes);
        QVERIFY(!longUtf8.contains(QChar(0xFFFD)));
        QVERIFY(longUtf8.endsWith(QStringLiteral("[truncated]")));
    }
};

namespace {

struct CaptureModeOverridesReset
{
    ~CaptureModeOverridesReset() { CaptureMode::clearTestingOverrides(); }
};

bool writeExecutableTestFile(const QString &path)
{
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate))
        return false;
    file.write("#!/bin/sh\nexit 0\n");
    file.close();
    return QFile::setPermissions(path, QFileDevice::ReadOwner | QFileDevice::WriteOwner
                                           | QFileDevice::ExeOwner);
}

CaptureMode::Options makeRedirectOptions()
{
    CaptureMode::Options options;
    options.capturePort = 23456;
    options.socksPort = 20808;
    options.httpPort = 20809;
    options.apiPort = 20085;
    options.xrayPath = QStringLiteral("/usr/bin/xray");
    return options;
}

class FakeCaptureIpcServer
{
public:
    QLocalServer server;
    QLocalSocket *client = nullptr;
    QByteArray buffer;
    QList<QJsonObject> requests;
    std::function<QList<QJsonObject>(const QJsonObject &)> responder;

    bool listen(const QString &path)
    {
        if (!server.listen(path))
            return false;
        QObject::connect(&server, &QLocalServer::newConnection, &server, [this]() {
            while (server.hasPendingConnections()) {
                QLocalSocket *accepted = server.nextPendingConnection();
                client = accepted;
                QObject::connect(accepted, &QLocalSocket::readyRead, &server,
                                 [this]() { onReadyRead(); });
                QObject::connect(accepted, &QLocalSocket::disconnected, &server,
                                 [this, accepted]() {
                                     if (client == accepted)
                                         client = nullptr;
                                     accepted->deleteLater();
                                 });
            }
        });
        return true;
    }

    void onReadyRead()
    {
        if (client == nullptr)
            return;
        buffer.append(client->readAll());
        int newline = buffer.indexOf('\n');
        while (newline >= 0) {
            const QByteArray line = buffer.left(newline);
            buffer.remove(0, newline + 1);
            QJsonObject request;
            QString error;
            if (CaptureIpc::parseResponse(line, &request, &error)) {
                requests.append(request);
                if (responder)
                    sendReplies(responder(request));
            }
            newline = buffer.indexOf('\n');
        }
    }

    void sendReplies(const QList<QJsonObject> &replies)
    {
        if (client == nullptr)
            return;
        for (const QJsonObject &reply : replies)
            client->write(CaptureIpc::encodeFrame(reply));
        client->flush();
    }
};

QJsonObject makeOkReply(const QJsonObject &request)
{
    QJsonObject reply;
    reply.insert(QStringLiteral("id"), request.value(QStringLiteral("id")));
    reply.insert(QStringLiteral("ok"), true);
    return reply;
}

} // namespace

class CaptureModeProtocolTest : public QObject
{
    Q_OBJECT

private slots:
    void probeDistinguishesMissingSocketNodeFromLiveListener()
    {
        if (!CaptureMode::isLinuxPlatform())
            QSKIP("AF_UNIX listener evidence requires Linux /proc/net/unix");

        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString path = dir.filePath(QStringLiteral("capture.sock"));
        QLocalServer live;
        QVERIFY2(live.listen(path), qPrintable(live.errorString()));

        CaptureModeOverridesReset resetGuard;
        CaptureMode::setSocketPathForTesting(path);
        CaptureMode::Capabilities caps = CaptureMode::probe();
        QCOMPARE(caps.helperSocket, true);
        QCOMPARE(caps.helperListener, CaptureMode::ListenerState::Listening);

        QCOMPARE(::unlink(QFile::encodeName(path).constData()), 0);
        caps = CaptureMode::probe();
        QCOMPARE(caps.helperSocket, false);
        QCOMPARE(caps.helperListener, CaptureMode::ListenerState::Listening);

        CaptureMode::Capabilities injected = caps;
        injected.linuxPlatform = true;
        injected.helperInstalled = true;
        injected.inWheelGroup = true;
        injected.tunDevice = true;
        injected.nft = true;
        injected.iptables = false;
        injected.backend = CaptureMode::Backend::Nftables;
        injected.nftTproxy = CaptureMode::KernelSupport::Available;
        CaptureMode::setCapabilitiesForTesting(injected);
        QVERIFY(!CaptureMode::isSupported(CaptureMode::Mode::Tun));
        const QString reason =
            CaptureMode::unsupportedReason(CaptureMode::Mode::Tun);
        QVERIFY2(reason.contains(QStringLiteral("节点缺失")), qPrintable(reason));
        QVERIFY2(reason.contains(QStringLiteral("重启")), qPrintable(reason));
    }

    void probeRecognizesConfiguredHelperExecutable()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString script = dir.filePath(QStringLiteral("custom-helper"));
        QVERIFY(writeExecutableTestFile(script));

        const QByteArray previous = qgetenv("XRAYA_CAPTURE_HELPER");
        qputenv("XRAYA_CAPTURE_HELPER", QFile::encodeName(script));
        CaptureMode::clearTestingOverrides();
        const CaptureMode::Capabilities caps = CaptureMode::probe();
        if (previous.isNull())
            qunsetenv("XRAYA_CAPTURE_HELPER");
        else
            qputenv("XRAYA_CAPTURE_HELPER", previous);
        QVERIFY2(caps.helperInstalled,
                 "probe must recognize a stat-only XRAYA_CAPTURE_HELPER override");
    }

    void helperAvailabilityStatesProduceActionableReasons()
    {
        CaptureModeOverridesReset resetGuard;
        const auto baseCaps = []() {
            CaptureMode::Capabilities caps;
            caps.linuxPlatform = true;
            caps.helperInstalled = true;
            caps.helperSocket = true;
            caps.helperListener = CaptureMode::ListenerState::Listening;
            caps.inWheelGroup = true;
            caps.tunDevice = true;
            caps.nft = true;
            caps.iptables = false;
            caps.backend = CaptureMode::Backend::Nftables;
            caps.nftTproxy = CaptureMode::KernelSupport::Available;
            return caps;
        };

        CaptureMode::setCapabilitiesForTesting(baseCaps());
        QVERIFY(CaptureMode::isSupported(CaptureMode::Mode::Tproxy));

        CaptureMode::Capabilities caps = baseCaps();
        caps.helperInstalled = false;
        caps.helperSocket = false;
        caps.helperListener = CaptureMode::ListenerState::Unknown;
        CaptureMode::setCapabilitiesForTesting(caps);
        QVERIFY(!CaptureMode::isSupported(CaptureMode::Mode::Tproxy));
        const QString notInstalled = CaptureMode::unsupportedReason(CaptureMode::Mode::Tproxy);
        QVERIFY2(notInstalled.contains(QStringLiteral("未安装接管助手")),
                 qPrintable(notInstalled));
        QVERIFY2(notInstalled.contains(QStringLiteral("xraya-capture-helper")),
                 qPrintable(notInstalled));

        caps = baseCaps();
        caps.helperSocket = false;
        caps.helperListener = CaptureMode::ListenerState::NotListening;
        CaptureMode::setCapabilitiesForTesting(caps);
        const QString notStarted = CaptureMode::unsupportedReason(CaptureMode::Mode::Tproxy);
        QVERIFY2(notStarted.contains(QStringLiteral("socket 不存在")), qPrintable(notStarted));
        QVERIFY2(notStarted.contains(QStringLiteral("未启动")), qPrintable(notStarted));

        caps = baseCaps();
        caps.helperListener = CaptureMode::ListenerState::NotListening;
        CaptureMode::setCapabilitiesForTesting(caps);
        const QString stale = CaptureMode::unsupportedReason(CaptureMode::Mode::Tproxy);
        QVERIFY2(stale.contains(QStringLiteral("无人监听")), qPrintable(stale));
        QVERIFY2(stale.contains(QStringLiteral("xraya-captured.socket")), qPrintable(stale));

        caps = baseCaps();
        caps.helperSocket = false;
        caps.helperSocketAccessDenied = true;
        caps.helperListener = CaptureMode::ListenerState::Unknown;
        CaptureMode::setCapabilitiesForTesting(caps);
        const QString denied = CaptureMode::unsupportedReason(CaptureMode::Mode::Tproxy);
        QVERIFY2(denied.contains(QStringLiteral("wheel")), qPrintable(denied));
        QVERIFY2(denied.contains(QStringLiteral("0660")), qPrintable(denied));
    }

    void handshakeReportsRunningHelperState()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString path = dir.filePath(QStringLiteral("capture.sock"));
        FakeCaptureIpcServer fake;
        QVERIFY2(fake.listen(path), qPrintable(fake.server.errorString()));
        fake.responder = [](const QJsonObject &request) -> QList<QJsonObject> {
            const QString op = request.value(QStringLiteral("op")).toString();
            if (op == QLatin1String("cleanup"))
                return {};
            QJsonObject reply = makeOkReply(request);
            if (op == QLatin1String("hello")) {
                reply.insert(QStringLiteral("v"), CaptureMode::kProtocolVersion);
                reply.insert(QStringLiteral("helperVersion"), QStringLiteral(XRAYA_VERSION));
                reply.insert(QStringLiteral("dirty"), false);
                reply.insert(QStringLiteral("active"), true);
                reply.insert(QStringLiteral("state"), QStringLiteral("active"));
                reply.insert(QStringLiteral("mode"),
                             static_cast<int>(CaptureMode::Mode::Tproxy));
                reply.insert(QStringLiteral("capturePort"), 12345);
                reply.insert(QStringLiteral("backend"), QStringLiteral("nft"));
            }
            return { reply };
        };

        CaptureModeOverridesReset resetGuard;
        CaptureMode::setSocketPathForTesting(path);
        CaptureMode mode;
        QSignalSpy cleanupSpy(&mode, &CaptureMode::cleanupFinished);
        mode.cleanupResidualAsync();

        QTRY_COMPARE_WITH_TIMEOUT(static_cast<int>(fake.requests.size()), 2, 3000);
        QCOMPARE(mode.helperStatus().known, true);
        QCOMPARE(mode.helperStatus().state, CaptureMode::State::Active);
        QCOMPARE(mode.helperStatus().mode, CaptureMode::Mode::Tproxy);
        QCOMPARE(mode.helperStatus().capturePort, 12345);
        QCOMPARE(mode.helperStatus().backend, CaptureMode::Backend::Nftables);
        QCOMPARE(mode.helperDirty(), false);
        QCOMPARE(mode.helperVersion(), QStringLiteral(XRAYA_VERSION));

        QJsonObject cleanupReply = makeOkReply(fake.requests.at(1));
        cleanupReply.insert(QStringLiteral("cleaned"), false);
        fake.sendReplies({ cleanupReply });
        QTRY_COMPARE_WITH_TIMEOUT(cleanupSpy.count(), 1, 2000);
        QCOMPARE(cleanupSpy.at(0).at(2).toInt(), 0);
        QCOMPARE(mode.helperStatus().state, CaptureMode::State::Disconnected);
    }

    void kernelModuleDiagnosticsMentionRebootAndModules()
    {
        CaptureModeOverridesReset resetGuard;
        CaptureMode::Capabilities caps;
        caps.linuxPlatform = true;
        caps.helperInstalled = true;
        caps.helperSocket = true;
        caps.inWheelGroup = true;
        caps.tunDevice = false;
        caps.nft = true;
        caps.iptables = false;
        caps.backend = CaptureMode::Backend::Nftables;
        caps.nftTproxy = CaptureMode::KernelSupport::Missing;
        CaptureMode::setCapabilitiesForTesting(caps);

        QVERIFY(!CaptureMode::isSupported(CaptureMode::Mode::Tun));
        const QString tunReason =
            CaptureMode::unsupportedReason(CaptureMode::Mode::Tun);
        QVERIFY2(tunReason.contains(QStringLiteral("/dev/net/tun")), qPrintable(tunReason));
        QVERIFY2(tunReason.contains(QStringLiteral("modprobe tun")), qPrintable(tunReason));
        QVERIFY2(tunReason.contains(QStringLiteral("重启")), qPrintable(tunReason));

        QVERIFY(!CaptureMode::isSupported(CaptureMode::Mode::Tproxy));
        const QString tproxyReason =
            CaptureMode::unsupportedReason(CaptureMode::Mode::Tproxy);
        QVERIFY2(tproxyReason.contains(QStringLiteral("nft_tproxy")), qPrintable(tproxyReason));
        QVERIFY2(tproxyReason.contains(QStringLiteral("modprobe nft_tproxy")),
                 qPrintable(tproxyReason));
        QVERIFY2(tproxyReason.contains(QStringLiteral("重启")), qPrintable(tproxyReason));

        caps.helperListener = CaptureMode::ListenerState::NotListening;
        caps.tunDevice = true;
        caps.nftTproxy = CaptureMode::KernelSupport::Available;
        CaptureMode::setCapabilitiesForTesting(caps);
        QVERIFY(!CaptureMode::isSupported(CaptureMode::Mode::Tun));
        const QString listenerReason =
            CaptureMode::unsupportedReason(CaptureMode::Mode::Tun);
        QVERIFY2(listenerReason.contains(QStringLiteral("无人监听")), qPrintable(listenerReason));
        QVERIFY2(listenerReason.contains(QStringLiteral("xraya-captured.socket")),
                 qPrintable(listenerReason));

        caps.helperSocket = false;
        caps.helperSocketAccessDenied = true;
        caps.helperListener = CaptureMode::ListenerState::Unknown;
        CaptureMode::setCapabilitiesForTesting(caps);
        QVERIFY(!CaptureMode::isSupported(CaptureMode::Mode::Tun));
        const QString accessReason =
            CaptureMode::unsupportedReason(CaptureMode::Mode::Tun);
        QVERIFY2(accessReason.contains(QStringLiteral("wheel")), qPrintable(accessReason));
        QVERIFY2(accessReason.contains(QStringLiteral("0660")), qPrintable(accessReason));
    }

    void handshakePrecedesCleanupAndExposesDirtyState()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString path = dir.filePath(QStringLiteral("capture.sock"));
        FakeCaptureIpcServer fake;
        QVERIFY2(fake.listen(path), qPrintable(fake.server.errorString()));
        fake.responder = [](const QJsonObject &request) -> QList<QJsonObject> {
            const QString op = request.value(QStringLiteral("op")).toString();
            if (op == QLatin1String("cleanup"))
                return {};
            QJsonObject reply = makeOkReply(request);
            if (op == QLatin1String("hello")) {
                reply.insert(QStringLiteral("v"), CaptureMode::kProtocolVersion);
                reply.insert(QStringLiteral("helperVersion"), QStringLiteral(XRAYA_VERSION));
                reply.insert(QStringLiteral("dirty"), true);
                reply.insert(QStringLiteral("active"), false);
                reply.insert(QStringLiteral("state"), QStringLiteral("failed"));
                reply.insert(QStringLiteral("mode"), static_cast<int>(Mode::Tproxy));
                reply.insert(QStringLiteral("capturePort"), 10810);
                reply.insert(QStringLiteral("backend"), QStringLiteral("nft"));
                reply.insert(QStringLiteral("lastError"),
                             QString::fromLatin1(CaptureIpc::kErrRollback));
            }
            return { reply };
        };

        CaptureModeOverridesReset resetGuard;
        CaptureMode::setSocketPathForTesting(path);
        CaptureMode mode;
        QSignalSpy cleanupSpy(&mode, &CaptureMode::cleanupFinished);
        mode.cleanupResidualAsync();

        QTRY_COMPARE_WITH_TIMEOUT(static_cast<int>(fake.requests.size()), 2, 3000);
        QCOMPARE(fake.requests.at(0).value(QStringLiteral("op")).toString(),
                 QStringLiteral("hello"));
        QCOMPARE(fake.requests.at(1).value(QStringLiteral("op")).toString(),
                 QStringLiteral("cleanup"));
        QCOMPARE(mode.helperStatus().known, true);
        QCOMPARE(mode.helperStatus().protocolVersion, CaptureMode::kProtocolVersion);
        QCOMPARE(mode.helperVersion(), QStringLiteral(XRAYA_VERSION));
        QCOMPARE(mode.helperDirty(), true);
        QCOMPARE(mode.helperStatus().state, CaptureMode::State::Failed);
        QCOMPARE(mode.helperStatus().mode, CaptureMode::Mode::Tproxy);
        QCOMPARE(mode.helperStatus().capturePort, 10810);
        QCOMPARE(mode.helperStatus().backend, CaptureMode::Backend::Nftables);

        QJsonObject cleanupReply;
        cleanupReply.insert(QStringLiteral("id"),
                            fake.requests.at(1).value(QStringLiteral("id")));
        cleanupReply.insert(QStringLiteral("ok"), true);
        cleanupReply.insert(QStringLiteral("cleaned"), true);
        fake.sendReplies({ cleanupReply });

        QTRY_COMPARE_WITH_TIMEOUT(cleanupSpy.count(), 1, 2000);
        QCOMPARE(cleanupSpy.at(0).at(1).toBool(), true);
        QCOMPARE(cleanupSpy.at(0).at(2).toInt(), 0);
        QVERIFY(!mode.helperDirty());
        QCOMPARE(mode.helperStatus().state, CaptureMode::State::Disconnected);
    }

    void versionMismatchRejectedBeforeRequests_data()
    {
        QTest::addColumn<int>("protocol");
        QTest::addColumn<QString>("helperVersion");
        QTest::newRow("protocol-mismatch")
            << (CaptureMode::kProtocolVersion + 1) << QStringLiteral(XRAYA_VERSION);
        QTest::newRow("helper-version-mismatch")
            << CaptureMode::kProtocolVersion << QStringLiteral("9.9.9");
        QTest::newRow("missing-metadata") << -1 << QString();
    }

    void versionMismatchRejectedBeforeRequests()
    {
        QFETCH(int, protocol);
        QFETCH(QString, helperVersion);

        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString path = dir.filePath(QStringLiteral("capture.sock"));
        FakeCaptureIpcServer fake;
        QVERIFY2(fake.listen(path), qPrintable(fake.server.errorString()));
        fake.responder = [protocol, helperVersion](const QJsonObject &request) {
            QJsonObject reply = makeOkReply(request);
            if (request.value(QStringLiteral("op")).toString() == QLatin1String("hello")
                && protocol >= 0) {
                reply.insert(QStringLiteral("v"), protocol);
                reply.insert(QStringLiteral("helperVersion"), helperVersion);
                reply.insert(QStringLiteral("dirty"), false);
                reply.insert(QStringLiteral("state"), QStringLiteral("disconnected"));
            }
            return QList<QJsonObject>{ reply };
        };

        CaptureModeOverridesReset resetGuard;
        CaptureMode::setSocketPathForTesting(path);
        CaptureMode mode;
        QSignalSpy cleanupSpy(&mode, &CaptureMode::cleanupFinished);
        mode.cleanupResidualAsync();

        QTRY_COMPARE_WITH_TIMEOUT(cleanupSpy.count(), 1, 3000);
        QCOMPARE(cleanupSpy.at(0).at(2).toInt(),
                 static_cast<int>(CaptureMode::ErrorCode::ProtocolError));
        const QString message = cleanupSpy.at(0).at(3).toString();
        QVERIFY2(message.contains(QStringLiteral("mismatch"), Qt::CaseInsensitive)
                     || message.contains(QStringLiteral("missing"),
                                         Qt::CaseInsensitive),
                 qPrintable(message));
        QVERIFY2(message.contains(QStringLiteral("restart")), qPrintable(message));
        QCOMPARE(static_cast<int>(fake.requests.size()), 1);
        QCOMPARE(fake.requests.first().value(QStringLiteral("op")).toString(),
                 QStringLiteral("hello"));
        QVERIFY2(mode.helperStatus().diagnostic.contains(QStringLiteral("mismatch"),
                                                         Qt::CaseInsensitive)
                     || mode.helperStatus().diagnostic.contains(QStringLiteral("missing"),
                                                                Qt::CaseInsensitive),
                 qPrintable(mode.helperStatus().diagnostic));
    }

    void rollbackFailureExposesDirtyState()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString path = dir.filePath(QStringLiteral("capture.sock"));
        FakeCaptureIpcServer fake;
        QVERIFY2(fake.listen(path), qPrintable(fake.server.errorString()));
        fake.responder = [](const QJsonObject &request) {
            const QString op = request.value(QStringLiteral("op")).toString();
            if (op == QLatin1String("cleanup")) {
                QJsonObject error;
                error.insert(QStringLiteral("code"),
                             QString::fromLatin1(CaptureIpc::kErrRollback));
                error.insert(QStringLiteral("message"),
                             QStringLiteral("simulated residual cleanup failure"));
                QJsonObject reply = makeOkReply(request);
                reply.insert(QStringLiteral("ok"), false);
                reply.insert(QStringLiteral("error"), error);
                return QList<QJsonObject>{ reply };
            }
            QJsonObject reply = makeOkReply(request);
            if (op == QLatin1String("hello")) {
                reply.insert(QStringLiteral("v"), CaptureMode::kProtocolVersion);
                reply.insert(QStringLiteral("helperVersion"), QStringLiteral(XRAYA_VERSION));
                reply.insert(QStringLiteral("dirty"), false);
                reply.insert(QStringLiteral("active"), false);
                reply.insert(QStringLiteral("state"), QStringLiteral("disconnected"));
            }
            return QList<QJsonObject>{ reply };
        };

        CaptureModeOverridesReset resetGuard;
        CaptureMode::setSocketPathForTesting(path);
        CaptureMode mode;
        QSignalSpy cleanupSpy(&mode, &CaptureMode::cleanupFinished);
        mode.cleanupResidualAsync();

        QTRY_COMPARE_WITH_TIMEOUT(cleanupSpy.count(), 1, 3000);
        QCOMPARE(cleanupSpy.at(0).at(2).toInt(),
                 static_cast<int>(CaptureMode::ErrorCode::RollbackFailed));
        QVERIFY(mode.helperDirty());
        QCOMPARE(mode.helperStatus().state, CaptureMode::State::Failed);
        QVERIFY2(mode.helperStatus().diagnostic.contains(QStringLiteral("residual cleanup")),
                 qPrintable(mode.helperStatus().diagnostic));
    }

    void permissionErrorIsNotMappedToHelperMissing()
    {
        if (::geteuid() == 0)
            QSKIP("root bypasses Unix socket permission checks");

        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString path = dir.filePath(QStringLiteral("capture.sock"));
        QLocalServer server;
        QVERIFY2(server.listen(path), qPrintable(server.errorString()));
        QCOMPARE(::chmod(QFile::encodeName(path).constData(), 0000), 0);

        CaptureModeOverridesReset resetGuard;
        CaptureMode::setSocketPathForTesting(path);
        CaptureMode mode;
        QSignalSpy enableSpy(&mode, &CaptureMode::enableFinished);
        mode.enableAsync(CaptureMode::Mode::Redirect, makeRedirectOptions(), QJsonObject{});
        QTRY_COMPARE_WITH_TIMEOUT(enableSpy.count(), 1, 3000);
        QCOMPARE(::chmod(QFile::encodeName(path).constData(), 0600), 0);

        const int errorCode = enableSpy.at(0).at(2).toInt();
        const QString message = enableSpy.at(0).at(3).toString();
        QVERIFY2(errorCode == static_cast<int>(CaptureMode::ErrorCode::PeerRejected),
                 qPrintable(QStringLiteral("error code=%1 message=%2")
                                .arg(errorCode)
                                .arg(message)));
        QVERIFY2(message.contains(QStringLiteral("permission"), Qt::CaseInsensitive),
                 qPrintable(message));
    }

    void missingSocketMapsToHelperMissing()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString path = dir.filePath(QStringLiteral("missing.sock"));

        CaptureModeOverridesReset resetGuard;
        CaptureMode::setSocketPathForTesting(path);
        const CaptureMode::Capabilities caps = CaptureMode::probe();
        QCOMPARE(caps.helperSocket, false);

        CaptureMode mode;
        QSignalSpy enableSpy(&mode, &CaptureMode::enableFinished);
        mode.enableAsync(CaptureMode::Mode::Redirect, makeRedirectOptions(), QJsonObject{});
        QTRY_COMPARE_WITH_TIMEOUT(enableSpy.count(), 1, 2000);
        QCOMPARE(enableSpy.at(0).at(2).toInt(),
                 static_cast<int>(CaptureMode::ErrorCode::HelperMissing));
        QVERIFY2(enableSpy.at(0).at(3).toString().contains(QStringLiteral("missing")),
                 qPrintable(enableSpy.at(0).at(3).toString()));
    }

    void staleSocketMapsToHelperUnavailable()
    {
        if (!CaptureMode::isLinuxPlatform())
            QSKIP("AF_UNIX stale node check requires Linux");

        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString path = dir.filePath(QStringLiteral("stale.sock"));
        const QByteArray native = QFile::encodeName(path);
        sockaddr_un address{};
        QVERIFY(native.size() < static_cast<int>(sizeof(address.sun_path)));
        const int fd = ::socket(AF_UNIX, SOCK_STREAM, 0);
        QVERIFY(fd >= 0);
        address.sun_family = AF_UNIX;
        std::memcpy(address.sun_path, native.constData(),
                    static_cast<size_t>(native.size() + 1));
        QCOMPARE(::bind(fd, reinterpret_cast<sockaddr *>(&address), sizeof(address)), 0);
        QCOMPARE(::close(fd), 0);

        CaptureModeOverridesReset resetGuard;
        CaptureMode::setSocketPathForTesting(path);
        const CaptureMode::Capabilities caps = CaptureMode::probe();
        QCOMPARE(caps.helperSocket, true);
        QCOMPARE(caps.helperListener, CaptureMode::ListenerState::NotListening);

        CaptureMode mode;
        QSignalSpy enableSpy(&mode, &CaptureMode::enableFinished);
        mode.enableAsync(CaptureMode::Mode::Redirect, makeRedirectOptions(), QJsonObject{});
        QTRY_COMPARE_WITH_TIMEOUT(enableSpy.count(), 1, 3000);
        ::unlink(native.constData());
        QCOMPARE(enableSpy.at(0).at(2).toInt(),
                 static_cast<int>(CaptureMode::ErrorCode::HelperUnavailable));
    }
};

XRAYA_REGISTER_TEST(CaptureIpcTest)
XRAYA_REGISTER_TEST(CaptureModeProtocolTest)

#include "test_capture_ipc.moc"
