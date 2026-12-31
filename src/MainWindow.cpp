#include "MainWindow.h"

#include "AppLog.h"
#include "BottomSheet.h"
#include "ConnectionController.h"
#include "support/CaptureMode.h"
#include "CoreLocator.h"
#include "MapPane.h"
#include "MapView.h"
#include "ProfilesPage.h"
#include "LatencyProbe.h"
#include "OfflineGeoDb.h"
#include "RealDelayProbe.h"
#include "RouteProbe.h"
#include "RoutingPage.h"
#include "SettingsPage.h"
#include "SpeedSparkline.h"
#include "StatsPoller.h"
#include "SubscriptionDecoder.h"
#include "SubscriptionDialog.h"
#include "Theme.h"
#include "UserLocation.h"
#include "WallpaperLayer.h"
#include "ui/M3.h"

#include "Paths.h"
#include "Profile.h"
#include "ProfileStore.h"
#include "Redact.h"
#include "RoutingRule.h"
#include "Settings.h"
#include "Subscription.h"
#include "SystemProxy.h"
#include "Autostart.h"
#include "UriParser.h"
#include "support/Motion.h"

#include <QAbstractSocket>
#include <QAction>
#include <QActionGroup>
#include <QClipboard>
#include <QCloseEvent>
#include <QColor>
#include <QCoreApplication>
#include <QDir>
#include <QEventLoop>
#include <QFile>
#include <QFontDatabase>
#include <QFontInfo>
#include <QGuiApplication>
#include <QHostInfo>
#include <QHostAddress>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMenu>
#include <QProcess>
#include <QSaveFile>
#include <QSet>
#include <QStandardPaths>
#include <QSysInfo>
#include <QSystemTrayIcon>
#include <QEasingCurve>
#include <QGraphicsOpacityEffect>
#include <QVariantAnimation>
#include <QFileDialog>
#include <QDateTime>
#include <QFileInfo>
#include <QFont>
#include <QApplication>
#include <QIcon>
#include <QNetworkAccessManager>
#include <QNetworkProxy>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QPoint>
#include <QRect>
#include <QUrl>
#include <QUuid>
#include <QFormLayout>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPainter>
#include <QPixmap>
#include <QPlainTextEdit>
#include <QScrollBar>
#include <QTextCharFormat>
#include <QTextCursor>
#include <QTextDocument>
#include <QPushButton>
#include <QSettings>
#include <QSignalBlocker>
#include <QSize>
#include <QSizePolicy>
#include <QStackedWidget>
#include <QStatusBar>
#include <QStyle>
#include <QTimer>
#include <QTime>
#include <QVBoxLayout>
#include <QKeySequence>
#include <QShortcut>

#include <algorithm>
#include <limits>
#include <iterator>
#include <utility>

namespace {

QString coreSourceLogLabel(const QString &source)
{
    if (source == QLatin1String("settings"))
        return QStringLiteral("settings");
    if (source == QLatin1String("qsettings"))
        return QStringLiteral("legacy settings");
    if (source == QLatin1String("app-bin"))
        return QStringLiteral("application bin directory");
    if (source == QLatin1String("app-dir"))
        return QStringLiteral("application directory");
    if (source == QLatin1String("system"))
        return QStringLiteral("system PATH");
    return source;
}

struct NavItem
{
    const char *icon;
    const char *title;
};

const NavItem kNavItems[] = {
    {":/icons/map.svg", "地图"},
    {":/icons/nodes.svg", "节点"},
    {":/icons/layers.svg", "规则"},
    {":/icons/log.svg", "日志"},
    {":/icons/settings.svg", "设置"},
};

constexpr int kButtonIconPixels = 18;

QIcon makeThemedIcon(const QString &resourcePath, const QColor &color,
                     int glyphPixels, int canvasWidth = 0)
{
    const int canvasW = canvasWidth > 0 ? canvasWidth : glyphPixels;

    const QIcon source(resourcePath);
    if (source.isNull())
        return source;

    QPixmap glyph = source.pixmap(QSize(glyphPixels, glyphPixels) * 2);
    if (glyph.isNull())
        return source;
    glyph.setDevicePixelRatio(1.0);

    auto compose = [&glyph, &color, canvasW, glyphPixels](qreal dpr) {
        const QSize device(qRound(canvasW * dpr), qRound(glyphPixels * dpr));

        QPixmap canvas(device);
        canvas.fill(Qt::transparent);

        QPixmap scaled = glyph.scaled(QSize(qRound(glyphPixels * dpr), qRound(glyphPixels * dpr)),
                                      Qt::KeepAspectRatio, Qt::SmoothTransformation);
        scaled.setDevicePixelRatio(1.0);

        QPainter painter(&canvas);
        painter.setRenderHint(QPainter::SmoothPixmapTransform, true);
        const int x = (device.width() - scaled.width()) / 2;
        const int y = (device.height() - scaled.height()) / 2;
        painter.drawPixmap(QPoint(x, y), scaled);
        painter.setCompositionMode(QPainter::CompositionMode_SourceIn);
        painter.fillRect(QRect(QPoint(0, 0), device), color);
        painter.end();

        canvas.setDevicePixelRatio(dpr);
        return canvas;
    };

    QIcon icon;
    icon.addPixmap(compose(2.0));   // 2x
    icon.addPixmap(compose(1.0));   // 1x
    return icon;
}

QFont monoDataFont(int pixelSize)
{
    static const bool hasJetBrainsMono =
        QFontInfo(QFont(QStringLiteral("JetBrains Mono")))
            .family()
            .contains(QStringLiteral("JetBrains Mono"));
    QFont font = hasJetBrainsMono
                     ? QFont(QStringLiteral("JetBrains Mono"))
                     : QFontDatabase::systemFont(QFontDatabase::FixedFont);
    font.setPixelSize(pixelSize);
    return font;
}

QString normalizedSecurityLabel(Security security)
{
    const QString name = securityName(security);
    if (name.compare(QStringLiteral("tls"), Qt::CaseInsensitive) == 0)
        return QStringLiteral("TLS");
    if (name.compare(QStringLiteral("reality"), Qt::CaseInsensitive) == 0)
        return QStringLiteral("Reality");
    return QStringLiteral("无");
}

QString formatDuration(qint64 seconds)
{
    const qint64 safe = qMax<qint64>(0, seconds);
    return QStringLiteral("%1:%2:%3")
        .arg(safe / 3600, 2, 10, QLatin1Char('0'))
        .arg((safe % 3600) / 60, 2, 10, QLatin1Char('0'))
        .arg(safe % 60, 2, 10, QLatin1Char('0'));
}

QString formatBytes(qint64 bytesPerSecond)
{
    if (bytesPerSecond < 0) {
        bytesPerSecond = 0;
    }
    const double value = static_cast<double>(bytesPerSecond);
    if (value < 1024.0) {
        return QStringLiteral("%1 B").arg(bytesPerSecond);
    }
    if (value < 1024.0 * 1024.0) {
        return QStringLiteral("%1 KB").arg(value / 1024.0, 0, 'f', 1);
    }
    if (value < 1024.0 * 1024.0 * 1024.0) {
        return QStringLiteral("%1 MB").arg(value / (1024.0 * 1024.0), 0, 'f', 1);
    }
    return QStringLiteral("%1 GB").arg(value / (1024.0 * 1024.0 * 1024.0), 0, 'f', 2);
}

QString compactRate(const QString &rate)
{
    if (rate.isEmpty() || rate == QStringLiteral("—"))
        return rate;
    QString compact = rate;
    compact.remove(QStringLiteral("/s"));
    compact.remove(QLatin1Char(' '));
    compact.replace(QStringLiteral("MB"), QStringLiteral("M"));
    compact.replace(QStringLiteral("KB"), QStringLiteral("K"));
    compact.replace(QStringLiteral("GB"), QStringLiteral("G"));
    if (compact.endsWith(QLatin1Char('B')))
        compact.chop(1);
    return compact;
}

bool validGeoPoint(double lon, double lat)
{
    if (!qIsFinite(lon) || !qIsFinite(lat))
        return false;
    if (lon < -180.0 || lon > 180.0 || lat < -90.0 || lat > 90.0)
        return false;
    if (qAbs(lon) < 0.0001 && qAbs(lat) < 0.0001)
        return false;
    return true;
}

bool isPrivateOrReservedAddress(const QString &text)
{
    QHostAddress address;
    if (!address.setAddress(text.trimmed()) || address.isNull())
        return false;
    if (address.protocol() == QAbstractSocket::IPv4Protocol) {
        static const QHostAddress k10(QStringLiteral("10.0.0.0"));
        static const QHostAddress k100(QStringLiteral("100.64.0.0"));
        static const QHostAddress k169(QStringLiteral("169.254.0.0"));
        static const QHostAddress k172(QStringLiteral("172.16.0.0"));
        static const QHostAddress k192(QStringLiteral("192.168.0.0"));
        static const QHostAddress k224(QStringLiteral("224.0.0.0"));
        static const QHostAddress k240(QStringLiteral("240.0.0.0"));
        return address.isLoopback()
            || address.isInSubnet(k10, 8)
            || address.isInSubnet(k100, 10)
            || address.isInSubnet(k169, 16)
            || address.isInSubnet(k172, 12)
            || address.isInSubnet(k192, 16)
            || address.isInSubnet(k224, 4)
            || address.isInSubnet(k240, 4);
    }
    static const QHostAddress kFc(QStringLiteral("fc00::"));
    return address.isLoopback() || address.isLinkLocal()
        || address.isInSubnet(kFc, 7);
}

QString countryFlag(const QString &code)
{
    const QString upper = code.trimmed().toUpper();
    if (upper.size() != 2 || !upper.at(0).isLetter() || !upper.at(1).isLetter())
        return QString();
    const char32_t base = 0x1F1E6;
    const char32_t first = base + (upper.at(0).unicode() - u'A');
    const char32_t second = base + (upper.at(1).unicode() - u'A');
    QString flag;
    flag.append(QString::fromUcs4(&first, 1));
    flag.append(QString::fromUcs4(&second, 1));
    return flag;
}

QString joinNonEmpty(const QStringList &parts, const QString &separator = QStringLiteral(" · "))
{
    QStringList kept;
    for (const QString &part : parts) {
        const QString trimmed = part.trimmed();
        if (!trimmed.isEmpty() && trimmed != QStringLiteral("—"))
            kept << trimmed;
    }
    return kept.join(separator);
}

enum class LogLevel {
    Info = 0,
    Warn = 1,
    Error = 2,
};

LogLevel logLevelOf(const QString &line)
{
    const QString lower = line.toLower();
    static const QStringList kErrorTokens = {
        QStringLiteral("error"), QStringLiteral("failed"), QStringLiteral("failure"),
        QStringLiteral("exception"), QStringLiteral("错误"), QStringLiteral("失败"),
        QStringLiteral("异常"), QStringLiteral("崩溃"),
    };
    static const QStringList kWarnTokens = {
        QStringLiteral("warn"), QStringLiteral("警告"), QStringLiteral("重试"),
        QStringLiteral("retry"), QStringLiteral("timeout"), QStringLiteral("超时"),
    };
    for (const QString &token : kErrorTokens) {
        if (lower.contains(token))
            return LogLevel::Error;
    }
    for (const QString &token : kWarnTokens) {
        if (lower.contains(token))
            return LogLevel::Warn;
    }
    return LogLevel::Info;
}

bool logLineIsSuccess(const QString &line)
{
    const QString lower = line.toLower();
    return line.contains(QStringLiteral("已连接")) || line.contains(QStringLiteral("连接成功"))
           || line.contains(QStringLiteral("测速完成")) || line.contains(QStringLiteral("已复制"))
           || lower.contains(QStringLiteral("connected (local proxy"))
           || lower.contains(QStringLiteral("all subscriptions updated"))
           || lower.contains(QStringLiteral("logs exported"))
           || lower.contains(QStringLiteral("system proxy enabled"))
           || lower.contains(QStringLiteral("latency tests completed"));
}

QJsonValue redactConfigValue(const QJsonValue &value)
{
    static const QSet<QString> kSensitiveKeys = {
        QStringLiteral("id"),           QStringLiteral("uuid"),
        QStringLiteral("password"),     QStringLiteral("pass"),
        QStringLiteral("auth"),         QStringLiteral("user"),
        QStringLiteral("publicKey"),    QStringLiteral("privateKey"),
        QStringLiteral("shortId"),      QStringLiteral("psk"),
        QStringLiteral("secret"),       QStringLiteral("token"),
    };
    if (value.isObject()) {
        QJsonObject out;
        const QJsonObject object = value.toObject();
        for (auto it = object.constBegin(); it != object.constEnd(); ++it) {
            if (kSensitiveKeys.contains(it.key())) {
                out.insert(it.key(), QStringLiteral("***"));
            } else {
                out.insert(it.key(), redactConfigValue(it.value()));
            }
        }
        return out;
    }
    if (value.isArray()) {
        QJsonArray out;
        for (const QJsonValue &item : value.toArray())
            out.append(redactConfigValue(item));
        return out;
    }
    return value;
}

QString redactedConfigText(const QString &raw)
{
    QJsonParseError error{};
    const QJsonDocument document = QJsonDocument::fromJson(raw.toUtf8(), &error);
    if (error.error != QJsonParseError::NoError)
        return Redact::text(raw);
    if (document.isObject())
        return QString::fromUtf8(
            QJsonDocument(redactConfigValue(document.object()).toObject())
                .toJson(QJsonDocument::Indented));
    return Redact::text(raw);
}

} // namespace

MainWindow::MainWindow(QWidget *parent)
    : QMainWindow(parent)
{
    {
        QSettings appearance;
        m_themeMode = appearance.value(QStringLiteral("ui/themeMode"), 0).toInt() == 1 ? 1 : 0;
        const QColor storedAccent(
            appearance.value(QStringLiteral("ui/accentColor"), Theme::defaultAccent()).toString());
        if (storedAccent.isValid())
            m_accentColor = storedAccent.name();
        Theme::apply(*qApp,
                     m_themeMode == 1 ? Theme::Mode::Light : Theme::Mode::Dark,
                     QColor(m_accentColor));
    }

    buildUi();
    connect(&AppLog::instance(), &AppLog::lineAdded, this, &MainWindow::onAppLogLine);
    for (const QString &line : AppLog::instance().recentLines())
        onAppLogLine(line);
    statusBar()->hide();
    connect(m_sheet, &BottomSheet::heightChanged, this, [this](int) {
        updateSnackbarInsets();
    });
    connect(m_pageStack, &QStackedWidget::currentChanged, this, [this](int) {
        updateSnackbarInsets();
    });
    updateSnackbarInsets();
    loadStoredAppearance();

    showPage(kOverviewPageIndex);

    setRunningState(false);

    m_sheet->setSummaryText(QStringLiteral("未选择节点"));
    m_sheet->setProtocolText(QString());
    m_sheet->setSpeedText(QStringLiteral("—"));
    m_sheet->setSparklineAccent(Theme::palette().primary);
    m_sheet->setSparklineRunning(false);
    if (m_map)
        m_map->clearLocalOrigin();
    m_sheet->clearConnectionInfo();
    updateSheetDetail(nullptr);

    m_store = new ProfileStore(this);

    m_profilesPage->setStore(m_store);

    connect(m_store, &ProfileStore::saveFailed, this, [this](const QString &error) {
        appendLog(QStringLiteral("Failed to save profiles: %1").arg(error));
        showSnack(QStringLiteral("节点保存失败（详见日志）"), 5000);
    });

    connect(m_store, &ProfileStore::changed, this, &MainWindow::rebuildQuickSwitchList);
    connect(m_store, &ProfileStore::loaded, this, &MainWindow::rebuildQuickSwitchList);

    connect(m_store, &ProfileStore::changed, this, &MainWindow::onStoreChanged);

    m_conn = new ConnectionController(this);
    connect(m_conn, &ConnectionController::stateChanged, this, [this](ConnectionController::State s) {
        onConnectionStateChanged(static_cast<int>(s));
    });
    connect(m_conn, &ConnectionController::errorOccurred, this, &MainWindow::onConnectionError);
    connect(m_conn, &ConnectionController::captureResidualStateRetained, this,
            [this](const QString &message) {
                appendLog(QStringLiteral("Capture residual state retained: %1")
                              .arg(message.isEmpty() ? QStringLiteral("rollback unconfirmed")
                                                     : message));
                showSnack(
                    QStringLiteral("接管规则未能确认回滚，可能存在残留：%1")
                        .arg(message.isEmpty() ? QStringLiteral("请点击清理残留")
                                               : message),
                    15000, QStringLiteral("清理残留"), [this] {
                        if (m_conn)
                            m_conn->cleanupCaptureResidualAsync();
                    });
            });
    if (CaptureMode *capture = m_conn->captureModeController()) {
        connect(capture, &CaptureMode::helperUnavailable, this, [this](const QString &reason) {
            if (reason.trimmed().isEmpty())
                return;
            appendLog(QStringLiteral("Capture helper unavailable: %1").arg(reason));
            showSnack(QStringLiteral("接管助手不可用：%1").arg(reason), 8000);
        });
        connect(capture, &CaptureMode::cleanupFinished, this,
                [this](quint64, bool cleaned, int errorCode, const QString &message) {
                    if (errorCode == 0) {
                        if (cleaned)
                            appendLog(QStringLiteral("Capture residual cleanup completed"));
                        m_helperDirtyNotified = false;
                        return;
                    }
                    appendLog(QStringLiteral("Capture residual cleanup failed: %1")
                                  .arg(message.isEmpty() ? QStringLiteral("unknown error")
                                                         : message));
                    showSnack(
                        QStringLiteral("接管残留清理失败：%1")
                            .arg(message.isEmpty() ? QStringLiteral("请查看日志并重试")
                                                   : message),
                        12000, QStringLiteral("重试清理"), [this] {
                            if (m_conn)
                                m_conn->cleanupCaptureResidualAsync();
                        });
                });
        connect(capture, &CaptureMode::helperStatusChanged, this, [this, capture] {
            const CaptureMode::HelperStatus status = capture->helperStatus();
            if (!status.known) {
                m_helperDirtyNotified = false;
                return;
            }
            if (!status.dirty) {
                m_helperDirtyNotified = false;
                return;
            }
            if (m_helperDirtyNotified)
                return;
            m_helperDirtyNotified = true;
            const QString detail = status.diagnostic.trimmed().isEmpty()
                                       ? QStringLiteral("helper 报告上次回滚未完成")
                                       : status.diagnostic.trimmed();
            appendLog(QStringLiteral("Capture helper reports dirty residual state: %1")
                          .arg(detail));
            showSnack(
                QStringLiteral("检测到接管残留状态（%1）。请点击「清理残留」执行清理，"
                               "否则可能影响网络。")
                    .arg(detail),
                15000, QStringLiteral("清理残留"), [this] {
                    if (m_conn)
                        m_conn->cleanupCaptureResidualAsync();
                });
        });
    }
    connect(m_conn, &ConnectionController::outboundIssue, this, [this](const QString &message) {
        if (message.isEmpty())
            return;
        showSnack(QStringLiteral("节点连接异常，请查看日志：%1").arg(message), 8000);
    });

    m_latency = new LatencyProbe(this);
    connect(m_latency, &LatencyProbe::finished, this,
            [this](int rttMs, LatencyProbe::Family family) {
                if (!m_insightConnected || m_insightRequestGeneration != m_insightGeneration)
                    return;
                const QString fam = LatencyProbe::familyLabel(family);
                const QString suffix = fam.isEmpty() ? QString() : QStringLiteral(" (%1)").arg(fam);
                m_insightLatency = QStringLiteral("%1 ms%2").arg(rttMs).arg(suffix);
                appendLog(QStringLiteral("Connection latency: %1 ms%2 (including DNS)")
                              .arg(rttMs)
                              .arg(suffix));
                refreshIpPresentation();
                updateMapInsight();
            });
    connect(m_latency, &LatencyProbe::failed, this, [this](const QString &reason) {
        if (!m_insightConnected || m_insightRequestGeneration != m_insightGeneration)
            return;
        m_insightLatency = QStringLiteral("—");
        appendLog(QStringLiteral("Connection latency probe failed: %1").arg(reason));
        refreshIpPresentation();
    });

    m_geo = new IpGeoLookup(this);
    m_geo->setObjectName(QStringLiteral("exitGeoLookup"));
    connect(m_geo, &IpGeoLookup::finished, this,
            [this](const IpGeoLookup::GeoInfo &info) {
                if (!m_insightConnected || m_insightRequestGeneration != m_insightGeneration)
                    return;
                if (info.ok) {
                    m_nodeGeo = info;
                    m_insightIp = info.ip;
                    m_insightRegion = info.countryCode;
                    m_insightLocation = joinNonEmpty({info.country, info.region, info.city});
                    m_insightIsp = joinNonEmpty({info.isp, info.org, info.asn});
                    appendLog(QStringLiteral("Exit IP: %1 (%2)")
                                  .arg(info.ip, m_insightLocation));
                } else {
                    m_nodeGeo = IpGeoLookup::GeoInfo{};
                    m_insightIp = QStringLiteral("—");
                    m_insightRegion = QStringLiteral("—");
                    m_insightLocation = QStringLiteral("未知");
                    m_insightIsp = QStringLiteral("—");
                    appendLog(QStringLiteral("IP geolocation lookup failed: %1").arg(info.error));
                }
                refreshIpPresentation();
                updateMapInsight();
            });

    m_userLocation = new UserLocation(this);
    connect(m_userLocation, &UserLocation::resolved, this, [this](UserLocation::Precision precision) {
        const QPointF coord = m_userLocation->coordinate();
        const bool usable = (precision == UserLocation::Precision::Precise
                             || precision == UserLocation::Precision::Coarse)
                            && validGeoPoint(coord.x(), coord.y());
        if (usable) {
            m_hasOrigin = true;
            m_originLonLat = coord;
            m_originLabel = joinNonEmpty({m_userLocation->cityName(),
                                          m_userLocation->countryCode()});
            if (m_map)
                m_map->setLocalOrigin(coord,
                                      m_originLabel.isEmpty() ? QStringLiteral("本地")
                                                              : m_originLabel);
        }
        if (m_insightConnected && m_insightRequestGeneration == m_insightGeneration)
            updateMapInsight();
    });
    QTimer::singleShot(0, this, &MainWindow::requestLocalOrigin);

    m_stats = new StatsPoller(this);
    connect(m_stats, &StatsPoller::sampled, this,
            [this](qint64 upBps, qint64 downBps, bool firstSample) {
                if (!m_sheet) {
                    return;
                }
                if (firstSample) {
                    return;
                }
                m_sessionTrafficKnown = true;
                m_sessionDownBytes += qMax<qint64>(0, downBps);
                m_sessionUpBytes += qMax<qint64>(0, upBps);
                updateSessionLabels();
                const QString downText = downBps > 0
                                             ? QStringLiteral("%1/s").arg(formatBytes(downBps))
                                             : QStringLiteral("—");
                const QString upText = upBps > 0
                                           ? QStringLiteral("%1/s").arg(formatBytes(upBps))
                                           : QStringLiteral("—");
                if (downBps > m_peakDownBps)
                    m_peakDownBps = downBps;
                const QString peakText = m_peakDownBps > 0
                                             ? QStringLiteral("%1/s").arg(formatBytes(m_peakDownBps))
                                             : QStringLiteral("—");
                const QString totalText = m_sessionTrafficKnown
                                              ? formatBytes(m_sessionDownBytes + m_sessionUpBytes)
                                              : QStringLiteral("—");
                m_sheet->setSpeedMetrics(downText, upText, peakText, totalText);
                if (downBps > 0 || upBps > 0) {
                    m_sheet->setSpeedText(QStringLiteral("↓ %1  ↑ %2")
                                              .arg(compactRate(downText), compactRate(upText)));
                } else {
                    // Zero from this counter means "not settled yet", not a
                    // trustworthy zero-rate measurement.
                    m_sheet->setSpeedText(QStringLiteral("—"));
                }
                // Push both series even at zero so the trace decays smoothly
                // instead of freezing at the last non-zero sample.
                m_sheet->pushSpeedSamples(static_cast<double>(qMax<qint64>(0, downBps)),
                                          static_cast<double>(qMax<qint64>(0, upBps)));
            });
    connect(m_stats, &StatsPoller::unavailable, this, [this](const QString &reason) {
        if (!m_sheet) {
            return;
        }
        m_sheet->setSpeedText(QStringLiteral("—"));
        if (m_statsLastError != reason) {
            m_statsLastError = reason;
            appendLog(QStringLiteral("Traffic rate query unavailable: %1").arg(reason));
        }
    });

    QSettings qs;
    const QString legacyCorePath = qs.value(QStringLiteral("core/path")).toString();
    Settings &settings = Settings::instance();
    if (!settings.lastError().isEmpty()) {
        appendLog(QStringLiteral("Settings load warning: %1").arg(settings.lastError()));
        showSnack(QStringLiteral("设置读取异常，已保留可用配置：%1").arg(settings.lastError()),
                  7000);
    }
    const CoreLocator::Result coreResult =
        CoreLocator::locate(settings.corePath(), legacyCorePath);

    m_corePath.clear();
    if (coreResult.found) {
        m_corePath = coreResult.path;
        if (settings.corePath() != coreResult.path) {
            settings.setCorePath(coreResult.path);
            settings.save();
        }
        if (legacyCorePath != coreResult.path) {
            qs.setValue(QStringLiteral("core/path"), coreResult.path);
            qs.sync();
        }
        appendLog(QStringLiteral("Core: %1 (source: %2)")
                      .arg(coreResult.path, coreSourceLogLabel(coreResult.source)));
    } else {
        appendLog(QStringLiteral(
            "No Xray core detected; place xray in the application/bin directory or select it in Settings."));
    }

    syncConnectionSettingsFromQSettings();

    if (m_settingsPage)
        m_settingsPage->reload();

    if (!m_store->load()) {
        appendLog(QStringLiteral(
            "Failed to load profiles.json; no profiles were restored. Check the data directory."));
        showSnack(QStringLiteral("节点数据读取失败，请检查数据目录或日志"), 6000);
    }
    if (m_store->legacyMigrated())
        m_store->save();
    if (m_store->count() > 0) {
        const QVector<Subscription> subs = m_store->subscriptions();
        if (!subs.isEmpty())
            m_subName = subs.first().name;
        appendLog(QStringLiteral("Restored %1 previously imported profiles").arg(m_store->count()));
    }

    m_systemProxy = new SystemProxy(this);
    connect(m_systemProxy, &SystemProxy::activeChanged, this, [this](bool active) {
        refreshSystemProxyUi();
        rebuildTrayMenus();
        appendLog(active ? QStringLiteral("System proxy: enabled")
                         : QStringLiteral("System proxy: restored"));
    });
    connect(m_systemProxy, &SystemProxy::message, this, [this](const QString &text) {
        appendLog(QStringLiteral("System proxy operation updated"));
        showSnack(text, 5000);
    });
    {
        QString cleanupError;
        if (SystemProxy::cleanupResidual(m_systemProxy, &cleanupError))
            appendLog(QStringLiteral("Cleaned residual system proxy settings from a previous crash"));
        else if (!cleanupError.isEmpty())
            appendLog(QStringLiteral("Failed to clean residual system proxy settings: %1")
                          .arg(cleanupError));
    }
    refreshSystemProxyUi();

    if (m_conn) {
        m_conn->setPreConnectGate([this](QString *errorMessage) -> bool {
            if (!m_conn)
                return true;
            if (m_conn->captureMode() != Settings::kCaptureModeSystemProxy)
                return true;
            if (!m_systemProxy) {
                if (errorMessage)
                    *errorMessage = QStringLiteral("System proxy backend is unavailable");
                return false;
            }
            const Settings &settings = Settings::instance();
            const int httpPort = m_conn->httpPort();
            const int socksPort = m_conn->socksPort();
            QString error;
            if (!m_systemProxy->enable(httpPort, socksPort, settings.systemProxyBypass(),
                                       &error)) {
                appendLog(QStringLiteral(
                    "Failed to apply system proxy before connect (http=%1 socks=%2): %3")
                              .arg(httpPort)
                              .arg(socksPort)
                              .arg(error));
                if (errorMessage)
                    *errorMessage = error;
                refreshSystemProxyUi();
                return false;
            }
            appendLog(QStringLiteral(
                "System proxy applied before connect (http=%1 socks=%2)")
                          .arg(httpPort)
                          .arg(socksPort));
            refreshSystemProxyUi();
            return true;
        });
    }

    // Capture helper: clean residual state from a previous crash on startup
    // (section 6.3) and mirror its state to the tray/overview.
    if (m_conn) {
        m_conn->cleanupCaptureResidualAsync();
        if (CaptureMode *capture = m_conn->captureModeController()) {
            connect(capture, &CaptureMode::stateChanged, this, [this](CaptureMode::State) {
                rebuildTrayMenus();
                refreshCaptureStatusUi();
            });
        }
    }

    // Build the capture-mode menu before attaching it to the tray, so the model
    // also exists when no tray is available.
    buildCaptureModeMenu();
    setupTray();
    if (Settings::instance().startMinimized() && m_tray && m_tray->isVisible()) {
        QTimer::singleShot(0, this, &QWidget::hide);
        appendLog(QStringLiteral("Started minimized to the system tray per settings"));
    }
    connect(m_store, &ProfileStore::changed, this, &MainWindow::rebuildTrayMenus);
    connect(m_store, &ProfileStore::loaded, this, &MainWindow::rebuildTrayMenus);

    m_subscriptionRefreshTimer = new QTimer(this);
    m_subscriptionRefreshTimer->setInterval(30 * 60 * 1000);
    connect(m_subscriptionRefreshTimer, &QTimer::timeout, this,
            [this] { checkSubscriptionAutoRefresh(false); });
    m_subscriptionRefreshTimer->start();
    QTimer::singleShot(2500, this, [this] { checkSubscriptionAutoRefresh(true); });

    if (Settings::instance().autoConnectLast()) {
        const QString lastId = Settings::instance().lastProfileId();
        if (!lastId.isEmpty() && m_store->find(lastId)) {
            QTimer::singleShot(600, this, [this, lastId, request = m_connectionRequest] {
                if (request != m_connectionRequest || !m_store->find(lastId)
                    || m_selectedProfileId != lastId || m_quitting)
                    return;
                appendLog(QStringLiteral("Auto-connecting the last profile on startup"));
                requestConnection(lastId);
            });
        } else if (m_store->count() > 0) {
            appendLog(QStringLiteral("No last profile recorded; skipping auto-connect"));
        }
    }
}

MainWindow::~MainWindow()
{
    // Shared services can emit synchronously while child controllers shut down.
    // Disconnect before member containers and their widgets start to disappear.
    m_quitting = true;
    QObject::disconnect(&AppLog::instance(), nullptr, this, nullptr);
    if (m_conn)
        QObject::disconnect(m_conn, nullptr, this, nullptr);
    stopLatency(LatencyMode::Tcp);
    stopLatency(LatencyMode::Proxy);
    if (m_conn) {
        if (CaptureMode *capture = m_conn->captureModeController())
            QObject::disconnect(capture, nullptr, this, nullptr);
        m_conn->shutdownForExit();
    }
    if (m_systemProxy && m_systemProxy->active()) {
        QString error;
        if (!m_systemProxy->disable(&error)) {
            AppLog::instance().error(
                QStringLiteral("Failed to restore system proxy during destruction: %1")
                    .arg(error));
        }
    }
    delete m_offlineGeo;
    m_offlineGeo = nullptr;
}

void MainWindow::buildCaptureModeMenu()
{
    // The capture-mode menu is a standalone QMenu with five QActions
    // (data 0..4). Tray and dock controls share the same text/disabled/checked
    // rules so tests can verify the model without a system tray.
    if (m_trayCaptureMenu == nullptr) {
        m_trayCaptureMenu = new QMenu(QStringLiteral("代理接管模式"), this);
        m_trayCaptureMenu->setObjectName(QStringLiteral("trayCaptureMenu"));
    }
    if (m_dockCaptureMenu == nullptr) {
        m_dockCaptureMenu = new QMenu(QStringLiteral("接管模式"), this);
        m_dockCaptureMenu->setObjectName(QStringLiteral("dockCaptureMenu"));
        m_dockCaptureMenu->setToolTipsVisible(true);
    }
    if (m_trayProxyModeGroup == nullptr) {
        m_trayProxyModeGroup = new QActionGroup(this);
        m_trayProxyModeGroup->setExclusive(true);
    }
    if (m_dockCaptureGroup == nullptr) {
        m_dockCaptureGroup = new QActionGroup(this);
        m_dockCaptureGroup->setExclusive(true);
    }
    rebuildTrayCaptureMenu();
}

void MainWindow::setupTray()
{
    if (!QSystemTrayIcon::isSystemTrayAvailable()) {
        appendLog(QStringLiteral("System tray is unavailable on this desktop; tray features are disabled"));
        return;
    }

    m_tray = new QSystemTrayIcon(this);
    m_tray->setToolTip(QStringLiteral("Xraya · 未连接"));
    updateTrayIcon();

    m_trayMenu = new QMenu(this);
    m_trayStatusAction = m_trayMenu->addAction(QStringLiteral("Xraya · 未连接"));
    m_trayStatusAction->setEnabled(false);
    m_trayMenu->addSeparator();

    m_trayToggleAction = m_trayMenu->addAction(QStringLiteral("连接"));
    connect(m_trayToggleAction, &QAction::triggered, this, [this] {
        if (m_conn && m_conn->state() == ConnectionController::State::Connected)
            onStopClicked();
        else
            onStartClicked();
    });

    buildCaptureModeMenu();
    m_trayMenu->addMenu(m_trayCaptureMenu);

    m_trayRoutingMenu = m_trayMenu->addMenu(QStringLiteral("路由模式"));
    m_trayRoutingGroup = new QActionGroup(this);
    m_trayRoutingGroup->setExclusive(true);
    const QStringList routingNames = {QStringLiteral("规则分流"),
                                      QStringLiteral("全局代理"),
                                      QStringLiteral("全局直连"),
                                      QStringLiteral("纯自定义")};
    for (int i = 0; i < routingNames.size(); ++i) {
        QAction *action = m_trayRoutingMenu->addAction(routingNames.at(i));
        action->setCheckable(true);
        action->setData(i);
        m_trayRoutingGroup->addAction(action);
        connect(action, &QAction::triggered, this, [this, i] {
            applyRoutingMode(i);
        });
    }

    m_trayQuickMenu = m_trayMenu->addMenu(QStringLiteral("快速切换节点"));

    m_trayMenu->addSeparator();
    QAction *copyEnvAction = m_trayMenu->addAction(QStringLiteral("复制终端代理命令"));
    connect(copyEnvAction, &QAction::triggered, this, [this] {
        const Settings &s = Settings::instance();
        const int http = (m_conn && m_conn->state() == ConnectionController::State::Connected)
                             ? m_conn->httpPort()
                             : s.httpPort();
        const int socks = (m_conn && m_conn->state() == ConnectionController::State::Connected)
                              ? m_conn->socksPort()
                              : s.socksPort();
        QGuiApplication::clipboard()->setText(
            QStringLiteral("export http_proxy=http://127.0.0.1:%1 "
                           "https_proxy=http://127.0.0.1:%1 "
                           "ALL_PROXY=socks5://127.0.0.1:%2")
                .arg(http)
                .arg(socks));
        appendLog(QStringLiteral("Copied terminal proxy environment variables"));
        if (m_tray)
            m_tray->showMessage(QStringLiteral("Xraya"),
                                QStringLiteral("终端代理命令已复制到剪贴板"),
                                QSystemTrayIcon::Information, 2000);
    });

    m_trayShowAction = m_trayMenu->addAction(QStringLiteral("显示 / 隐藏主窗口"));
    connect(m_trayShowAction, &QAction::triggered, this, &MainWindow::toggleWindowVisibility);

    m_trayMenu->addSeparator();
    QAction *quitAction = m_trayMenu->addAction(QStringLiteral("退出 Xraya"));
    connect(quitAction, &QAction::triggered, this, &MainWindow::quitApplication);

    m_tray->setContextMenu(m_trayMenu);
    connect(m_tray, &QSystemTrayIcon::activated, this,
            [this](QSystemTrayIcon::ActivationReason reason) {
                if (reason == QSystemTrayIcon::Trigger
                    || reason == QSystemTrayIcon::DoubleClick)
                    toggleWindowVisibility();
            });
    m_tray->show();
    rebuildTrayMenus();
}

// ---- Five capture modes (docs/capture-modes.md section 8.2) ----

namespace {

// Tray and settings labels must match section 1.1 verbatim (AC-UI-1 / AC-UI-4).
QString trayCaptureModeText(int mode)
{
    switch (mode) {
    case Settings::kCaptureModeLocalOnly:
        return QStringLiteral("关闭（仅本地端口）");
    case Settings::kCaptureModeSystemProxy:
        return QStringLiteral("系统代理（HTTP/SOCKS 指向本机）");
    case Settings::kCaptureModeTun:
        return QStringLiteral("TUN 虚拟网卡（全局接管）");
    case Settings::kCaptureModeTproxy:
        return QStringLiteral("TPROXY 透明代理（TCP+UDP）");
    case Settings::kCaptureModeRedirect:
        return QStringLiteral("REDIRECT 透明代理（仅 TCP）");
    default:
        return QStringLiteral("关闭（仅本地端口）");
    }
}

bool isPrivilegedCaptureMode(int mode)
{
    return mode == Settings::kCaptureModeTun || mode == Settings::kCaptureModeTproxy
        || mode == Settings::kCaptureModeRedirect;
}

QString captureModeShortText(int mode)
{
    switch (mode) {
    case Settings::kCaptureModeLocalOnly:
        return QStringLiteral("仅本地入站");
    case Settings::kCaptureModeSystemProxy:
        return QStringLiteral("系统代理");
    case Settings::kCaptureModeTun:
        return QStringLiteral("TUN");
    case Settings::kCaptureModeTproxy:
        return QStringLiteral("TPROXY");
    case Settings::kCaptureModeRedirect:
        return QStringLiteral("REDIRECT");
    default:
        return QStringLiteral("仅本地入站");
    }
}

QString captureModeLogText(int mode)
{
    switch (mode) {
    case Settings::kCaptureModeLocalOnly:
        return QStringLiteral("local-only");
    case Settings::kCaptureModeSystemProxy:
        return QStringLiteral("system-proxy");
    case Settings::kCaptureModeTun:
        return QStringLiteral("tun");
    case Settings::kCaptureModeTproxy:
        return QStringLiteral("tproxy");
    case Settings::kCaptureModeRedirect:
        return QStringLiteral("redirect");
    default:
        return QStringLiteral("local-only");
    }
}

QString routingModeLogName(int mode)
{
    switch (qBound(0, mode, 3)) {
    case 1:
        return QStringLiteral("global-proxy");
    case 2:
        return QStringLiteral("global-direct");
    case 3:
        return QStringLiteral("custom-only");
    default:
        return QStringLiteral("rule-based");
    }
}

} // namespace

void MainWindow::rebuildTrayCaptureMenu()
{
    const bool hasTray = m_trayCaptureMenu != nullptr && m_trayProxyModeGroup != nullptr;
    const bool hasDock = m_dockCaptureMenu != nullptr && m_dockCaptureGroup != nullptr;
    if (!hasTray && !hasDock)
        return;

    if (hasTray && m_trayProxyModeGroup->actions().size() != Settings::kCaptureModeCount) {
        // Initial menu build: exactly five QActions with data() 0..4 in fixed order.
        for (QAction *old : m_trayProxyModeGroup->actions())
            m_trayProxyModeGroup->removeAction(old);
        m_trayCaptureMenu->clear();
        for (int mode = 0; mode < Settings::kCaptureModeCount; ++mode) {
            QAction *action = m_trayCaptureMenu->addAction(trayCaptureModeText(mode));
            action->setCheckable(true);
            action->setData(mode);
            m_trayProxyModeGroup->addAction(action);
            connect(action, &QAction::triggered, this, [this, mode] {
                selectCaptureMode(mode);
            });
        }
    }
    if (hasDock && m_dockCaptureGroup->actions().size() != Settings::kCaptureModeCount) {
        for (QAction *old : m_dockCaptureGroup->actions())
            m_dockCaptureGroup->removeAction(old);
        m_dockCaptureMenu->clear();
        for (int mode = 0; mode < Settings::kCaptureModeCount; ++mode) {
            QAction *action = m_dockCaptureMenu->addAction(trayCaptureModeText(mode));
            action->setCheckable(true);
            action->setData(mode);
            m_dockCaptureGroup->addAction(action);
            connect(action, &QAction::triggered, this, [this, mode] {
                selectCaptureMode(mode);
            });
        }
    }

    const Settings &s = Settings::instance();
    const int current = qBound(0, s.captureMode(), Settings::kCaptureModeCount - 1);
    // Section 8.2 rule 2: disable all five items while Preparing/Stopping/
    // Connecting/Disconnecting.
    const int captureState = m_conn
        ? m_conn->captureState()
        : static_cast<int>(CaptureMode::State::Disconnected);
    const bool busy = (m_conn
                       && (m_conn->state() == ConnectionController::State::Connecting
                           || m_conn->state() == ConnectionController::State::Disconnecting))
        || captureState == static_cast<int>(CaptureMode::State::Preparing)
        || captureState == static_cast<int>(CaptureMode::State::Stopping);

    const auto applyActionState = [&](QAction *action, int checkedMode) {
        const int mode = action->data().toInt();
        const bool supported = CaptureMode::isSupported(static_cast<CaptureMode::Mode>(mode));
        const QString reason =
            supported ? QString()
                      : CaptureMode::unsupportedReason(static_cast<CaptureMode::Mode>(mode));
        // Real disabled state plus a reason suffix: QMenu/QAction supports this
        // natively, unlike the settings dropdown.
        action->setText(supported
                            ? trayCaptureModeText(mode)
                            : QStringLiteral("%1（不可用：%2）")
                                  .arg(trayCaptureModeText(mode),
                                       reason.isEmpty() ? QStringLiteral("当前环境不支持")
                                                        : reason));
        action->setEnabled(supported && !busy);
        action->setToolTip(supported
                               ? (busy ? QStringLiteral("连接进行中，暂时不能切换接管模式")
                                       : trayCaptureModeText(mode))
                               : QStringLiteral("不可用：%1")
                                     .arg(reason.isEmpty() ? QStringLiteral("当前环境不支持")
                                                           : reason));
        const QSignalBlocker blocker(action);
        action->setChecked(mode == checkedMode);
    };
    const bool systemProxyActive = m_systemProxy && m_systemProxy->active();
    const int dockCurrent =
        (current == Settings::kCaptureModeLocalOnly && systemProxyActive)
            ? Settings::kCaptureModeSystemProxy
            : current;
    if (hasTray) {
        for (QAction *action : m_trayProxyModeGroup->actions())
            applyActionState(action, current);
    }
    if (hasDock) {
        for (QAction *action : m_dockCaptureGroup->actions())
            applyActionState(action, dockCurrent);
    }

    updateDockCaptureUi();
}

void MainWindow::selectCaptureMode(int mode)
{
    using S = ConnectionController::State;
    Settings &s = Settings::instance();
    const int target = qBound(0, mode, Settings::kCaptureModeCount - 1);

    if (!CaptureMode::isSupported(static_cast<CaptureMode::Mode>(target))) {
        const QString reason =
            CaptureMode::unsupportedReason(static_cast<CaptureMode::Mode>(target));
        showSnack(QStringLiteral("「%1」当前不可用：%2")
                      .arg(trayCaptureModeText(target),
                           reason.isEmpty() ? QStringLiteral("当前环境不支持") : reason),
                  6000);
        rebuildTrayMenus();
        return;
    }

    const int previous = s.captureMode();
    const int activeMode =
        (m_conn && m_conn->state() == S::Connected) ? m_conn->captureMode() : -1;
    const bool busy = m_conn
        && (m_conn->state() == S::Connecting || m_conn->state() == S::Disconnecting);

    // Section 1.7 exclusivity: restore the system proxy before entering a
    // privileged capture mode; on failure, revert the selection and abort.
    if (isPrivilegedCaptureMode(target) && m_systemProxy && m_systemProxy->active()) {
        appendLog(QStringLiteral("Switching to a privileged capture mode; restoring system proxy first to avoid stacking"));
        if (!disableSystemProxy(true)) {
            appendLog(QStringLiteral("System proxy restore failed; capture mode switch cancelled"));
            showSnack(QStringLiteral("系统代理恢复失败，已取消切换（避免双层劫持）"), 7000);
            if (m_settingsPage)
                m_settingsPage->reload();
            rebuildTrayMenus();
            return;
        }
    }
    if (target == previous && (activeMode < 0 || target == activeMode)) {
        rebuildTrayMenus();
        refreshCaptureStatusUi();
        return;
    }

    s.setCaptureMode(target);
    if (!s.save()) {
        s.setCaptureMode(previous);
        showSnack(s.lastError(), 6000);
        m_settingsPage->reload();
        rebuildTrayMenus();
        return;
    }

    // Section 1.7: when 2/3/4 is active and mode 0 is selected, only
    // disableAsync runs; leave the system proxy alone because the user may have
    // enabled it manually.

    appendLog(QStringLiteral("Capture mode: %1 -> %2")
                  .arg(captureModeLogText(previous), captureModeLogText(target)));

    if (m_settingsPage)
        m_settingsPage->reload();
    rebuildTrayMenus();
    refreshCaptureStatusUi();

    if (busy || activeMode >= 0) {
        const QString targetId = m_pendingSwitchProfileId.isEmpty()
            ? m_conn->activeProfileId() : m_pendingSwitchProfileId;
        if (!targetId.isEmpty() && (m_conn->state() != S::Disconnecting
                                    || !m_pendingSwitchProfileId.isEmpty())) {
            showSnack(QStringLiteral("正在应用新的接管模式…"), 4000);
            requestConnection(targetId, true);
        }
    }
}

void MainWindow::refreshCaptureStatusUi()
{
    const Settings &s = Settings::instance();
    const int mode = m_conn
        ? qBound(0, m_conn->captureMode(), Settings::kCaptureModeCount - 1)
        : qBound(0, s.captureMode(), Settings::kCaptureModeCount - 1);

    if (m_trayStatusAction && m_conn
        && m_conn->state() == ConnectionController::State::Connected
        && (mode == Settings::kCaptureModeTproxy || mode == Settings::kCaptureModeRedirect)) {
        // Section 8.2 rule 5: include mode and port in the status once a
        // transparent mode is active.
        const QString modeName = mode == Settings::kCaptureModeTproxy
                                     ? QStringLiteral("TPROXY")
                                     : QStringLiteral("REDIRECT");
        m_trayStatusAction->setText(
            QStringLiteral("Xraya · 已接管（%1 · %2）")
                .arg(modeName)
                .arg(m_conn->capturePort() > 0 ? m_conn->capturePort()
                                               : s.effectiveCapturePort()));
    }

    updateDockCaptureUi();
}

void MainWindow::updateDockCaptureUi()
{
    if (!m_captureModeButton)
        return;

    const Settings &s = Settings::instance();
    const int selectedMode = qBound(0, s.captureMode(), Settings::kCaptureModeCount - 1);
    const int captureState = m_conn
        ? m_conn->captureState()
        : static_cast<int>(CaptureMode::State::Disconnected);
    const bool busy = (m_conn
                       && (m_conn->state() == ConnectionController::State::Connecting
                           || m_conn->state() == ConnectionController::State::Disconnecting))
        || captureState == static_cast<int>(CaptureMode::State::Preparing)
        || captureState == static_cast<int>(CaptureMode::State::Stopping);

    const bool systemProxyActive = m_systemProxy && m_systemProxy->active();
    const bool proxyOverridesLocal =
        selectedMode == Settings::kCaptureModeLocalOnly && systemProxyActive;
    const int displayMode =
        proxyOverridesLocal ? Settings::kCaptureModeSystemProxy : selectedMode;
    const QString shortText = captureModeShortText(displayMode);
    m_captureModeButton->setText(shortText);
    m_captureModeButton->setEnabled(!busy);

    if (busy) {
        m_captureModeButton->setToolTip(QStringLiteral("连接进行中，暂时不能切换接管模式"));
    } else if (proxyOverridesLocal) {
        m_captureModeButton->setToolTip(
            QStringLiteral("系统代理已接管（设置中的系统代理开关已开启）"
                           " · 点击切换接管模式"));
    } else {
        const bool supported =
            CaptureMode::isSupported(static_cast<CaptureMode::Mode>(displayMode));
        const QString reason =
            supported ? QString()
                      : CaptureMode::unsupportedReason(
                            static_cast<CaptureMode::Mode>(displayMode));
        QString tip = QStringLiteral("接管模式：%1").arg(shortText);
        if (!supported) {
            tip += QStringLiteral(" · 不可用：%1")
                       .arg(reason.isEmpty() ? QStringLiteral("当前环境不支持") : reason);
        }
        tip += QStringLiteral(" · 点击切换（仅本地入站 / 系统代理 / TUN / TPROXY / REDIRECT）");
        m_captureModeButton->setToolTip(tip);
    }
    m_captureModeButton->refreshTheme();
}

void MainWindow::popupDockCaptureMenu()
{
    if (!m_captureModeButton)
        return;
    if (!m_dockCaptureMenu)
        buildCaptureModeMenu();
    if (!m_dockCaptureMenu)
        return;
    rebuildTrayCaptureMenu();
    m_dockCaptureMenu->popup(
        m_captureModeButton->mapToGlobal(QPoint(0, m_captureModeButton->height() + 4)));
}

bool MainWindow::shutdownCaptureAndCore()
{
    // Exit/close: stop capture and roll back rules before quitting; the order
    // is not interchangeable.
    bool captureDirty = false;
    QString captureWarning;
    if (m_conn) {
        m_conn->shutdownForExit();
        captureDirty = m_conn->hasDirtyCaptureState();
        captureWarning = m_conn->exitCaptureWarning();
    }
    if (captureDirty) {
        appendLog(QStringLiteral("Exit retained dirty capture state: %1")
                      .arg(captureWarning.isEmpty() ? QStringLiteral("rollback unconfirmed")
                                                    : captureWarning));
        M3::Dialog::warning(
            this, QStringLiteral("接管残留状态"),
            QStringLiteral("退出时未能确认接管规则已完全回滚，可能仍有 nft/iptables 规则、"
                           "策略路由或 TUN 接口残留。\n\n%1\n\n请重新启动 Xraya 触发启动清理，"
                           "或使用清理残留操作，并检查 xraya-captured.service 状态。")
                .arg(captureWarning.isEmpty() ? QStringLiteral("回滚状态未确认。")
                                              : captureWarning));
    }
    if (m_systemProxy && !disableSystemProxy(true)) {
        appendLog(QStringLiteral(
            "Failed to restore system proxy during exit; keeping the application open "
            "so the user can retry or restore the desktop proxy manually"));
        return false;
    }
    return true;
}

void MainWindow::updateTrayIcon()
{
    if (!m_tray)
        return;
    QColor tint = Theme::palette().onSurfaceVariant;
    using S = ConnectionController::State;
    const S state = m_conn ? m_conn->state() : S::Disconnected;
    switch (state) {
    case S::Connected:
        tint = Theme::palette().success;
        break;
    case S::Connecting:
    case S::Disconnecting:
        tint = Theme::palette().warning;
        break;
    case S::Failed:
        tint = Theme::palette().danger;
        break;
    case S::Disconnected:
        break;
    }
    const QIcon base = makeThemedIcon(QStringLiteral(":/icons/xraya.svg"), tint, 22, 22);
    if (state == S::Connected || state == S::Connecting || state == S::Disconnecting
        || state == S::Failed) {
        QPixmap canvas(32, 32);
        canvas.fill(Qt::transparent);
        QPainter painter(&canvas);
        painter.setRenderHint(QPainter::Antialiasing, true);
        painter.drawPixmap(0, 0, base.pixmap(22, 22));
        painter.setPen(QPen(QColor(0, 0, 0, 120), 1.0));
        painter.setBrush(tint);
        painter.drawEllipse(QPointF(24.5, 24.5), 5.0, 5.0);
        painter.end();
        m_tray->setIcon(QIcon(canvas));
        return;
    }
    m_tray->setIcon(base);
}

void MainWindow::rebuildTrayMenus()
{
    if (!m_tray || !m_trayMenu) {
        // Keep the capture-mode menu model up to date (checked/disabled state)
        // even when no tray is available.
        rebuildTrayCaptureMenu();
        return;
    }

    using S = ConnectionController::State;
    const S state = m_conn ? m_conn->state() : S::Disconnected;
    const QString activeId = m_conn ? m_conn->activeProfileId() : QString();
    const Profile *active = (m_store && !activeId.isEmpty()) ? m_store->find(activeId) : nullptr;
    const bool connected = state == S::Connected;
    const bool busy = state == S::Connecting || state == S::Disconnecting;
    const int captureState = m_conn
        ? m_conn->captureState()
        : static_cast<int>(CaptureMode::State::Disconnected);

    if (m_trayStatusAction) {
        QString status;
        if (captureState == static_cast<int>(CaptureMode::State::Preparing)) {
            status = QStringLiteral("Xraya · 接管准备中…");
        } else if (captureState == static_cast<int>(CaptureMode::State::Stopping)) {
            status = QStringLiteral("Xraya · 正在撤销接管…");
        } else if (connected) {
            QStringList details;
            const QString flag = countryFlag(m_insightRegion);
            if (!flag.isEmpty())
                details << flag;
            if (!m_insightRegion.isEmpty() && m_insightRegion != QStringLiteral("—"))
                details << m_insightRegion;
            details << (active ? active->name : activeId);
            if (!m_insightLatency.isEmpty() && m_insightLatency != QStringLiteral("—"))
                details << m_insightLatency;
            const int captureMode = m_conn ? m_conn->captureMode()
                                           : Settings::instance().captureMode();
            if (captureMode == Settings::kCaptureModeTproxy
                || captureMode == Settings::kCaptureModeRedirect) {
                // Section 8.2 rule 5: show mode and port once a transparent
                // mode is active.
                details << QStringLiteral("已接管（%1 · %2）")
                               .arg(captureMode == Settings::kCaptureModeTproxy
                                        ? QStringLiteral("TPROXY")
                                        : QStringLiteral("REDIRECT"))
                               .arg(m_conn && m_conn->capturePort() > 0
                                        ? m_conn->capturePort()
                                        : Settings::instance().effectiveCapturePort());
            } else if (captureMode == Settings::kCaptureModeTun) {
                details << QStringLiteral("TUN");
            }
            status = QStringLiteral("Xraya · 已连接 (%1)").arg(details.join(QStringLiteral(" · ")));
        } else if (state == S::Connecting) {
            status = QStringLiteral("Xraya · 连接中…");
        } else if (state == S::Disconnecting) {
            status = QStringLiteral("Xraya · 断开中…");
        } else if (state == S::Failed) {
            status = QStringLiteral("Xraya · 连接失败");
        } else {
            status = QStringLiteral("Xraya · 未连接");
        }
        m_trayStatusAction->setText(status);
    }
    if (m_trayToggleAction) {
        m_trayToggleAction->setText(connected ? QStringLiteral("断开连接")
                                              : QStringLiteral("连接"));
        m_trayToggleAction->setEnabled(!busy);
    }
    if (m_trayProxyModeGroup) {
        // rebuildTrayCaptureMenu owns checked/disabled state and reason text
        // (section 8.2).
        rebuildTrayCaptureMenu();
    }
    if (m_trayShowAction) {
        m_trayShowAction->setText(isVisible() && !isMinimized()
                                      ? QStringLiteral("隐藏主窗口")
                                      : QStringLiteral("显示主窗口"));
    }
    if (m_trayRoutingGroup) {
        const int mode = Settings::instance().routingMode();
        for (QAction *action : m_trayRoutingGroup->actions()) {
            const QSignalBlocker blocker(action);
            action->setChecked(action->data().toInt() == mode);
        }
    }

    if (m_trayQuickMenu && m_store) {
        m_trayQuickMenu->clear();
        QVector<Profile> profiles = m_store->profiles();
        std::stable_sort(profiles.begin(), profiles.end(),
                         [](const Profile &a, const Profile &b) {
                             const int la = a.latencyMs.isValid() && a.latencyMs.toInt() >= 0
                                                ? a.latencyMs.toInt()
                                                : std::numeric_limits<int>::max();
                             const int lb = b.latencyMs.isValid() && b.latencyMs.toInt() >= 0
                                                ? b.latencyMs.toInt()
                                                : std::numeric_limits<int>::max();
                             return la < lb;
                         });
        const int limit = qMin(8, profiles.size());
        for (int i = 0; i < limit; ++i) {
            const Profile &profile = profiles.at(i);
            QAction *action = m_trayQuickMenu->addAction(profile.name);
            action->setCheckable(true);
            action->setChecked(profile.id == (activeId.isEmpty() ? m_selectedProfileId : activeId));
            action->setData(profile.id);
            connect(action, &QAction::triggered, this, [this, id = profile.id] {
                if (!m_store || !m_store->find(id))
                    return;
                const QString name = m_store->find(id)->name;
                m_profilesPage->selectProfile(id);
                onProfileSelected(id);
                requestConnection(id);
                if (m_tray && m_conn->state() != ConnectionController::State::Failed)
                    m_tray->showMessage(QStringLiteral("Xraya"),
                                        QStringLiteral("正在切换到「%1」").arg(name),
                                        QSystemTrayIcon::Information, 2000);
            });
        }
        if (profiles.size() > limit) {
            m_trayQuickMenu->addSeparator();
            QAction *more = m_trayQuickMenu->addAction(QStringLiteral("更多节点…"));
            connect(more, &QAction::triggered, this, [this] {
                showPage(1);
                showNormal();
                raise();
                activateWindow();
            });
        }
        if (profiles.isEmpty()) {
            QAction *empty = m_trayQuickMenu->addAction(QStringLiteral("（暂无节点）"));
            empty->setEnabled(false);
        }
    }

    if (connected && m_conn
        && (m_conn->captureMode() == Settings::kCaptureModeTproxy
            || m_conn->captureMode() == Settings::kCaptureModeRedirect)) {
        m_tray->setToolTip(
            QStringLiteral("Xraya · 已接管（%1 · %2）%3")
                .arg(m_conn->captureMode() == Settings::kCaptureModeTproxy
                         ? QStringLiteral("TPROXY")
                         : QStringLiteral("REDIRECT"))
                .arg(m_conn->capturePort() > 0 ? m_conn->capturePort()
                                               : Settings::instance().effectiveCapturePort())
                .arg(active ? QStringLiteral(" · %1").arg(active->name) : QString()));
    } else {
        m_tray->setToolTip(connected && active
                               ? QStringLiteral("Xraya · 已连接 · %1").arg(active->name)
                               : QStringLiteral("Xraya · 未连接"));
    }
    updateTrayIcon();
}

void MainWindow::toggleWindowVisibility()
{
    if (isVisible() && !isMinimized()) {
        hide();
        return;
    }
    showNormal();
    raise();
    activateWindow();
}

void MainWindow::quitApplication()
{
    m_quitting = true;
    // Exit order: stop capture and roll back rules, then restore the system
    // proxy and the local core.
    if (!shutdownCaptureAndCore()) {
        m_quitting = false;
        M3::Dialog::warning(
            this, QStringLiteral("退出清理失败"),
            QStringLiteral("系统代理未能恢复。为避免桌面代理继续指向已停止的本地端口，"
                           "应用暂时保持运行。\n\n请在桌面代理设置中关闭手动代理，"
                           "或稍后再次尝试退出。"));
        return;
    }
    if (m_tray)
        m_tray->hide();
    QCoreApplication::quit();
}

void MainWindow::closeEvent(QCloseEvent *event)
{
    Settings &settings = Settings::instance();
    if (!m_quitting && settings.closeToTray() && m_tray && m_tray->isVisible()) {
        event->ignore();
        hide();
        appendLog(QStringLiteral("Minimized to the system tray; proxy remains active"));
        m_tray->showMessage(QStringLiteral("Xraya"),
                            QStringLiteral("已最小化到托盘，代理仍在运行"),
                            QSystemTrayIcon::Information, 2500);
        return;
    }

    if (!shutdownCaptureAndCore()) {
        event->ignore();
        M3::Dialog::warning(
            this, QStringLiteral("退出清理失败"),
            QStringLiteral("系统代理未能恢复。为避免桌面代理继续指向已停止的本地端口，"
                           "应用暂时保持运行。\n\n请在桌面代理设置中关闭手动代理，"
                           "或稍后再次尝试退出。"));
        return;
    }
    event->accept();
}

void MainWindow::enableSystemProxy()
{
    if (!m_systemProxy)
        return;
    Settings &s = Settings::instance();

    const int selectedMode =
        qBound(0, s.captureMode(), Settings::kCaptureModeCount - 1);
    const int activeMode = m_conn
        ? qBound(0, m_conn->captureMode(), Settings::kCaptureModeCount - 1)
        : selectedMode;
    const int captureState = m_conn
        ? m_conn->captureState()
        : static_cast<int>(CaptureMode::State::Disconnected);
    const bool transferring = (m_conn
            && (m_conn->state() == ConnectionController::State::Connecting
                || m_conn->state() == ConnectionController::State::Disconnecting))
        || captureState == static_cast<int>(CaptureMode::State::Preparing)
        || captureState == static_cast<int>(CaptureMode::State::Stopping)
        || captureState == static_cast<int>(CaptureMode::State::Active);
    // Section 1.7 hard guard: no entry point (shortcut, map chip, settings
    // switch, or connection path) may enable the system proxy while a
    // privileged capture mode is selected, active, or transitioning.
    if (isPrivilegedCaptureMode(selectedMode) || isPrivilegedCaptureMode(activeMode)
        || transferring) {
        QString reason = QStringLiteral("当前为 TUN/TProxy/Redirect 接管模式");
        if (captureState == static_cast<int>(CaptureMode::State::Preparing))
            reason = QStringLiteral("接管准备中");
        else if (captureState == static_cast<int>(CaptureMode::State::Stopping))
            reason = QStringLiteral("正在撤销接管");
        else if (!isPrivilegedCaptureMode(selectedMode)
                 && !isPrivilegedCaptureMode(activeMode))
            reason = QStringLiteral("连接/断开进行中");
        appendLog(QStringLiteral("Blocked enabling system proxy: %1 (would stack with transparent capture)").arg(reason));
        showSnack(QStringLiteral("当前无法开启系统代理：%1").arg(reason), 5000);
        refreshSystemProxyUi();
        return;
    }

    const bool connected = m_conn && m_conn->state() == ConnectionController::State::Connected;
    const int socks = connected ? m_conn->socksPort() : s.socksPort();
    const int http = connected ? m_conn->httpPort() : s.httpPort();

    QString error;
    if (!m_systemProxy->enable(http, socks, s.systemProxyBypass(), &error)) {
        appendLog(QStringLiteral("Failed to enable system proxy: %1").arg(error));
        M3::Dialog::warning(this, QStringLiteral("系统代理"), error);
        refreshSystemProxyUi();
        return;
    }
    appendLog(QStringLiteral("System proxy enabled (HTTP/HTTPS %1, SOCKS5 %2)")
                  .arg(http)
                  .arg(socks));
    refreshSystemProxyUi();
}

bool MainWindow::disableSystemProxy(bool quiet)
{
    if (!m_systemProxy || !m_systemProxy->active()) {
        refreshSystemProxyUi();
        return true;
    }
    QString error;
    if (!m_systemProxy->disable(&error)) {
        appendLog(QStringLiteral("Failed to restore system proxy: %1").arg(error));
        if (!quiet)
            showSnack(QStringLiteral("系统代理恢复失败：%1").arg(error), 7000);
        refreshSystemProxyUi();
        return false;
    }
    const bool stillActive = m_systemProxy->active();
    if (stillActive) {
        appendLog(QStringLiteral("System proxy restore failed: settings remain active"));
    } else if (!quiet) {
        appendLog(QStringLiteral("System proxy settings restored"));
    }
    refreshSystemProxyUi();
    return !stillActive;
}

void MainWindow::refreshSystemProxyUi()
{
    const bool active = m_systemProxy && m_systemProxy->active();
    if (m_settingsPage)
        m_settingsPage->setSystemProxyActive(active);
    refreshCaptureStatusUi();
}

void MainWindow::resetSessionStats()
{
    m_sessionDownBytes = 0;
    m_sessionUpBytes = 0;
    m_sessionTrafficKnown = false;
    m_sessionStartedAt = QDateTime::currentDateTime();
    updateSessionLabels();
}

void MainWindow::startSessionTimer()
{
    if (!m_sessionTimer) {
        m_sessionTimer = new QTimer(this);
        m_sessionTimer->setInterval(1000);
        connect(m_sessionTimer, &QTimer::timeout, this, &MainWindow::updateSessionLabels);
    }
    m_sessionTimer->start();
}

void MainWindow::updateSessionLabels()
{
    if (!m_sessionDurationLabel || !m_sessionTrafficLabel)
        return;
    if (!m_sessionStartedAt.isValid() || !m_connected) {
        m_sessionDurationLabel->setText(QStringLiteral("00:00:00"));
        m_sessionTrafficLabel->setText(QStringLiteral("累计 —"));
        m_sessionTrafficLabel->setToolTip(QStringLiteral("累计 —"));
        updateSheetRuntime();
        return;
    }
    const qint64 seconds =
        qMax<qint64>(0, m_sessionStartedAt.secsTo(QDateTime::currentDateTime()));
    m_sessionDurationLabel->setText(formatDuration(seconds));
    const QString trafficText =
        m_sessionTrafficKnown
            ? QStringLiteral("累计 ↓ %1 · ↑ %2")
                  .arg(formatBytes(m_sessionDownBytes), formatBytes(m_sessionUpBytes))
            : QStringLiteral("累计 —");
    m_sessionTrafficLabel->setText(trafficText);
    m_sessionTrafficLabel->setToolTip(trafficText);
    updateSheetRuntime();
}

void MainWindow::updateSheetRuntime()
{
    if (!m_sheet)
        return;
    const Settings &s = Settings::instance();
    const bool live = m_connected;
    const int activeSocks = (live && m_conn && m_conn->socksPort() > 0)
                                ? m_conn->socksPort()
                                : s.socksPort();
    const int activeHttp = (live && m_conn && m_conn->httpPort() > 0)
                               ? m_conn->httpPort()
                               : s.httpPort();
    const int socksPort = activeSocks;
    const int httpPort = activeHttp;
    m_sheet->setInboundInfo(socksPort, httpPort, s.allowLan());
    m_sheet->setTerminalProxyCommand(
        QStringLiteral("export http_proxy=http://127.0.0.1:%1 "
                       "https_proxy=http://127.0.0.1:%1 "
                       "ALL_PROXY=socks5://127.0.0.1:%2")
            .arg(httpPort)
            .arg(socksPort));

    const QString core = m_corePath.isEmpty() ? s.corePath() : m_corePath;
    const int pid = live && m_conn ? m_conn->processId() : 0;
    QString uptime;
    if (live && m_sessionStartedAt.isValid()) {
        uptime = formatDuration(m_sessionStartedAt.secsTo(QDateTime::currentDateTime()));
    } else {
        uptime = QStringLiteral("—");
    }
    m_sheet->setCoreRuntime(core, s.coreVersion(), pid, uptime,
                            m_systemProxy && m_systemProxy->active());
    m_sheet->setRoutingMode(s.routingMode());
    const QString exitText = (live && m_insightConnected && !m_insightIp.isEmpty())
                                 ? m_insightIp
                                 : QStringLiteral("127.0.0.1:%1").arg(socksPort);
    const int effectiveMode = live && m_conn && m_conn->state() == ConnectionController::State::Connected
        ? m_conn->activeRoutingMode() : s.routingMode();
    m_sheet->setSummaryExitInfo(exitText, routingModeName(effectiveMode), live);
}

QString MainWindow::routingModeName(int mode)
{
    switch (qBound(0, mode, 3)) {
    case 1:
        return QStringLiteral("全局代理");
    case 2:
        return QStringLiteral("全局直连");
    case 3:
        return QStringLiteral("纯自定义");
    default:
        return QStringLiteral("规则分流");
    }
}

QString MainWindow::geoModeName() const
{
    switch (Settings::instance().geoMode()) {
    case Settings::GeoMode::Offline:
        return QStringLiteral("离线库");
    case Settings::GeoMode::Online:
        return QStringLiteral("在线 GeoIP");
    }
    return QStringLiteral("离线库");
}

void MainWindow::applyRoutingMode(int mode)
{
    const int clamped = qBound(0, mode, 3);
    Settings &s = Settings::instance();
    const int previous = s.routingMode();
    s.setRoutingMode(clamped);
    if (!s.save()) {
        s.setRoutingMode(previous);
        showSnack(s.lastError(), 6000);
        syncRoutingMode();
        return;
    }
    appendLog(QStringLiteral("Routing mode: %1 (takes effect on the next connection)")
                  .arg(routingModeLogName(clamped)));
    syncRoutingMode();
    if (m_conn && m_conn->state() == ConnectionController::State::Connected
        && clamped != m_conn->activeRoutingMode())
        showSnack(QStringLiteral("规则已保存，重连后生效"), 4000);
}

void MainWindow::syncRoutingMode()
{
    const int mode = Settings::instance().routingMode();
    if (m_settingsPage)
        m_settingsPage->setRoutingMode(mode);
    if (m_routingPage)
        m_routingPage->setRoutingMode(mode);
    rebuildTrayMenus();
    updateSessionLabels();
    updateSheetRuntime();
}

void MainWindow::startGeoUpdate()
{
    if (m_geoReply)
        return;

    if (!m_geoNet)
        m_geoNet = new QNetworkAccessManager(this);

    if (!m_geoDialog) {
        m_geoDialog = new M3::Dialog(this);
        m_geoDialog->setTitle(QStringLiteral("更新 GeoIP 数据"));
        m_geoDialog->setMessage(
            QStringLiteral("正在下载 geoip.dat 与 geosite.dat 到数据目录。"
                           "下载完成后，规则分流中的「绕过大陆」才会生效。"));
        m_geoDialog->setKind(M3::Dialog::Kind::Info);
        m_geoProgress = new M3::LinearProgress(m_geoDialog);
        m_geoProgress->setObjectName(QStringLiteral("geoUpdateProgress"));
        m_geoProgress->setIndeterminate(true);
        m_geoDialog->addContent(m_geoProgress);
        m_geoDialogLabel = new QLabel(m_geoDialog);
        m_geoDialogLabel->setObjectName(QStringLiteral("geoUpdateLabel"));
        m_geoDialogLabel->setWordWrap(true);
        m_geoDialog->addContent(m_geoDialogLabel);
        m_geoDialog->addAction(QStringLiteral("关闭"), false, false, [this] {
            if (m_geoReply) {
                m_geoReply->abort();
            }
            if (m_geoDialog) {
                m_geoDialog->reject();
                m_geoDialog->deleteLater();
                m_geoDialog = nullptr;
            }
        });
    }
    m_geoUpdateError.clear();
    m_geoAssetIndex = 0;
    m_geoDialog->show();
    emit geoUpdateProgress(0);
    fetchGeoAsset(0);
}

void MainWindow::fetchGeoAsset(int index)
{
    const int mirror = qBound(0, QSettings().value(QStringLiteral("geo/mirror"), 0).toInt(), 2);
    const QString geoIpUrl =
        QStringLiteral("https://github.com/v2fly/geoip/releases/latest/download/geoip.dat");
    const QString geoSiteUrl = QStringLiteral(
        "https://github.com/v2fly/domain-list-community/releases/latest/download/geosite.dat");
    auto throughMirror = [mirror](const QString &url) {
        if (mirror == 1)
            return QStringLiteral("https://ghfast.top/%1").arg(url);
        if (mirror == 2)
            return QStringLiteral("https://gh-proxy.com/%1").arg(url);
        return url;
    };
    const QStringList kUrls = {throughMirror(geoIpUrl), throughMirror(geoSiteUrl)};
    static const QStringList kNames = {QStringLiteral("geoip.dat"), QStringLiteral("geosite.dat")};
    if (index >= kUrls.size()) {
        finishGeoUpdate(true, QStringLiteral("GeoIP / GeoSite 数据已更新"));
        return;
    }
    m_geoAssetIndex = index;
    const QString destination = Paths::dataDir() + QLatin1Char('/') + kNames.at(index);

    QNetworkRequest request{QUrl(kUrls.at(index))};
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                         QNetworkRequest::NoLessSafeRedirectPolicy);
    request.setHeader(QNetworkRequest::UserAgentHeader, QStringLiteral("Xraya/0.1.0"));
    request.setTransferTimeout(60000);

    m_geoReply = m_geoNet->get(request);
    appendLog(QStringLiteral("Downloading %1...").arg(kNames.at(index)));
    if (m_geoDialogLabel)
        m_geoDialogLabel->setText(QStringLiteral("正在下载 %1…").arg(kNames.at(index)));
    if (m_geoProgress) {
        m_geoProgress->setIndeterminate(false);
        m_geoProgress->setValue(static_cast<qreal>(index) / kUrls.size());
    }

    connect(m_geoReply, &QNetworkReply::downloadProgress, this,
            [this, index](qint64 received, qint64 total) {
                if (!m_geoProgress || total <= 0)
                    return;
                const qreal within = static_cast<qreal>(received) / static_cast<qreal>(total);
                m_geoProgress->setValue((index + within) / 2.0);
                emit geoUpdateProgress(qRound(((index + within) / 2.0) * 100.0));
            });
    connect(m_geoReply, &QNetworkReply::finished, this, [this, destination, name = kNames.at(index)] {
        QNetworkReply *reply = m_geoReply;
        m_geoReply = nullptr;
        if (!reply)
            return;
        reply->deleteLater();
        if (reply->error() != QNetworkReply::NoError) {
            m_geoUpdateError = reply->errorString();
            finishGeoUpdate(false, QStringLiteral("下载 %1 失败：%2").arg(name, m_geoUpdateError));
            return;
        }
        const QByteArray payload = reply->readAll();
        if (payload.size() < 1024) {
            finishGeoUpdate(false, QStringLiteral("%1 内容异常（仅 %2 字节）")
                                       .arg(name)
                                       .arg(payload.size()));
            return;
        }
        QSaveFile file(destination);
        if (!file.open(QIODevice::WriteOnly) || file.write(payload) != payload.size()
            || !file.commit()) {
            finishGeoUpdate(false, QStringLiteral("保存 %1 失败：%2").arg(name, file.errorString()));
            return;
        }
        appendLog(QStringLiteral("%1 updated (%2 KB)").arg(name).arg(payload.size() / 1024));
        fetchGeoAsset(m_geoAssetIndex + 1);
    });
}

void MainWindow::finishGeoUpdate(bool ok, const QString &message)
{
    if (m_geoProgress) {
        m_geoProgress->setIndeterminate(false);
        m_geoProgress->setValue(ok ? 1.0 : m_geoProgress->value());
    }
    if (m_geoDialogLabel)
        m_geoDialogLabel->setText(message);
    appendLog(ok ? QStringLiteral("GeoIP/GeoSite data updated")
                 : QStringLiteral("GeoIP/GeoSite update failed"));
    emit geoUpdateProgress(ok ? 100 : 0);
    emit geoUpdateFinished(ok, message);
    showSnack(ok ? QStringLiteral("GeoIP 数据已更新") : QStringLiteral("GeoIP 更新失败：%1").arg(message),
              ok ? 5000 : 9000);
    if (ok) {
        delete m_offlineGeo;
        m_offlineGeo = nullptr;
    }
    if (m_routingPage)
        m_routingPage->reload();
    if (ok && m_geoDialog) {
        m_geoDialog->accept();
        m_geoDialog->deleteLater();
        m_geoDialog = nullptr;
        m_geoProgress = nullptr;
        m_geoDialogLabel = nullptr;
    }
}

void MainWindow::exportBackup()
{
    const QString path = QFileDialog::getSaveFileName(
        this, QStringLiteral("导出 Xraya 备份"),
        QStringLiteral("xraya-backup-%1.json")
            .arg(QDateTime::currentDateTime().toString(QStringLiteral("yyyyMMdd-HHmm"))),
        QStringLiteral("JSON (*.json)"));
    if (path.isEmpty())
        return;

    QJsonObject root;
    root.insert(QStringLiteral("schemaVersion"), 1);
    root.insert(QStringLiteral("exportedAt"),
                QDateTime::currentDateTimeUtc().toString(Qt::ISODate));
    root.insert(QStringLiteral("settings"), Settings::instance().toJson());

    const QString profilesPath = Paths::dataDir() + QStringLiteral("/profiles.json");
    if (QFileInfo::exists(profilesPath)) {
        QFile profiles(profilesPath);
        if (!profiles.open(QIODevice::ReadOnly)) {
            M3::Dialog::warning(
                this, QStringLiteral("导出备份"),
                QStringLiteral("无法读取节点数据：%1").arg(profiles.errorString()));
            return;
        }
        QJsonParseError profilesError{};
        const QJsonDocument doc = QJsonDocument::fromJson(profiles.readAll(), &profilesError);
        if (profilesError.error != QJsonParseError::NoError || !doc.isObject()) {
            M3::Dialog::warning(
                this, QStringLiteral("导出备份"),
                QStringLiteral("节点数据文件无效：%1").arg(profilesError.errorString()));
            return;
        }
        root.insert(QStringLiteral("profiles"), doc.object());
    } else {
        root.insert(QStringLiteral("profiles"), QJsonObject());
    }

    QJsonArray rules;
    for (const RoutingRule &rule : RoutingRuleStore::shared().rules())
        rules.append(rule.toJson());
    root.insert(QStringLiteral("routingRules"), rules);

    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly)
        || file.write(QJsonDocument(root).toJson(QJsonDocument::Indented)) < 0
        || !file.commit()) {
        M3::Dialog::warning(this, QStringLiteral("导出备份"),
                            QStringLiteral("写入失败：%1").arg(file.errorString()));
        return;
    }
    appendLog(QStringLiteral("Backup exported: %1").arg(path));
    showSnack(QStringLiteral("备份已导出"), 4000);
}

void MainWindow::importBackup()
{
    const QString path = QFileDialog::getOpenFileName(
        this, QStringLiteral("从 Xraya 备份恢复"), QString(),
        QStringLiteral("JSON (*.json)"));
    if (path.isEmpty())
        return;
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        M3::Dialog::warning(this, QStringLiteral("恢复备份"),
                            QStringLiteral("无法读取：%1").arg(file.errorString()));
        return;
    }
    QJsonParseError error{};
    const QJsonDocument doc = QJsonDocument::fromJson(file.readAll(), &error);
    if (error.error != QJsonParseError::NoError || !doc.isObject()) {
        M3::Dialog::warning(this, QStringLiteral("恢复备份"),
                            QStringLiteral("不是有效的备份文件：%1").arg(error.errorString()));
        return;
    }
    const QJsonObject root = doc.object();
    const QJsonValue settingsValue = root.value(QStringLiteral("settings"));
    const QJsonValue profilesValue = root.value(QStringLiteral("profiles"));
    const QJsonValue rulesValue = root.value(QStringLiteral("routingRules"));
    if (!settingsValue.isObject() || !profilesValue.isObject() || !rulesValue.isArray()) {
        M3::Dialog::warning(
            this, QStringLiteral("恢复备份"),
            QStringLiteral("备份文件不完整：必须包含 settings、profiles 和 routingRules。"));
        return;
    }
    const QJsonArray rulesArray = rulesValue.toArray();
    QVector<RoutingRule> stagedRules;
    stagedRules.reserve(rulesArray.size());
    for (const QJsonValue &value : rulesArray) {
        if (!value.isObject()) {
            M3::Dialog::warning(this, QStringLiteral("恢复备份"),
                                QStringLiteral("备份中的分流规则格式无效。"));
            return;
        }
        RoutingRule rule = RoutingRule::fromJson(value.toObject());
        const QString validation = RoutingRuleStore::validate(rule);
        if (!validation.isEmpty()) {
            M3::Dialog::warning(this, QStringLiteral("恢复备份"),
                                QStringLiteral("备份中的分流规则无效：%1").arg(validation));
            return;
        }
        if (rule.id.isEmpty())
            rule.id = QUuid::createUuid().toString(QUuid::WithoutBraces);
        stagedRules.append(rule);
    }
    if (!M3::Dialog::confirm(
            this, QStringLiteral("恢复备份"),
            QStringLiteral("恢复会覆盖当前的节点、订阅、分流规则与设置，且不可撤销。\n"
                           "确定继续吗？"),
            QStringLiteral("覆盖并恢复"), QStringLiteral("取消"), true)) {
        return;
    }

    if (m_conn && m_conn->state() != ConnectionController::State::Disconnected
        && m_conn->state() != ConnectionController::State::Failed) {
        m_conn->disconnect();
        QEventLoop waitLoop;
        QTimer waitTimer;
        waitTimer.setSingleShot(true);
        const QMetaObject::Connection stateConnection =
            connect(m_conn, &ConnectionController::stateChanged, &waitLoop,
                    [&waitLoop](ConnectionController::State state) {
                        if (state == ConnectionController::State::Disconnected
                            || state == ConnectionController::State::Failed) {
                            waitLoop.quit();
                        }
                    });
        waitTimer.start(10000);
        connect(&waitTimer, &QTimer::timeout, &waitLoop, &QEventLoop::quit);
        if (m_conn->state() != ConnectionController::State::Disconnected
            && m_conn->state() != ConnectionController::State::Failed) {
            waitLoop.exec();
        }
        disconnect(stateConnection);
        if (m_conn->state() != ConnectionController::State::Disconnected
            && m_conn->state() != ConnectionController::State::Failed) {
            M3::Dialog::warning(
                this, QStringLiteral("恢复备份"),
                QStringLiteral("当前连接未能及时断开，备份未导入。请手动断开后重试。"));
            return;
        }
    }

    const QString profilesPath = Paths::dataDir() + QStringLiteral("/profiles.json");
    QByteArray previousProfiles;
    bool hadPreviousProfiles = false;
    {
        QFile existing(profilesPath);
        if (existing.open(QIODevice::ReadOnly)) {
            previousProfiles = existing.readAll();
            hadPreviousProfiles = true;
        }
    }
    QSaveFile profiles(profilesPath);
    if (!profiles.open(QIODevice::WriteOnly)
        || profiles.write(QJsonDocument(profilesValue.toObject()).toJson()) < 0) {
        M3::Dialog::warning(this, QStringLiteral("恢复备份"),
                            QStringLiteral("无法写入节点数据：%1").arg(profiles.errorString()));
        return;
    }

    const QJsonObject previousSettings = Settings::instance().toJson();
    Settings::instance().fromJson(settingsValue.toObject());
    if (!Settings::instance().save()) {
        Settings::instance().fromJson(previousSettings);
        profiles.cancelWriting();
        M3::Dialog::warning(this, QStringLiteral("恢复备份"),
                            QStringLiteral("无法写入设置，备份未导入。"));
        return;
    }
    if (!profiles.commit()) {
        Settings::instance().fromJson(previousSettings);
        Settings::instance().save();
        M3::Dialog::warning(this, QStringLiteral("恢复备份"),
                            QStringLiteral("无法提交节点数据，备份未导入：%1")
                                .arg(profiles.errorString()));
        return;
    }

    RoutingRuleStore &ruleStore = RoutingRuleStore::shared();
    QString ruleError;
    if (!ruleStore.replaceAll(stagedRules, &ruleError)) {
        bool profilesRestored = true;
        if (hadPreviousProfiles) {
            QSaveFile restore(profilesPath);
            profilesRestored = restore.open(QIODevice::WriteOnly)
                && restore.write(previousProfiles) >= 0 && restore.commit();
        } else {
            profilesRestored = QFile::remove(profilesPath) || !QFileInfo::exists(profilesPath);
        }
        Settings::instance().fromJson(previousSettings);
        const bool settingsRestored = Settings::instance().save();
        M3::Dialog::warning(
            this, QStringLiteral("恢复备份"),
            QStringLiteral("分流规则恢复失败：%1\n%2")
                .arg(ruleError.isEmpty() ? QStringLiteral("写入失败") : ruleError,
                     profilesRestored && settingsRestored
                         ? QStringLiteral("节点与设置已回滚到导入前状态。")
                         : QStringLiteral("节点或设置回滚未能完全确认，请检查日志与配置文件。")));
        return;
    }

    {
        QSettings qs;
        qs.setValue(QStringLiteral("migration/connectionSettingsFromJsonAuthoritative"), true);
        qs.sync();
    }

    m_store->load();
    m_profilesPage->rebuild();
    m_settingsPage->reload();
    applyTheme();
    appendLog(QStringLiteral("Restored from backup: %1").arg(path));
    showSnack(QStringLiteral("备份已恢复"), 5000);
}

void MainWindow::showConfigPreview()
{
    QFile file(Paths::configFile());
    if (!file.open(QIODevice::ReadOnly)) {
        M3::Dialog::warning(
            this, QStringLiteral("运行配置"),
            QStringLiteral("还没有生成过运行配置。\n\n先连接一次节点，内核配置会写入：\n%1")
                .arg(Paths::configFile()));
        return;
    }
    const QString raw = QString::fromUtf8(file.readAll());
    file.close();
    if (raw.trimmed().isEmpty()) {
        M3::Dialog::warning(this, QStringLiteral("运行配置"),
                            QStringLiteral("当前 config.json 为空。"));
        return;
    }

    auto *dialog = new M3::Dialog(this);
    dialog->setTitle(QStringLiteral("运行中的 config.json"));
    dialog->setKind(M3::Dialog::Kind::Info);
    dialog->setMessage(QStringLiteral("默认展示脱敏内容。切换到「显示原文」可查看包含凭据的完整配置。"));

    auto *toggleRow = new QWidget(dialog);
    auto *toggleLayout = new QHBoxLayout(toggleRow);
    toggleLayout->setContentsMargins(0, 0, 0, 0);
    auto *toggleLabel = new QLabel(QStringLiteral("显示原文（含 UUID / 密码）"), toggleRow);
    toggleLabel->setStyleSheet(QStringLiteral("color:%1;background:transparent;")
                                   .arg(Theme::palette().warning.name()));
    auto *toggle = new M3::Switch(toggleRow);
    toggle->setObjectName(QStringLiteral("configPreviewRawSwitch"));
    toggleLayout->addWidget(toggleLabel);
    toggleLayout->addStretch(1);
    toggleLayout->addWidget(toggle);
    dialog->addContent(toggleRow);

    auto *search = new QLineEdit(dialog);
    search->setObjectName(QStringLiteral("configPreviewSearch"));
    search->setPlaceholderText(QStringLiteral("在配置里搜索关键字（Enter 跳到下一个）"));
    dialog->addContent(search);

    auto *view = new QPlainTextEdit(dialog);
    view->setObjectName(QStringLiteral("configPreviewText"));
    view->setReadOnly(true);
    view->setMinimumHeight(320);
    view->setFont(monoDataFont(12));
    view->setPlainText(redactedConfigText(raw));
    dialog->addContent(view);

    connect(search, &QLineEdit::returnPressed, view, [view, search] {
        const QString term = search->text();
        if (term.isEmpty())
            return;
        if (!view->find(term)) {
            view->moveCursor(QTextCursor::Start);
            view->find(term);
        }
    });

    connect(toggle, &QAbstractButton::toggled, view, [view, raw](bool checked) {
        view->setPlainText(checked ? raw : redactedConfigText(raw));
    });

    dialog->addValidatedAction(QStringLiteral("复制"), false, false, [this, view] {
        QGuiApplication::clipboard()->setText(view->toPlainText());
        showSnack(QStringLiteral("配置已复制到剪贴板"), 3000);
        return false;
    });
    dialog->addValidatedAction(QStringLiteral("导出…"), false, false, [this, dialog, view] {
        const QString path = QFileDialog::getSaveFileName(
            dialog, QStringLiteral("导出运行配置"),
            QStringLiteral("config.json"), QStringLiteral("JSON (*.json)"));
        if (path.isEmpty())
            return false;
        QSaveFile file(path);
        if (!file.open(QIODevice::WriteOnly) || file.write(view->toPlainText().toUtf8()) < 0
            || !file.commit()) {
            M3::Dialog::warning(this, QStringLiteral("导出配置"),
                                QStringLiteral("写入失败：%1").arg(file.errorString()));
            return false;
        }
        appendLog(QStringLiteral("Runtime configuration exported: %1").arg(path));
        showSnack(QStringLiteral("配置已导出"), 3000);
        return false;
    });
    dialog->addAction(QStringLiteral("关闭"), true, false, [dialog] { dialog->accept(); });
    dialog->open();
    connect(dialog, &QDialog::finished, dialog, &QObject::deleteLater);
}

void MainWindow::checkCoreUpdate()
{
    if (m_coreReply)
        return;
    if (!m_coreNet)
        m_coreNet = new QNetworkAccessManager(this);

    if (!m_coreDialog) {
        m_coreDialog = new M3::Dialog(this);
        m_coreDialog->setTitle(QStringLiteral("检查内核更新"));
        m_coreDialog->setMessage(QStringLiteral("正在查询 Xray-core 最新版本…"));
        m_coreDialog->setKind(M3::Dialog::Kind::Info);
        m_coreProgress = new M3::LinearProgress(m_coreDialog);
        m_coreProgress->setObjectName(QStringLiteral("coreUpdateProgress"));
        m_coreProgress->setIndeterminate(true);
        m_coreDialog->addContent(m_coreProgress);
        m_coreDialogLabel = new QLabel(m_coreDialog);
        m_coreDialogLabel->setObjectName(QStringLiteral("coreUpdateLabel"));
        m_coreDialogLabel->setWordWrap(true);
        m_coreDialog->addContent(m_coreDialogLabel);
        m_coreDialog->addAction(QStringLiteral("关闭"), false, false, [this] {
            if (m_coreReply)
                m_coreReply->abort();
            if (m_coreDialog) {
                m_coreDialog->reject();
                m_coreDialog->deleteLater();
                m_coreDialog = nullptr;
            }
        });
    }
    m_coreDialog->show();

    QNetworkRequest request{QUrl(QStringLiteral(
        "https://api.github.com/repos/XTLS/Xray-core/releases/latest"))};
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                         QNetworkRequest::NoLessSafeRedirectPolicy);
    request.setRawHeader("Accept", "application/vnd.github+json");
    request.setHeader(QNetworkRequest::UserAgentHeader, QStringLiteral("Xraya/0.1.0"));
    request.setTransferTimeout(20000);
    m_coreReply = m_coreNet->get(request);
    connect(m_coreReply, &QNetworkReply::finished, this, [this] {
        QNetworkReply *reply = m_coreReply;
        m_coreReply = nullptr;
        if (!reply)
            return;
        reply->deleteLater();
        if (reply->error() != QNetworkReply::NoError) {
            if (m_coreDialogLabel)
                m_coreDialogLabel->setText(
                    QStringLiteral("查询失败：%1").arg(reply->errorString()));
            appendLog(QStringLiteral("Core update check failed: %1").arg(reply->errorString()));
            return;
        }
        const QJsonObject release = QJsonDocument::fromJson(reply->readAll()).object();
        const QString tag = release.value(QStringLiteral("tag_name")).toString();
        const QString arch = QSysInfo::currentCpuArchitecture().toLower();
        const QString archToken = (arch.contains(QStringLiteral("arm"))
                                   || arch.contains(QStringLiteral("aarch64")))
                                      ? QStringLiteral("linux-arm64")
                                      : QStringLiteral("linux-64");
        QUrl assetUrl;
        const QJsonArray assets = release.value(QStringLiteral("assets")).toArray();
        for (const QJsonValue &value : assets) {
            const QJsonObject asset = value.toObject();
            const QString name = asset.value(QStringLiteral("name")).toString();
            if (name.contains(archToken, Qt::CaseInsensitive)
                && name.endsWith(QStringLiteral(".zip"), Qt::CaseInsensitive)) {
                assetUrl = QUrl(asset.value(QStringLiteral("browser_download_url")).toString());
                break;
            }
        }
        if (!assetUrl.isValid() || tag.isEmpty()) {
            if (m_coreDialogLabel)
                m_coreDialogLabel->setText(
                    QStringLiteral("未在 latest release 中找到 linux-64 的 zip 包。"));
            appendLog(QStringLiteral("Core update: no linux-64 asset found (tag=%1)").arg(tag));
            return;
        }
        if (m_coreDialogLabel)
            m_coreDialogLabel->setText(QStringLiteral("发现 %1，正在下载…").arg(tag));
        if (m_coreProgress)
            m_coreProgress->setIndeterminate(false);
        downloadCoreUpdate(assetUrl, tag);
    });
}

void MainWindow::downloadCoreUpdate(const QUrl &url, const QString &tag)
{
    m_coreTag = tag;
    QDir().mkpath(Paths::dataDir() + QStringLiteral("/updates"));
    m_coreDownloadPath =
        Paths::dataDir() + QStringLiteral("/updates/xray-%1.zip").arg(tag);

    QNetworkRequest request{url};
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                         QNetworkRequest::NoLessSafeRedirectPolicy);
    request.setHeader(QNetworkRequest::UserAgentHeader, QStringLiteral("Xraya/0.1.0"));
    request.setTransferTimeout(120000);
    m_coreReply = m_coreNet->get(request);
    appendLog(QStringLiteral("Downloading core %1...").arg(tag));

    connect(m_coreReply, &QNetworkReply::downloadProgress, this,
            [this](qint64 received, qint64 total) {
                if (m_coreProgress && total > 0)
                    m_coreProgress->setValue(static_cast<qreal>(received) / static_cast<qreal>(total));
                if (m_coreDialogLabel)
                    m_coreDialogLabel->setText(
                        total > 0
                            ? QStringLiteral("正在下载 %1 · %2 / %3 MB")
                                  .arg(m_coreTag)
                                  .arg(received / 1024 / 1024)
                                  .arg(total / 1024 / 1024)
                            : QStringLiteral("正在下载 %1…").arg(m_coreTag));
            });
    connect(m_coreReply, &QNetworkReply::finished, this, [this] {
        QNetworkReply *reply = m_coreReply;
        m_coreReply = nullptr;
        if (!reply)
            return;
        reply->deleteLater();
        if (reply->error() != QNetworkReply::NoError) {
            if (m_coreDialogLabel)
                m_coreDialogLabel->setText(QStringLiteral("下载失败：%1").arg(reply->errorString()));
            appendLog(QStringLiteral("Core download failed: %1").arg(reply->errorString()));
            return;
        }
        const QByteArray payload = reply->readAll();
        QSaveFile file(m_coreDownloadPath);
        if (!file.open(QIODevice::WriteOnly) || file.write(payload) != payload.size()
            || !file.commit()) {
            if (m_coreDialogLabel)
                m_coreDialogLabel->setText(QStringLiteral("保存失败：%1").arg(file.errorString()));
            return;
        }
        if (m_coreDialogLabel)
            m_coreDialogLabel->setText(QStringLiteral("下载完成，正在校验并替换…"));
        m_coreDownloadError.clear();
        finishCoreUpdate();
    });
}

void MainWindow::finishCoreUpdate()
{
    if (m_coreProgress)
        m_coreProgress->setValue(1.0);

    const QString extractDir = Paths::runtimeDir() + QStringLiteral("/core-update");
    QDir(extractDir).removeRecursively();
    QDir().mkpath(extractDir);

    QProcess unzip;
    unzip.start(QStringLiteral("unzip"),
                {QStringLiteral("-o"), QStringLiteral("-j"), m_coreDownloadPath,
                 QStringLiteral("xray"), QStringLiteral("-d"), extractDir});
    if (!unzip.waitForFinished(30000) || unzip.exitStatus() != QProcess::NormalExit
        || unzip.exitCode() != 0) {
        const QString detail = QString::fromUtf8(unzip.readAllStandardError()).trimmed();
        const QString message = QStringLiteral("解压内核失败（需要系统安装 unzip）：%1").arg(detail);
        if (m_coreDialogLabel)
            m_coreDialogLabel->setText(message);
        appendLog(QStringLiteral("Core update failed: could not extract the archive (unzip required)"));
        return;
    }

    const QString extracted = extractDir + QStringLiteral("/xray");
    if (!QFileInfo::exists(extracted)) {
        const QString message = QStringLiteral("压缩包内未找到 xray 可执行文件。");
        if (m_coreDialogLabel)
            m_coreDialogLabel->setText(message);
        appendLog(QStringLiteral("Core update failed: xray executable missing from the archive"));
        return;
    }

    QProcess verify;
    verify.setProcessChannelMode(QProcess::MergedChannels);
    verify.start(extracted, {QStringLiteral("version")});
    if (!verify.waitForFinished(5000) || verify.exitStatus() != QProcess::NormalExit
        || verify.exitCode() != 0) {
        const QString message = QStringLiteral("新内核无法执行（version 校验失败），已保留当前内核。");
        if (m_coreDialogLabel)
            m_coreDialogLabel->setText(message);
        appendLog(QStringLiteral("Core update failed: extracted core failed version verification; keeping the current core"));
        return;
    }

    const QString versionLine =
        QString::fromUtf8(verify.readAll()).split(QLatin1Char('\n')).value(0).trimmed();

    Settings &settings = Settings::instance();
    QString destination = settings.corePath();
    if (destination.trimmed().isEmpty() || !QFileInfo(destination).isWritable()) {
        const QString binDir = Paths::dataDir() + QStringLiteral("/bin");
        QDir().mkpath(binDir);
        destination = binDir + QStringLiteral("/xray");
    }
    if (QFileInfo::exists(destination)) {
        const QString backup = destination + QStringLiteral(".bak");
        QFile::remove(backup);
        QFile::rename(destination, backup);
    }
    if (!QFile::copy(extracted, destination)) {
        const QString message = QStringLiteral("替换内核失败：无法写入 %1").arg(destination);
        if (m_coreDialogLabel)
            m_coreDialogLabel->setText(message);
        appendLog(QStringLiteral("Core update failed: could not write %1").arg(destination));
        return;
    }
    QFile::setPermissions(destination, QFile::permissions(destination) | QFileDevice::ExeOwner
                                            | QFileDevice::ExeGroup | QFileDevice::ExeOther);

    m_corePath = destination;
    settings.setCorePath(destination);
    settings.setCoreVersion(versionLine);
    settings.save();

    appendLog(QStringLiteral("Core updated to %1 (%2)").arg(m_coreTag, versionLine));
    if (m_coreDialogLabel)
        m_coreDialogLabel->setText(QStringLiteral("已更新到 %1\n%2").arg(m_coreTag, versionLine));
    showSnack(QStringLiteral("内核已更新到 %1").arg(m_coreTag), 6000);

    QDir(extractDir).removeRecursively();
    QFile::remove(m_coreDownloadPath);

    if (m_settingsPage) {
        m_settingsPage->reload();
        m_settingsPage->applyTheme();
    }
    updateSheetRuntime();
    if (m_coreDialog) {
        m_coreDialog->accept();
        m_coreDialog->deleteLater();
        m_coreDialog = nullptr;
        m_coreProgress = nullptr;
        m_coreDialogLabel = nullptr;
    }
}

void MainWindow::buildUi()
{
    setWindowTitle(QStringLiteral("Xraya — Xray 客户端"));
    resize(1280, 800);
    setMinimumSize(900, 640);

    m_host = new WallpaperHost(this);
    m_host->setObjectName(QStringLiteral("appHost"));
    m_snackbar = new M3::Snackbar(m_host);

    auto *layout = new QHBoxLayout(m_host);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);

    m_pageStack = new QStackedWidget(m_host);
    m_pageStack->setObjectName(QStringLiteral("pageStack"));
    m_pageStack->setAutoFillBackground(false);
    layout->addWidget(m_pageStack, 1);

    m_pane = new MapPane;
    m_map = m_pane->mapView();
    m_sheet = m_pane->bottomSheet();
    m_pageStack->addWidget(m_pane);

    connect(m_pane, &MapPane::zoomInRequested, this, [this] { m_map->zoomBy(1.25); });
    connect(m_pane, &MapPane::zoomOutRequested, this, [this] { m_map->zoomBy(0.8); });
    connect(m_pane, &MapPane::resetViewRequested, this, [this] { m_map->resetView(); });
    connect(m_pane, &MapPane::exitChipClicked, this, &MainWindow::reprobeExitIp);

    m_sidebar = buildSidebar();
    m_sidebar->raise();

    m_pane->setOverlayLeftInset(kSidebarWidth + kSidebarMarginLeft + kSidebarGap);

    m_host->installEventFilter(this);

    setCentralWidget(m_host);

    m_startButton = new M3::PillButton(QStringLiteral("连接"));
    m_startButton->setObjectName(QStringLiteral("primaryButton"));
    m_startButton->setButtonSize(M3::ButtonSize::Medium);
    m_startButton->setVariant(M3::ButtonVariant::Filled);
    m_startButton->setLeadingIcon(QStringLiteral(":/icons/power.svg"), kButtonIconPixels);
    connect(m_startButton, &QPushButton::clicked, this, [this] {
        if (m_connected)
            onStopClicked();
        else
            onStartClicked();
    });

    m_sheet->setContentWidget(m_sheet->createOverviewPage());
    m_sheet->setContentWidget(buildQuickSwitchPage());
    m_sheet->ensureDetailPageInstalled();

    buildDockControls();

    connect(m_sheet, &BottomSheet::summaryNodeClicked, this, &MainWindow::showQuickSwitch);

    connect(m_sheet, &BottomSheet::summaryIpBlockClicked, this, [this] {
        if (!m_sheet)
            return;
        if (m_sheet->snap() == BottomSheet::Snap::Collapsed)
            m_sheet->setSnap(BottomSheet::Snap::Half, true);
        m_sheet->showMainExpanded();
    });
    connect(m_sheet, &BottomSheet::ipBarClicked, this, [this] {
        if (!m_sheet)
            return;
        if (m_sheet->snap() == BottomSheet::Snap::Collapsed)
            m_sheet->setSnap(BottomSheet::Snap::Half, true);
        m_sheet->showIpDetail();
    });
    m_routeProbe = new RouteProbe(this);
    m_hopGeo = new IpGeoLookup(this);
    m_hopGeo->setObjectName(QStringLiteral("hopGeoLookup"));
    connect(m_sheet, &BottomSheet::routeTestRequested, this, &MainWindow::startRouteTest);
    connect(m_sheet, &BottomSheet::showHopRouteChanged, this, [this](bool enabled) {
        if (!m_map)
            return;
        if (enabled) {
            if (!applyHopRouteToMap()) {
                if (m_sheet) {
                    m_sheet->setShowHopRoute(false);
                    m_sheet->setRouteStatus(QStringLiteral("尚无可用跳点数据，请先测试当前线路"),
                                            false);
                }
            }
        } else {
            m_map->setShowHopRoute(false);
        }
    });
    connect(m_routeProbe, &RouteProbe::finished, this,
            [this](const QVector<RouteProbe::Hop> &hops, bool truncated) {
                const bool connectedNow = m_insightConnected && m_connected && m_conn
                                          && m_conn->state() == ConnectionController::State::Connected;
                if (!connectedNow || m_routeProbeGeneration != m_routeGeneration)
                    return;

                m_routeTestBusy = false;
                if (hops.isEmpty()) {
                    m_hopDisplays.clear();
                    m_hopGeoIndex = 0;
                    m_hopCountText = QStringLiteral("—");
                    if (m_sheet) {
                        m_sheet->setRouteTestBusy(false);
                        m_sheet->setRouteStatus(QStringLiteral("未获得跳点（目标可能屏蔽探测）"),
                                                true);
                    }
                    if (m_map) {
                        m_map->setRouteHops({});
                        m_map->setShowHopRoute(false);
                    }
                    refreshIpPresentation();
                    appendLog(QStringLiteral("Route test returned no hops (target may block probes)"));
                    return;
                }

                m_routeTruncated = truncated;
                m_hopDisplays.clear();
                m_hopGeoIndex = 0;
                int maxTtl = 0;
                for (const RouteProbe::Hop &hop : hops) {
                    HopDisplay display;
                    display.ttl = hop.ttl;
                    display.address = hop.address;
                    display.hasReply = hop.hasReply;
                    if (hop.hasReply) {
                        display.rttText = hop.rttMs >= 0
                                              ? QStringLiteral("%1 ms").arg(hop.rttMs)
                                              : QStringLiteral("—");
                        if (hop.address.isEmpty())
                            display.location = QStringLiteral("未知");
                    } else {
                        display.location = QStringLiteral("无应答");
                        display.rttText = QStringLiteral("—");
                    }
                    maxTtl = qMax(maxTtl, hop.ttl);
                    m_hopDisplays.append(display);
                }

                const int hopCount = maxTtl > 0 ? maxTtl : hops.size();
                m_hopCountText = QStringLiteral("%1 跳").arg(hopCount);
                if (truncated)
                    appendLog(QStringLiteral("Route test result may be incomplete (timeout)"));
                refreshIpPresentation();

                if (m_sheet)
                    m_sheet->setRouteTestBusy(true);
                resolveNextHopGeo();
            });
    connect(m_routeProbe, &RouteProbe::failed, this, [this](const QString &reason) {
        const bool connectedNow = m_insightConnected && m_connected && m_conn
                                  && m_conn->state() == ConnectionController::State::Connected;
        if (!connectedNow || m_routeProbeGeneration != m_routeGeneration)
            return;

        m_routeTestBusy = false;
        m_hopDisplays.clear();
        m_hopGeoIndex = 0;
        m_hopCountText = QStringLiteral("—");
        if (m_sheet) {
            m_sheet->setRouteTestBusy(false);
            m_sheet->setRouteStatus(reason, true);
        }
        if (m_map) {
            m_map->setRouteHops({});
            m_map->setShowHopRoute(false);
        }
        refreshIpPresentation();
        appendLog(QStringLiteral("Route test failed: %1").arg(reason));
    });
    connect(m_hopGeo, &IpGeoLookup::finished, this,
            [this](const IpGeoLookup::GeoInfo &info) {
                const bool connectedNow = m_insightConnected && m_connected && m_conn
                                          && m_conn->state() == ConnectionController::State::Connected;
                if (!connectedNow || m_hopGeoGeneration != m_routeGeneration)
                    return;

                if (m_hopGeoIndex >= 0 && m_hopGeoIndex < m_hopDisplays.size()) {
                    HopDisplay &hop = m_hopDisplays[m_hopGeoIndex];
                    if (info.ok) {
                        hop.geoOk = true;
                        hop.lon = info.lon;
                        hop.lat = info.lat;
                        QString location = joinNonEmpty({info.city, info.region, info.country});
                        if (location.isEmpty())
                            location = info.countryCode.isEmpty() ? QStringLiteral("未知")
                                                                  : info.countryCode;
                        hop.location = location;
                    } else {
                        hop.geoOk = false;
                        hop.location = QStringLiteral("未知");
                    }
                }
                ++m_hopGeoIndex;
                resolveNextHopGeo();
            });

    m_sheet->setSnap(BottomSheet::Snap::Collapsed, /*animate=*/false);

    m_pageStack->addWidget(wrapFullPage(buildProfilesPage()));

    m_routingPage = new RoutingPage;
    m_pageStack->addWidget(wrapFullPage(m_routingPage));
    connect(m_routingPage, &RoutingPage::geoUpdateRequested, this, &MainWindow::startGeoUpdate);
    connect(this, &MainWindow::geoUpdateProgress, m_routingPage,
            &RoutingPage::setGeoUpdateProgress);
    connect(this, &MainWindow::geoUpdateFinished, m_routingPage,
            &RoutingPage::setGeoUpdateFinished);
    connect(m_routingPage, &RoutingPage::logMessage, this, &MainWindow::appendLog);
    connect(m_routingPage, &RoutingPage::applyRequested, this,
            [this](int mode, bool adBlock, int dnsStrategy) {
                Settings &s = Settings::instance();
                const auto previous = s;
                s.setRoutingMode(qBound(0, mode, 3));
                s.setAdBlockEnabled(adBlock);
                s.setDnsStrategy(qBound(0, dnsStrategy, 2));
                if (!s.save()) {
                    showSnack(s.lastError(), 6000);
                    s = previous;
                    return;
                }
                appendLog(QStringLiteral("Routing settings saved: %1, ad blocking %2, DNS %3")
                              .arg(mode == 1 ? QStringLiteral("global proxy")
                                             : mode == 2 ? QStringLiteral("global direct")
                                                         : mode == 3 ? QStringLiteral("custom only")
                                                                     : QStringLiteral("rule-based"),
                                   adBlock ? QStringLiteral("on") : QStringLiteral("off"),
                                   dnsStrategy == 0 ? QStringLiteral("AsIs")
                                                    : dnsStrategy == 2
                                                          ? QStringLiteral("IPOnDemand")
                                                          : QStringLiteral("IPIfNonMatch")));
                syncRoutingMode();
                const bool connected = m_conn
                                       && m_conn->state() == ConnectionController::State::Connected;
                showSnack(connected ? QStringLiteral("规则已保存，重连后生效")
                                    : QStringLiteral("规则已保存"),
                          4000);
            });
    m_pageStack->addWidget(wrapFullPage(buildLogPage()));

    m_settingsPage = new SettingsPage;
    m_pageStack->addWidget(wrapFullPage(m_settingsPage));
    connect(m_settingsPage, &SettingsPage::mapOpacityChanged, this, &MainWindow::setMapOpacity);
    connect(m_settingsPage, &SettingsPage::uiOpacityChanged, this, &MainWindow::setUiOpacity);
    connect(m_settingsPage, &SettingsPage::themeModeChanged, this, &MainWindow::setThemeMode);
    connect(m_settingsPage, &SettingsPage::accentColorChanged, this, &MainWindow::setAccentColor);
    connect(m_settingsPage, &SettingsPage::wallpaperPicked, this, &MainWindow::setWallpaper);
    connect(m_settingsPage, &SettingsPage::wallpaperCleared, this, [this] { setWallpaper(QString()); });
    connect(m_settingsPage, &SettingsPage::corePathChanged, this, [this](const QString &p) {
        m_corePath = p;
        Settings &s = Settings::instance();
        s.setCorePath(p);
        s.save();
        appendLog(QStringLiteral("Core path: %1").arg(p));
        updateSheetRuntime();
    });

    connect(m_settingsPage, &SettingsPage::socksPortChanged, this, [this](int port) {
        Settings &s = Settings::instance();
        const int previousCapturePort = s.capturePort();
        s.setSocksPort(port);
        s.save();
        updateSheetRuntime();
        appendLog(QStringLiteral("SOCKS port: %1").arg(port));
        if (previousCapturePort != 0 && s.capturePort() == 0) {
            appendLog(QStringLiteral("Transparent capture port conflicted with the new SOCKS port; reverted to automatic"));
            showSnack(QStringLiteral("透明代理端口冲突，已自动改为「自动」"), 6000);
            if (m_settingsPage)
                m_settingsPage->reload();
        }
    });
    connect(m_settingsPage, &SettingsPage::httpPortChanged, this, [this](int port) {
        Settings &s = Settings::instance();
        const int previousCapturePort = s.capturePort();
        s.setHttpPort(port);
        s.save();
        updateSheetRuntime();
        appendLog(QStringLiteral("HTTP port: %1").arg(port));
        if (previousCapturePort != 0 && s.capturePort() == 0) {
            appendLog(QStringLiteral("Transparent capture port conflicted with the new HTTP port; reverted to automatic"));
            showSnack(QStringLiteral("透明代理端口冲突，已自动改为「自动」"), 6000);
            if (m_settingsPage)
                m_settingsPage->reload();
        }
    });
    connect(m_settingsPage, &SettingsPage::geoModeChanged, this, [this](int mode) {
        Settings &s = Settings::instance();
        s.setGeoMode(mode == 1 ? Settings::GeoMode::Online : Settings::GeoMode::Offline);
        s.setGeoQueryConsented(s.geoMode() == Settings::GeoMode::Online);
        s.save();
        appendLog(QStringLiteral("Geolocation mode: %1 (takes effect on the next connection)")
                      .arg(s.geoMode() == Settings::GeoMode::Online
                               ? QStringLiteral("online API (sends the node address to a third party)")
                               : QStringLiteral("offline GeoIP database")));
        requestLocalOrigin();
    });
    connect(m_settingsPage, &SettingsPage::geoUpdateRequested, this, &MainWindow::startGeoUpdate);

    connect(m_settingsPage, &SettingsPage::routingModeChanged, this,
            &MainWindow::applyRoutingMode);
    connect(m_settingsPage, &SettingsPage::allowLanChanged, this, [this](bool enabled) {
        Settings &s = Settings::instance();
        s.setAllowLan(enabled);
        s.save();
        appendLog(QStringLiteral("Allow LAN connections: %1 (takes effect on the next connection)")
                      .arg(enabled ? QStringLiteral("on") : QStringLiteral("off")));
    });
    connect(m_settingsPage, &SettingsPage::muxChanged, this, [this](bool enabled) {
        Settings &s = Settings::instance();
        s.setMuxEnabled(enabled);
        s.save();
        appendLog(QStringLiteral("Mux multiplexing: %1 (takes effect on the next connection)")
                      .arg(enabled ? QStringLiteral("on") : QStringLiteral("off")));
    });
    connect(m_settingsPage, &SettingsPage::allowInsecureChanged, this, [this](bool enabled) {
        Settings &s = Settings::instance();
        s.setAllowInsecure(enabled);
        s.save();
        if (enabled) {
            appendLog(QStringLiteral(
                "[warn] Xray 26.x removed allowInsecure; this switch is ignored and "
                "will be reported as a warning when connecting"));
            showSnack(QStringLiteral("当前内核不支持 allowInsecure，该开关不会生效"), 7000);
        } else {
            appendLog(QStringLiteral("Disabled allowInsecure TLS"));
        }
    });
    connect(m_settingsPage, &SettingsPage::captureModeChanged, this, [this](int mode) {
        // The settings page only persists the value; capture starts on the next
        // connection (section 8.1 rule 4). Sync tray/overview state and enforce
        // system-proxy exclusivity here (section 1.7).
        Settings &s = Settings::instance();
        const int target = qBound(0, mode, Settings::kCaptureModeCount - 1);
        s.setCaptureMode(target);
        s.save();
        if (isPrivilegedCaptureMode(target) && m_systemProxy && m_systemProxy->active()) {
            appendLog(QStringLiteral("Switched to a privileged capture mode; restoring system proxy first to avoid stacking"));
            if (!disableSystemProxy(true)) {
                // Exclusivity failure must revert the selection to avoid
                // stacking the system proxy and transparent capture.
                s.setCaptureMode(Settings::kCaptureModeLocalOnly);
                s.save();
                appendLog(QStringLiteral(
                    "System proxy restore failed; capture mode reverted to LocalOnly"));
                showSnack(QStringLiteral("系统代理恢复失败，已回退到仅本地端口"), 7000);
                if (m_settingsPage)
                    m_settingsPage->reload();
                rebuildTrayMenus();
                refreshCaptureStatusUi();
                return;
            }
        }
        appendLog(QStringLiteral("Capture mode: %1 (takes effect on the next connection)")
                      .arg(captureModeLogText(target)));
        rebuildTrayMenus();
        refreshCaptureStatusUi();
    });
    connect(m_settingsPage, &SettingsPage::capturePortChanged, this, [this](int port) {
        Settings &s = Settings::instance();
        s.setCapturePort(port);
        s.save();
        appendLog(port == 0
                      ? QStringLiteral("Transparent capture port: automatic (default %1)").arg(s.effectiveCapturePort())
                      : QStringLiteral("Transparent capture port: %1 (takes effect on the next connection)").arg(port));
    });
    connect(m_settingsPage, &SettingsPage::redirectRejectAllUdpChanged, this,
            [this](bool enabled) {
                Settings &s = Settings::instance();
                s.setRedirectRejectAllUdp(enabled);
                s.save();
                appendLog(QStringLiteral("REDIRECT reject all IPv4 UDP: %1")
                              .arg(enabled ? QStringLiteral("on") : QStringLiteral("off")));
            });
    connect(m_settingsPage, &SettingsPage::systemProxyAutoChanged, this, [this](bool enabled) {
        // Compatibility mirror: semantics converge on captureMode()==1 and
        // must not overwrite transparent modes.
        Settings &s = Settings::instance();
        const int mode = s.captureMode();
        if (mode == Settings::kCaptureModeTun || mode == Settings::kCaptureModeTproxy
            || mode == Settings::kCaptureModeRedirect) {
            return;
        }
        s.setSystemProxyAuto(enabled);
        s.save();
        appendLog(QStringLiteral("Enable system proxy on connect: %1")
                      .arg(enabled ? QStringLiteral("on") : QStringLiteral("off")));
    });
    connect(m_settingsPage, &SettingsPage::startMinimizedChanged, this, [](bool enabled) {
        Settings &s = Settings::instance();
        s.setStartMinimized(enabled);
        s.save();
    });
    connect(m_settingsPage, &SettingsPage::realDelayConcurrencyChanged, this, [](int value) {
        Settings &s = Settings::instance();
        s.setRealDelayConcurrency(value);
        s.save();
    });
    connect(m_settingsPage, &SettingsPage::exitIpLookupChanged, this, [](bool enabled) {
        Settings &s = Settings::instance();
        s.setExitIpLookup(enabled);
        s.save();
    });
    connect(m_settingsPage, &SettingsPage::backupExportRequested, this,
            &MainWindow::exportBackup);
    connect(m_settingsPage, &SettingsPage::backupImportRequested, this,
            &MainWindow::importBackup);
    connect(m_settingsPage, &SettingsPage::systemProxyBypassChanged, this, [this](const QString &bypass) {
        Settings &s = Settings::instance();
        s.setSystemProxyBypass(bypass);
        s.save();
        appendLog(QStringLiteral("System proxy bypass list: %1").arg(bypass));
        if (m_systemProxy && m_systemProxy->active())
            enableSystemProxy();
    });
    connect(m_settingsPage, &SettingsPage::systemProxyToggled, this, [this](bool enabled) {
        if (enabled)
            enableSystemProxy();
        else
            disableSystemProxy();
    });
    connect(m_settingsPage, &SettingsPage::closeToTrayChanged, this, [this](bool enabled) {
        Settings &s = Settings::instance();
        s.setCloseToTray(enabled);
        s.save();
        appendLog(QStringLiteral("Minimize to tray on close: %1")
                      .arg(enabled ? QStringLiteral("on") : QStringLiteral("off")));
    });
    connect(m_settingsPage, &SettingsPage::autoConnectLastChanged, this, [this](bool enabled) {
        Settings &s = Settings::instance();
        s.setAutoConnectLast(enabled);
        s.save();
        appendLog(QStringLiteral("Auto-connect the last profile on startup: %1")
                      .arg(enabled ? QStringLiteral("on") : QStringLiteral("off")));
    });
    connect(m_settingsPage, &SettingsPage::autostartChanged, this, [this](bool enabled) {
        Settings &s = Settings::instance();
        s.setAutostartEnabled(enabled);
        s.save();
        QString error;
        const QString exec = QFileInfo(QCoreApplication::applicationFilePath()).absoluteFilePath();
        if (!Autostart::setEnabled(enabled, exec, &error)) {
            appendLog(QStringLiteral("Failed to update autostart setting: %1").arg(error));
            showSnack(QStringLiteral("开机自启设置失败"), 6000);
            if (m_settingsPage)
                m_settingsPage->reload();
            return;
        }
        appendLog(QStringLiteral("Autostart: %1").arg(enabled ? QStringLiteral("enabled")
                                                               : QStringLiteral("disabled")));
    });
    connect(m_settingsPage, &SettingsPage::dnsEnabledChanged, this, [this](bool enabled) {
        Settings &s = Settings::instance();
        s.setDnsEnabled(enabled);
        s.save();
        appendLog(QStringLiteral("Secure DNS: %1 (takes effect on the next connection)")
                      .arg(enabled ? QStringLiteral("on") : QStringLiteral("off")));
    });
    connect(m_settingsPage, &SettingsPage::dnsRemoteChanged, this, [](const QString &server) {
        if (server.isEmpty())
            return;
        Settings &s = Settings::instance();
        s.setDnsRemote(server);
        s.save();
    });
    connect(m_settingsPage, &SettingsPage::dnsDirectChanged, this, [](const QString &server) {
        if (server.isEmpty())
            return;
        Settings &s = Settings::instance();
        s.setDnsDirect(server);
        s.save();
    });
    connect(m_settingsPage, &SettingsPage::subscriptionFetchModeChanged, this,
            [](int mode) {
                Settings &s = Settings::instance();
                s.setSubscriptionFetchMode(qBound(0, mode, 2));
                s.save();
            });
    connect(m_settingsPage, &SettingsPage::realDelayTimeoutChanged, this, [](int ms) {
        Settings &s = Settings::instance();
        s.setRealDelayTimeoutMs(ms);
        s.save();
    });
    connect(m_settingsPage, &SettingsPage::realDelayUrlChanged, this, [this](const QString &url) {
        const QUrl parsed(url);
        if (url.isEmpty()
            || (!parsed.isValid()
                || (parsed.scheme() != QLatin1String("http")
                    && parsed.scheme() != QLatin1String("https")))) {
            showSnack(QStringLiteral("测速 URL 必须是 http/https 地址"), 5000);
            if (m_settingsPage)
                m_settingsPage->reload();
            return;
        }
        Settings &s = Settings::instance();
        s.setRealDelayUrl(url);
        s.save();
        appendLog(QStringLiteral("Real-delay test URL: %1").arg(url));
    });
    connect(m_settingsPage, &SettingsPage::coreUpdateRequested, this, &MainWindow::checkCoreUpdate);
    connect(m_settingsPage, &SettingsPage::configPreviewRequested, this,
            &MainWindow::showConfigPreview);

    m_sheet->setContentIndex(0);

    connect(m_sheet, &BottomSheet::ipBarLatencyTestRequested, this, [this] {
        const Profile *target = connectionProfile();
        if (target == nullptr)
            target = currentProfile();
        if (target == nullptr) {
            showSnack(QStringLiteral("未选择节点"), 3000);
            return;
        }
        enqueueLatency(LatencyMode::Tcp, {target->id});
    });
    connect(m_sheet, &BottomSheet::switchNodeRequested, this, [this] {
        showPage(1);
    });
    connect(m_sheet, &BottomSheet::routingModeChangeRequested, this,
            &MainWindow::applyRoutingMode);
    connect(m_sheet, &BottomSheet::exitIpRefreshRequested, this,
            &MainWindow::reprobeExitIp);
    connect(m_sheet, &BottomSheet::configPreviewRequested, this,
            &MainWindow::showConfigPreview);
    connect(m_sheet, &BottomSheet::copied, this, [this](const QString &label) {
        showSnack(QStringLiteral("已复制%1").arg(label), 2500);
    });

    if (QWidget *actionHost = m_sheet->actionHost()) {
        m_startButton->setParent(actionHost);
        if (auto *actionLayout = qobject_cast<QHBoxLayout *>(actionHost->layout()))
            actionLayout->insertWidget(0, m_startButton, 0, Qt::AlignVCenter);
    }

    connect(m_sheet, &BottomSheet::snapChanged, this, [this](BottomSheet::Snap snap) {
        if (snap == BottomSheet::Snap::Collapsed)
            m_sheet->setFocus(Qt::OtherFocusReason);
    });

    showSnack(QStringLiteral("就绪"));
}

QWidget *MainWindow::buildSidebar()
{
    static_assert(std::size(kNavItems) == static_cast<std::size_t>(kSettingsPageIndex) + 1,
                  "kNavItems must match the page stack one-to-one (0 map / 1 profiles / 2 logs / 3 settings)");

    auto *sidebar = new M3::Sidebar(m_host);
    sidebar->setObjectName(QStringLiteral("navList"));
    m_nav = sidebar;
    m_sidebar = sidebar;

    for (const NavItem &item : kNavItems) {
        m_nav->addItem(QString::fromLatin1(item.icon), QString::fromUtf8(item.title));
    }
    m_nav->setCurrentIndex(0);
    m_statusDot = m_nav->statusDot();
    connect(m_nav, &M3::Sidebar::currentChanged, this, &MainWindow::onNavChanged);
    connect(m_nav, &M3::Sidebar::statusClicked, this, [this] {
        if (m_conn && m_conn->state() == ConnectionController::State::Connected)
            onStopClicked();
        else
            onStartClicked();
    });

    auto *settingsShortcut = new QShortcut(QKeySequence(QStringLiteral("Ctrl+,")), this);
    settingsShortcut->setContext(Qt::WindowShortcut);
    connect(settingsShortcut, &QShortcut::activated, this, &MainWindow::onOpenSettings);

    return sidebar;
}

void MainWindow::syncSidebarGeometry()
{
    if (!m_host || !m_sidebar)
        return;

    const int hostW = m_host->width();
    const int hostH = m_host->height();
    const int sidebarW = qBound(40, kSidebarWidth, qMax(40, hostW / 4));
    const int top = kSidebarMarginVertical;
    const int sidebarH = qMax(0, hostH - 2 * kSidebarMarginVertical);
    m_sidebar->setGeometry(kSidebarMarginLeft, top, sidebarW, sidebarH);
    m_sidebar->raise();

    m_sidebar->clearMask();

    if (m_pane)
        m_pane->setOverlayLeftInset(kSidebarMarginLeft + sidebarW + kSidebarGap);
}

bool MainWindow::eventFilter(QObject *watched, QEvent *event)
{
    if (watched == m_host && (event->type() == QEvent::Resize || event->type() == QEvent::Show)) {
        syncSidebarGeometry();

        if (!m_sidebarBackdropSynced) {
            m_sidebarBackdropSynced = true;
            QMetaObject::invokeMethod(this, [this] { applyUiOpacity(); }, Qt::QueuedConnection);
        }
    }
    return QMainWindow::eventFilter(watched, event);
}

void MainWindow::buildDockControls()
{
    if (!m_sheet)
        return;

    QWidget *statusHost = m_sheet->statusHost();
    if (!statusHost)
        statusHost = m_sheet;
    m_statusPill = new M3::StatusPill(statusHost);
    m_statusPill->setObjectName(QStringLiteral("sheetStatusPill"));
    m_statusText = m_statusPill->label();
    if (auto *statusLayout = qobject_cast<QHBoxLayout *>(statusHost->layout())) {
        statusLayout->setContentsMargins(0, 0, 0, 0);
        statusLayout->addWidget(m_statusPill, 0, Qt::AlignVCenter);
    }

    QWidget *runtimeHost = m_sheet->runtimeHost();
    if (!runtimeHost)
        runtimeHost = m_sheet;
    auto *runtimeLayout = qobject_cast<QHBoxLayout *>(runtimeHost->layout());
    if (runtimeLayout)
        runtimeLayout->setSpacing(10);

    m_sessionDurationLabel = new M3::ElidedLabel(QStringLiteral("00:00:00"), runtimeHost);
    m_sessionDurationLabel->setObjectName(QStringLiteral("sessionDuration"));
    m_sessionDurationLabel->setFont(monoDataFont(11));
    m_sessionDurationLabel->setAlignment(Qt::AlignLeft | Qt::AlignVCenter);
    m_sessionDurationLabel->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Preferred);
    m_sessionDurationLabel->setToolTip(QStringLiteral("本次连接时长"));

    m_sessionTrafficLabel = new M3::ElidedLabel(QStringLiteral("累计 —"), runtimeHost);
    m_sessionTrafficLabel->setObjectName(QStringLiteral("sessionTraffic"));
    m_sessionTrafficLabel->setFont(monoDataFont(11));
    m_sessionTrafficLabel->setAlignment(Qt::AlignLeft | Qt::AlignVCenter);
    m_sessionTrafficLabel->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Preferred);
    m_sessionTrafficLabel->setToolTip(QStringLiteral("累计 —"));

    if (runtimeLayout) {
        runtimeLayout->addWidget(m_sessionDurationLabel, 0, Qt::AlignVCenter);
        runtimeLayout->addWidget(m_sessionTrafficLabel, 0, Qt::AlignVCenter);
        runtimeLayout->addStretch(1);
    }

    m_captureModeButton = m_sheet->captureModeButton();
    connect(m_sheet, &BottomSheet::captureModeMenuRequested, this,
            &MainWindow::popupDockCaptureMenu);

    refreshSystemProxyUi();
}

QWidget *MainWindow::buildQuickSwitchPage()
{
    auto *page = new QWidget;
    auto *layout = new QVBoxLayout(page);
    layout->setContentsMargins(0, 4, 0, 0);
    layout->setSpacing(10);

    auto *head = new QHBoxLayout;
    head->setSpacing(8);
    auto *title = new QLabel(QStringLiteral("节点快捷切换"), page);
    title->setObjectName(QStringLiteral("quickSwitchTitle"));
    head->addWidget(title);
    head->addStretch(1);

    auto *backButton = new M3::PillButton(QString(), page);
    backButton->setObjectName(QStringLiteral("quickSwitchBack"));
    backButton->setButtonSize(M3::ButtonSize::Medium);
    backButton->setVariant(M3::ButtonVariant::Text);
    backButton->setIconOnly(true);
    backButton->setLeadingIcon(QStringLiteral(":/icons/arrow-back.svg"), 20);
    backButton->setToolTip(QStringLiteral("返回概览"));
    connect(backButton, &QPushButton::clicked, this, [this] {
        if (m_sheet)
            m_sheet->setContentIndex(0);
    });
    head->addWidget(backButton);
    layout->addLayout(head);

    auto *searchRow = new QHBoxLayout;
    searchRow->setSpacing(8);
    auto *quickSearch = new M3::SearchField(page);
    quickSearch->setEditObjectName(QStringLiteral("quickSwitchSearch"));
    quickSearch->setPlaceholderText(QStringLiteral("搜索节点 / 服务器…"));
    m_quickSwitchSearch = quickSearch->lineEdit();
    connect(quickSearch, &M3::SearchField::textChanged, this,
            [this](const QString &) { rebuildQuickSwitchList(); });
    searchRow->addWidget(quickSearch, 1);

    m_quickSwitchCount = new QLabel(page);
    m_quickSwitchCount->setObjectName(QStringLiteral("quickSwitchCount"));
    m_quickSwitchCount->setMinimumWidth(52);
    m_quickSwitchCount->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
    searchRow->addWidget(m_quickSwitchCount);
    layout->addLayout(searchRow);

    m_quickSwitchList = new QListWidget(page);
    m_quickSwitchList->setObjectName(QStringLiteral("quickSwitchList"));
    m_quickSwitchList->setFrameShape(QFrame::NoFrame);
    m_quickSwitchList->setSelectionMode(QAbstractItemView::SingleSelection);
    m_quickSwitchList->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_quickSwitchList->setMinimumHeight(150);
    m_quickSwitchList->setItemDelegate(new M3::ListCardDelegate(m_quickSwitchList));
    const auto quickSwitch = [this](QListWidgetItem *item) {
        if (!item || !(item->flags() & Qt::ItemIsEnabled))
            return;
        const QString id = item->data(Qt::UserRole).toString();
        if (id.isEmpty() || !m_store || !m_store->find(id))
            return;
        m_profilesPage->selectProfile(id);
        onProfileSelected(id);
        using State = ConnectionController::State;
        if (m_conn && (m_conn->state() == State::Connected
                       || m_conn->state() == State::Connecting
                       || !m_pendingSwitchProfileId.isEmpty()))
            requestConnection(id);
        else
            ++m_connectionRequest;
    };
    connect(m_quickSwitchList, &QListWidget::itemClicked, this, quickSwitch);
    connect(m_quickSwitchList, &QListWidget::itemActivated, this, quickSwitch);
    layout->addWidget(m_quickSwitchList, 1);

    m_quickSwitchEmpty = new QLabel(
        QStringLiteral("还没有节点。\n先到「节点」页导入订阅或新增一条分享链接。"), page);
    m_quickSwitchEmpty->setObjectName(QStringLiteral("quickSwitchEmpty"));
    m_quickSwitchEmpty->setAlignment(Qt::AlignCenter);
    m_quickSwitchEmpty->setWordWrap(true);
    layout->addWidget(m_quickSwitchEmpty, 1);

    return page;
}

void MainWindow::rebuildQuickSwitchList()
{
    if (!m_quickSwitchList || !m_store)
        return;

    const QString needle = m_quickSwitchSearch ? m_quickSwitchSearch->text().trimmed() : QString();
    const QVector<Profile> profiles = m_store->profiles();
    int shown = 0;

    {
        const QSignalBlocker blocker(m_quickSwitchList);
        m_quickSwitchList->clear();

        for (const Profile &p : profiles) {
            if (!needle.isEmpty()
                && !p.name.contains(needle, Qt::CaseInsensitive)
                && !p.server.contains(needle, Qt::CaseInsensitive)) {
                continue;
            }

            auto *item = new QListWidgetItem(
                QStringLiteral("%1    ·    %2").arg(p.name, protocolDisplayName(p.protocol)),
                m_quickSwitchList);
            item->setData(Qt::UserRole, p.id);
            item->setToolTip(QStringLiteral("%1:%2").arg(p.server).arg(p.port));
            if (!isKernelSupported(p.protocol)) {
                item->setFlags(item->flags() & ~Qt::ItemIsEnabled);
                item->setToolTip(QStringLiteral("%1（内核不支持该协议）")
                                     .arg(QStringLiteral("%1:%2").arg(p.server).arg(p.port)));
            }
            ++shown;
        }

        m_quickSwitchList->setVisible(shown > 0);
        m_quickSwitchEmpty->setVisible(shown == 0);
    }

    if (m_quickSwitchCount) {
        m_quickSwitchCount->setText(needle.isEmpty()
                                        ? QStringLiteral("%1 个").arg(shown)
                                        : QStringLiteral("%1/%2").arg(shown).arg(profiles.size()));
    }

    syncQuickSwitchSelection();
}

void MainWindow::syncQuickSwitchSelection()
{
    if (!m_quickSwitchList)
        return;

    const QSignalBlocker blocker(m_quickSwitchList);
    for (int i = 0; i < m_quickSwitchList->count(); ++i) {
        QListWidgetItem *item = m_quickSwitchList->item(i);
        const bool current = item->data(Qt::UserRole).toString() == m_selectedProfileId;
        QFont font = item->font();
        if (font.bold() != current) {
            font.setBold(current);
            item->setFont(font);
        }
        if (current)
            m_quickSwitchList->setCurrentItem(item);
    }
}

void MainWindow::showQuickSwitch()
{
    if (!m_sheet)
        return;

    rebuildQuickSwitchList();
    m_sheet->setContentIndex(1);
    if (m_sheet->snap() == BottomSheet::Snap::Collapsed)
        m_sheet->setSnap(BottomSheet::Snap::Half, true);

    if (m_quickSwitchSearch) {
        m_quickSwitchSearch->setFocus(Qt::OtherFocusReason);
        m_quickSwitchSearch->selectAll();
    }
}

QWidget *MainWindow::wrapFullPage(QWidget *content)
{
    auto *outer = new QWidget;
    outer->setObjectName(QStringLiteral("pageSurface"));
    outer->setAutoFillBackground(true);
    m_pageSurfaces.append(outer);

    auto *outerLayout = new QVBoxLayout(outer);
    outerLayout->setContentsMargins(kSidebarMarginLeft + kSidebarWidth + kSidebarGap
                                        + kPageMarginLeft,
                                    kPageMarginTop,
                                    kPageMarginRight,
                                    kPageMarginBottom);
    outerLayout->setSpacing(0);

    outerLayout->addWidget(content, 1);
    return outer;
}

QWidget *MainWindow::buildProfilesPage()
{
    m_profilesPage = new ProfilesPage;

    connect(m_profilesPage, &ProfilesPage::profileSelectionChanged,
            this, &MainWindow::onProfileSelected);
    connect(m_profilesPage, &ProfilesPage::importRequested,
            this, &MainWindow::onImportSubscriptionClicked);
    connect(m_profilesPage, &ProfilesPage::refreshSubscriptionRequested,
            this, &MainWindow::refreshSubscriptionById);
    connect(m_profilesPage, &ProfilesPage::updateAllSubscriptionsRequested,
            this, &MainWindow::refreshAllSubscriptions);
    connect(m_profilesPage, &ProfilesPage::logMessage, this, &MainWindow::appendLog);
    connect(m_profilesPage, &ProfilesPage::statusMessage, this,
            [this](const QString &text, int timeoutMs) {
                showSnack(text, timeoutMs);
            });
    connect(m_profilesPage, &ProfilesPage::latencyTestRequested, this,
            [this](const QStringList &ids) { enqueueLatency(LatencyMode::Tcp, ids); });
    connect(m_profilesPage, &ProfilesPage::realLatencyTestRequested, this,
            [this](const QStringList &ids) { enqueueLatency(LatencyMode::Proxy, ids); });
    connect(m_profilesPage, &ProfilesPage::realLatencyCancelRequested, this,
            [this] { stopLatency(LatencyMode::Proxy); });
    connect(m_profilesPage, &ProfilesPage::latencyCancelRequested, this,
            [this] { stopLatency(LatencyMode::Tcp); });
    connect(m_profilesPage, &ProfilesPage::subscriptionManageRequested, this, [this] {
        auto *dialog = new SubscriptionDialog(m_store, this);
        connect(dialog, &SubscriptionDialog::fetchRequested, this,
                [this](const QString &url, const QString &id) {
                    startSubscriptionFetchForTarget(url, id);
                });
        connect(dialog, &SubscriptionDialog::updateRequested, this,
                &MainWindow::refreshSubscriptionById);
        dialog->open();
        connect(dialog, &QDialog::finished, dialog, &QObject::deleteLater);
    });
    connect(m_profilesPage, &ProfilesPage::connectRequested, this,
            [this](const QString &profileId) { requestConnection(profileId); });

    m_profilesPage->setConnectedProfileIdProvider([this]() -> QString {
        if (!m_conn)
            return QString();
        const auto state = m_conn->state();
        if (state != ConnectionController::State::Connected
            && state != ConnectionController::State::Connecting) {
            return QString();
        }
        return m_conn->activeProfileId();
    });
    connect(m_profilesPage, &ProfilesPage::disconnectRequested, this,
            [this](const QString &reason) {
                appendLog(QStringLiteral("Disconnect requested by the Profiles page"));
                showSnack(reason, 6000);
                onStopClicked();
            });

    return m_profilesPage;
}

MainWindow::LatencyBatch &MainWindow::latencyBatch(LatencyMode mode)
{
    return mode == LatencyMode::Proxy ? m_proxyBatch : m_tcpBatch;
}

void MainWindow::updateLatencyProgress(LatencyMode mode, int done, int total)
{
    if (mode == LatencyMode::Proxy)
        m_profilesPage->setRealLatencyProgress(done, total);
    else
        m_profilesPage->setLatencyProgress(done, total);
}

void MainWindow::stopLatency(LatencyMode mode)
{
    auto &batch = latencyBatch(mode);
    if (!batch.run)
        return;
    const auto stopped = std::exchange(batch, LatencyBatch{});
    for (const auto &probe : stopped.active) {
        if (!probe)
            continue;
        probe->disconnect(this);
        if (auto *tcp = qobject_cast<LatencyProbe *>(probe.data()))
            tcp->cancel();
        else if (auto *proxy = qobject_cast<RealDelayProbe *>(probe.data()))
            proxy->abort();
        probe->deleteLater();
    }
    for (auto it = m_latestLatency.begin(); it != m_latestLatency.end();) {
        if (it.value() == stopped.run) {
            m_profilesPage->setLatencyPending(it.key(), false);
            it = m_latestLatency.erase(it);
        } else {
            ++it;
        }
    }
    updateLatencyProgress(mode, 0, 0);
    if (stopped.dirty && !m_store->save()) {
        appendLog(QStringLiteral("Failed to persist latency test results"));
        showSnack(m_store->lastSaveError(), 6000);
    }
}

void MainWindow::enqueueLatency(LatencyMode mode, const QStringList &ids)
{
    if (!m_store || !m_profilesPage || ids.isEmpty())
        return;
    stopLatency(mode);
    auto &batch = latencyBatch(mode);
    if (mode == LatencyMode::Proxy) {
        QString core = m_corePath.trimmed();
        if (core.isEmpty() || !QFileInfo(core).isExecutable()) {
            core = CoreLocator::locate(Settings::instance().corePath(),
                                       QSettings().value(QStringLiteral("core/path")).toString()).path;
        }
        if (core.isEmpty() || !QFileInfo(core).isExecutable()) {
            showSnack(QStringLiteral("未检测到内核，无法进行真代理测速"), 6000);
            appendLog(QStringLiteral("Real proxy latency tests require an executable Xray core"));
            return;
        }
        batch.core = core;
    }

    batch.run = ++m_latencySequence;
    for (const QString &id : ids) {
        const Profile *profile = m_store->find(id);
        if (!profile || m_latestLatency.value(id) == batch.run
            || (mode == LatencyMode::Proxy && !isKernelSupported(profile->protocol)))
            continue;
        batch.queue.append(*profile);
        m_latestLatency.insert(id, batch.run);
        m_profilesPage->setLatencyPending(id, true);
    }
    batch.total = batch.queue.size();
    advanceLatency(mode);
}

void MainWindow::advanceLatency(LatencyMode mode)
{
    auto &batch = latencyBatch(mode);
    const quint64 run = batch.run;
    if (!run)
        return;
    const bool real = mode == LatencyMode::Proxy;
    const int concurrency = real ? qBound(1, Settings::instance().realDelayConcurrency(), 16) : 4;
    // Bound work per event even if many profiles fail validation synchronously.
    int remaining = concurrency - batch.active.size();
    while (batch.run == run && remaining-- > 0 && !batch.queue.isEmpty()) {
        const Profile target = batch.queue.takeFirst();
        const Profile *current = m_store->find(target.id);
        if (!current || m_latestLatency.value(target.id) != run
            || ProfileStore::dedupKey(*current) != ProfileStore::dedupKey(target)) {
            if (m_latestLatency.value(target.id) == run) {
                m_latestLatency.remove(target.id);
                m_profilesPage->setLatencyPending(target.id, false);
            }
            continue;
        }

        auto finish = [this, target, mode, run](QObject *probe, int ms, ProbeFailure failure,
                                              const QString &detail) {
            auto &currentBatch = latencyBatch(mode);
            if (currentBatch.run != run || !currentBatch.active.removeOne(probe))
                return;
            probe->deleteLater();
            // TCP and proxy tests can overlap. The newest request owns each badge.
            if (m_latestLatency.value(target.id) == run) {
                m_latestLatency.remove(target.id);
                if (m_store->updateLatency(target, ms)) {
                    currentBatch.dirty = true;
                    m_profilesPage->setLatencyResult(target.id, ms, failure, detail);
                } else {
                    m_profilesPage->setLatencyPending(target.id, false);
                }
            }
            continueLatency(mode, run);
        };
        if (real) {
            auto *probe = new RealDelayProbe(this);
            batch.active.append(probe);
            connect(probe, &RealDelayProbe::finished, this,
                    [finish, probe](int ms) { finish(probe, ms, ProbeFailure::None, {}); });
            connect(probe, &RealDelayProbe::failed, this,
                    [finish, probe](const QString &detail) {
                        finish(probe, -1, probe->lastFailure(), detail);
                    });
            probe->probe(batch.core, target, Settings::instance().realDelayUrl(),
                         Settings::instance().realDelayTimeoutMs());
        } else {
            auto *probe = new LatencyProbe(this);
            batch.active.append(probe);
            connect(probe, &LatencyProbe::finished, this,
                    [finish, probe](int ms) { finish(probe, ms, ProbeFailure::None, {}); });
            connect(probe, &LatencyProbe::failed, this,
                    [finish, probe](const QString &detail) {
                        finish(probe, -1, probe->lastFailure(), detail);
                    });
            probe->probe(target.server, target.port);
        }
    }
    // A synchronous validation failure can finish or replace the whole run.
    if (batch.run != run)
        return;
    if (batch.active.isEmpty())
        continueLatency(mode, run);
    if (batch.run == run)
        updateLatencyProgress(mode, batch.total - batch.queue.size() - batch.active.size(), batch.total);
}

void MainWindow::continueLatency(LatencyMode mode, quint64 run)
{
    auto &batch = latencyBatch(mode);
    if (batch.run != run)
        return;
    if (batch.queue.isEmpty() && batch.active.isEmpty()) {
        // Commit before the last probe can be retired, even if a refill is queued.
        const bool real = mode == LatencyMode::Proxy;
        const int total = batch.total;
        stopLatency(mode);
        if (!batch.run && total > 0 && m_store->lastSaveError().isEmpty()) {
            appendLog(real ? QStringLiteral("Real proxy latency tests completed")
                           : QStringLiteral("Node latency tests completed"));
            showSnack(real ? QStringLiteral("真代理测速完成") : QStringLiteral("节点测速完成"), 4000);
        }
        return;
    }
    if (batch.advancePending)
        return;
    batch.advancePending = true;
    QTimer::singleShot(0, this, [this, mode, run] {
        auto &current = latencyBatch(mode);
        if (current.run != run)
            return;
        current.advancePending = false;
        advanceLatency(mode);
    });
}

QWidget *MainWindow::buildLogPage()
{
    auto *page = new M3::Page(QStringLiteral(":/icons/log.svg"), QStringLiteral("日志"),
                              QStringLiteral("内核输出与连接事件，按时间顺序追加。"));
    m_logPage = page;
    auto *pageBody = page->bodyLayout();
    auto *contentHost = new QWidget(page);
    auto *hostLayout = new QHBoxLayout(contentHost);
    hostLayout->setContentsMargins(0, 0, 0, 0);
    hostLayout->setSpacing(0);
    hostLayout->addStretch(1);
    auto *contentColumn = new QWidget(contentHost);
    contentColumn->setMaximumWidth(960);
    contentColumn->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    auto *layout = new QVBoxLayout(contentColumn);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(16);
    hostLayout->addWidget(contentColumn, 1000);
    hostLayout->addStretch(1);
    pageBody->addWidget(contentHost, 1);

    auto *configButton = new M3::PillButton(QStringLiteral("查看当前配置"), page);
    configButton->setObjectName(QStringLiteral("logConfigButton"));
    configButton->setButtonSize(M3::ButtonSize::Medium);
    configButton->setVariant(M3::ButtonVariant::Outlined);
    configButton->setLeadingIcon(QStringLiteral(":/icons/terminal.svg"), 18);
    configButton->setToolTip(QStringLiteral("以等宽字体查看当前运行的 config.json（脱敏）"));
    connect(configButton, &QPushButton::clicked, this, &MainWindow::showConfigPreview);
    page->header()->addAction(configButton);

    auto *exportButton = new M3::PillButton(QStringLiteral("导出日志"), page);
    exportButton->setObjectName(QStringLiteral("logExportButton"));
    exportButton->setButtonSize(M3::ButtonSize::Medium);
    exportButton->setVariant(M3::ButtonVariant::Outlined);
    exportButton->setLeadingIcon(QStringLiteral(":/icons/download.svg"), 18);
    connect(exportButton, &QPushButton::clicked, this, [this] {
        if (m_logLines.isEmpty()) {
            showSnack(QStringLiteral("没有可导出的日志"), 3000);
            return;
        }
        const QString path = QFileDialog::getSaveFileName(
            this, QStringLiteral("导出日志"),
            QStringLiteral("xraya-%1.log")
                .arg(QDateTime::currentDateTime().toString(QStringLiteral("yyyyMMdd-HHmm"))),
            QStringLiteral("日志文件 (*.log *.txt)"));
        if (path.isEmpty())
            return;
        QSaveFile file(path);
        if (!file.open(QIODevice::WriteOnly)
            || file.write(m_logLines.join(QLatin1Char('\n')).toUtf8()) < 0
            || !file.commit()) {
            showSnack(QStringLiteral("日志导出失败：%1").arg(file.errorString()), 5000);
            return;
        }
        appendLog(QStringLiteral("Logs exported: %1").arg(path));
        showSnack(QStringLiteral("日志已导出"), 4000);
    });
    page->header()->addAction(exportButton);

    auto *copyButton = new M3::PillButton(QString(), page);
    copyButton->setObjectName(QStringLiteral("logCopyButton"));
    copyButton->setButtonSize(M3::ButtonSize::Medium);
    copyButton->setVariant(M3::ButtonVariant::Text);
    copyButton->setIconOnly(true);
    copyButton->setLeadingIcon(QStringLiteral(":/icons/copy.svg"), 20);
    copyButton->setToolTip(QStringLiteral("复制当前可见的日志"));
    connect(copyButton, &QPushButton::clicked, this, [this] {
        if (!m_logView)
            return;
        const QString text = m_logView->toPlainText();
        if (text.isEmpty()) {
            showSnack(QStringLiteral("没有可复制的日志"), 3000);
            return;
        }
        QApplication::clipboard()->setText(text);
        showSnack(
            QStringLiteral("已复制 %1 行日志").arg(text.count(QLatin1Char('\n')) + 1), 3000);
    });
    page->header()->addAction(copyButton);

    auto *clearButton = new M3::PillButton(QString(), page);
    clearButton->setObjectName(QStringLiteral("logClearButton"));
    clearButton->setButtonSize(M3::ButtonSize::Medium);
    clearButton->setVariant(M3::ButtonVariant::Text);
    clearButton->setIconOnly(true);
    clearButton->setLeadingIcon(QStringLiteral(":/icons/trash.svg"), 20);
    clearButton->setToolTip(QStringLiteral("清空当前日志"));
    connect(clearButton, &QPushButton::clicked, this, [this] {
        m_logLines.clear();
        rebuildLogView();
    });
    page->header()->addAction(clearButton);

    auto *filterRow = new QHBoxLayout;
    filterRow->setSpacing(8);

    auto *searchField = new M3::SearchField(page);
    searchField->setEditObjectName(QStringLiteral("logSearch"));
    searchField->setPlaceholderText(QStringLiteral("过滤日志…（空格分隔多个关键字，全部命中才显示）"));
    connect(searchField, &M3::SearchField::textChanged, this, [this](const QString &) {
        m_logFilter = logFilterTerms();
        rebuildLogView();
    });
    filterRow->addWidget(searchField, 1);

    m_logCountLabel = new QLabel(page);
    m_logCountLabel->setObjectName(QStringLiteral("logCount"));
    m_logCountLabel->setMinimumWidth(72);
    m_logCountLabel->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
    m_logCountLabel->setToolTip(QStringLiteral("显示行数 / 总行数"));
    filterRow->addWidget(m_logCountLabel);
    layout->addLayout(filterRow);

    auto *levelRow = new QHBoxLayout;
    levelRow->setSpacing(8);
    const struct
    {
        const char *label;
        int level;
    } kLevels[] = {{"全部", -1}, {"INFO", 0}, {"WARN", 1}, {"ERROR", 2}};
    for (const auto &entry : kLevels) {
        auto *chip = new M3::Chip(QString::fromUtf8(entry.label), page);
        chip->setObjectName(QStringLiteral("logLevelChip"));
        chip->setProperty("logLevel", entry.level);
        chip->setProperty("logLabel", QString::fromUtf8(entry.label));
        const int level = entry.level;
        connect(chip, &QAbstractButton::clicked, this, [this, level] {
            if (m_logLevelFilter == level)
                return;
            m_logLevelFilter = level;
            refreshLogLevelChips();
            rebuildLogView();
        });
        m_logLevelChips.append(chip);
        levelRow->addWidget(chip);
    }
    levelRow->addStretch(1);

    auto *maxLines = new M3::Dropdown(page);
    maxLines->setObjectName(QStringLiteral("logMaxLinesDropdown"));
    maxLines->addItem(QStringLiteral("保留 1000 行"));
    maxLines->addItem(QStringLiteral("保留 5000 行"));
    maxLines->addItem(QStringLiteral("保留 20000 行"));
    maxLines->setCurrentIndex(1);
    maxLines->setMinimumWidth(136);
    connect(maxLines, &M3::Dropdown::currentIndexChanged, this, [this](int index) {
        const int limit = index == 0 ? 1000 : (index == 2 ? 20000 : 5000);
        m_logMaxLines = limit;
        if (m_logView)
            m_logView->setMaximumBlockCount(limit);
        if (m_logLines.size() > limit) {
            m_logLines = m_logLines.mid(m_logLines.size() - limit);
            rebuildLogView();
        }
    });
    levelRow->addWidget(maxLines);
    levelRow->addSpacing(8);

    auto *autoScrollButton = new M3::PillButton(QStringLiteral("自动滚动"), page);
    autoScrollButton->setObjectName(QStringLiteral("logAutoScrollButton"));
    autoScrollButton->setButtonSize(M3::ButtonSize::Small);
    m_logAutoScrollButton = autoScrollButton;
    connect(autoScrollButton, &QPushButton::clicked, this, [this] {
        m_logAutoScroll = !m_logAutoScroll;
        refreshLogLevelChips();
        if (m_logAutoScroll && m_logView) {
            m_logView->moveCursor(QTextCursor::End);
            m_logView->ensureCursorVisible();
        }
    });
    levelRow->addWidget(autoScrollButton);
    layout->addLayout(levelRow);
    refreshLogLevelChips();

    m_logView = new QPlainTextEdit(page);
    m_logView->setObjectName(QStringLiteral("logView"));
    m_logView->setReadOnly(true);
    m_logView->setMaximumBlockCount(m_logMaxLines);
    {
        m_logView->setFont(monoDataFont(12));
    }
    m_logStage = new QStackedWidget(page);
    m_logStage->setObjectName(QStringLiteral("logStage"));
    m_logStage->addWidget(m_logView);

    auto *empty = new QWidget(m_logStage);
    empty->setObjectName(QStringLiteral("emptyState"));
    auto *emptyLayout = new QVBoxLayout(empty);
    emptyLayout->setContentsMargins(32, 32, 32, 32);
    emptyLayout->setSpacing(8);
    emptyLayout->addStretch(1);

    auto *emptyBadge = new M3::Card(M3::CardRole::SurfaceHigh, 40, empty);
    emptyBadge->setFixedSize(80, 80);
    auto *emptyBadgeLayout = new QVBoxLayout(emptyBadge);
    emptyBadgeLayout->setContentsMargins(0, 0, 0, 0);
    auto *emptyIcon = new QLabel(emptyBadge);
    emptyIcon->setObjectName(QStringLiteral("emptyStateIcon"));
    emptyIcon->setAlignment(Qt::AlignCenter);
    m_logEmptyIcon = emptyIcon;
    emptyIcon->setPixmap(makeThemedIcon(QStringLiteral(":/icons/log.svg"),
                                        Theme::palette().textTertiary, 44)
                             .pixmap(44, 44));
    emptyBadgeLayout->addWidget(emptyIcon, 0, Qt::AlignCenter);
    emptyLayout->addWidget(emptyBadge, 0, Qt::AlignHCenter);

    m_logEmptyTitle = new QLabel(empty);
    m_logEmptyTitle->setObjectName(QStringLiteral("emptyStateTitle"));
    m_logEmptyTitle->setAlignment(Qt::AlignCenter);
    emptyLayout->addWidget(m_logEmptyTitle);

    m_logEmptyHint = new QLabel(empty);
    m_logEmptyHint->setObjectName(QStringLiteral("emptyStateHint"));
    m_logEmptyHint->setAlignment(Qt::AlignCenter);
    m_logEmptyHint->setWordWrap(true);
    m_logEmptyHint->setMaximumWidth(360);
    m_logEmptyHint->setMinimumWidth(200);
    auto *hintRow = new QHBoxLayout;
    hintRow->setContentsMargins(0, 0, 0, 0);
    hintRow->setSpacing(0);
    hintRow->addStretch(1);
    hintRow->addWidget(m_logEmptyHint, 0);
    hintRow->addStretch(1);
    emptyLayout->addLayout(hintRow);
    emptyLayout->addStretch(1);

    m_logStage->addWidget(empty);

    auto *logCard = new M3::Card(M3::CardRole::SurfaceLowest, 28, page);
    auto *logCardLayout = new QVBoxLayout(logCard);
    logCardLayout->setContentsMargins(8, 8, 8, 8);
    logCardLayout->setSpacing(0);
    logCardLayout->addWidget(m_logStage);
    layout->addWidget(logCard, 1);

    updateLogEmptyState();

    return page;
}

QStringList MainWindow::logFilterTerms() const
{
    auto *search = findChild<QLineEdit *>(QStringLiteral("logSearch"));
    if (!search)
        return {};
    return search->text().split(QLatin1Char(' '), Qt::SkipEmptyParts);
}

void MainWindow::updateLogLevelChipTexts()
{
    for (M3::Chip *chip : m_logLevelChips) {
        if (!chip)
            continue;
        const int level = chip->property("logLevel").toInt();
        const QString base = chip->property("logLabel").toString();
        const int count = level < 0 ? m_logTotalCount
                                    : (level < 3 ? m_logLevelCounts[level] : 0);
        chip->setText(QStringLiteral("%1 %2").arg(base).arg(count));
    }
}

void MainWindow::refreshLogLevelChips()
{
    for (M3::Chip *chip : m_logLevelChips) {
        if (!chip)
            continue;
        const int level = chip->property("logLevel").toInt();
        chip->setActive(level == m_logLevelFilter);
    }
    if (m_logAutoScrollButton) {
        m_logAutoScrollButton->setVariant(m_logAutoScroll ? M3::ButtonVariant::Tonal
                                                          : M3::ButtonVariant::Outlined);
        m_logAutoScrollButton->setSelected(m_logAutoScroll);
        if (m_logAutoScroll)
            m_logAutoScrollButton->setLeadingIcon(QStringLiteral(":/icons/check.svg"), 14);
        else
            m_logAutoScrollButton->clearLeadingIcon();
        m_logAutoScrollButton->setToolTip(
            m_logAutoScroll ? QStringLiteral("新日志会自动滚到底部（点击关闭）")
                            : QStringLiteral("已暂停自动滚动（点击恢复）"));
        m_logAutoScrollButton->updateGeometry();
        m_logAutoScrollButton->update();
    }
}

bool MainWindow::logLineMatches(const QString &line) const
{
    if (m_logLevelFilter >= 0
        && static_cast<int>(logLevelOf(line)) != m_logLevelFilter) {
        return false;
    }
    for (const QString &term : m_logFilter) {
        if (!line.contains(term, Qt::CaseInsensitive))
            return false;
    }
    return true;
}

namespace {

void writeLogLine(QTextCursor &cursor, const QString &line,
                  const QStringList &highlightTerms = QStringList())
{
    const Theme::Palette &p = Theme::palette();

    const bool hasTimestamp = line.startsWith(QLatin1Char('['))
                              && line.indexOf(QLatin1Char(']')) > 0
                              && line.indexOf(QLatin1Char(']')) <= 10;
    if (hasTimestamp) {
        const int close = line.indexOf(QLatin1Char(']'));
        QTextCharFormat timestamp;
        timestamp.setForeground(p.textTertiary);
        cursor.insertText(line.left(close + 1), timestamp);
        cursor.insertText(QStringLiteral(" "));
        const QString body = line.mid(close + 1).trimmed();
        const LogLevel level = logLevelOf(body);
        QColor color = p.onSurfaceVariant;
        if (level == LogLevel::Error)
            color = p.danger;
        else if (level == LogLevel::Warn)
            color = p.warning;
        else if (logLineIsSuccess(body))
            color = p.success;
        else if (body.contains(QStringLiteral("连接")) || body.contains(QStringLiteral("导入"))
                 || body.contains(QStringLiteral("测速")))
            color = p.primary;

        QTextCharFormat bodyFormat;
        bodyFormat.setForeground(color);
        if (level == LogLevel::Error)
            bodyFormat.setFontWeight(QFont::DemiBold);

        const QStringList terms = highlightTerms;
        if (terms.isEmpty()) {
            cursor.insertText(body, bodyFormat);
            return;
        }
        QTextCharFormat hit = bodyFormat;
        QColor background = p.primary;
        background.setAlpha(70);
        hit.setBackground(background);
        hit.setForeground(p.onPrimaryContainer);
        int pos = 0;
        while (pos < body.size()) {
            int best = -1;
            int bestLen = 0;
            for (const QString &term : terms) {
                if (term.isEmpty())
                    continue;
                const int found = body.indexOf(term, pos, Qt::CaseInsensitive);
                if (found >= 0 && (best < 0 || found < best)) {
                    best = found;
                    bestLen = term.size();
                }
            }
            if (best < 0) {
                cursor.insertText(body.mid(pos), bodyFormat);
                break;
            }
            if (best > pos)
                cursor.insertText(body.mid(pos, best - pos), bodyFormat);
            cursor.insertText(body.mid(best, bestLen), hit);
            pos = best + bestLen;
        }
        return;
    }

    QTextCharFormat format;
    format.setForeground(p.onSurfaceVariant);
    cursor.insertText(line, format);
}

} // namespace

void MainWindow::appendLogToView(const QString &line)
{
    if (!m_logView)
        return;
    ++m_logTotalCount;
    ++m_logLevelCounts[static_cast<int>(logLevelOf(line))];
    updateLogLevelChipTexts();
    if (logLineMatches(line)) {
        ++m_logVisibleCount;
        QScrollBar *bar = m_logView->verticalScrollBar();
        const bool atBottom = bar->value() >= bar->maximum() - 2;
        QTextCursor cursor(m_logView->document());
        cursor.movePosition(QTextCursor::End);
        if (!m_logView->document()->isEmpty())
            cursor.insertBlock();
        writeLogLine(cursor, line, m_logFilter);
        if (m_logAutoScroll && atBottom)
            bar->setValue(bar->maximum());
    }

    if (m_logCountLabel)
        m_logCountLabel->setText(m_logTotalCount <= 0
                                     ? QString()
                                     : QStringLiteral("%1/%2").arg(m_logVisibleCount)
                                           .arg(m_logTotalCount));
    updateLogEmptyState();
}

void MainWindow::rebuildLogView()
{
    if (!m_logView)
        return;

    QStringList visible;
    visible.reserve(m_logLines.size());
    for (const QString &line : m_logLines) {
        if (logLineMatches(line))
            visible.append(line);
    }

    m_logView->clear();
    QTextCursor cursor(m_logView->document());
    cursor.beginEditBlock();
    bool first = true;
    for (const QString &line : visible) {
        if (!first)
            cursor.insertBlock();
        writeLogLine(cursor, line, m_logFilter);
        first = false;
    }
    cursor.endEditBlock();

    if (m_logAutoScroll) {
        m_logView->moveCursor(QTextCursor::End);
        m_logView->ensureCursorVisible();
    }

    m_logVisibleCount = visible.size();
    if (m_logCountLabel) {
        m_logCountLabel->setText(m_logLines.isEmpty()
                                     ? QString()
                                     : QStringLiteral("%1/%2").arg(m_logVisibleCount)
                                           .arg(m_logLines.size()));
    }

    m_logTotalCount = m_logLines.size();
    m_logLevelCounts[0] = m_logLevelCounts[1] = m_logLevelCounts[2] = 0;
    for (const QString &line : m_logLines)
        ++m_logLevelCounts[static_cast<int>(logLevelOf(line))];
    updateLogLevelChipTexts();

    updateLogEmptyState();
}

void MainWindow::updateLogEmptyState()
{
    if (!m_logStage || !m_logView)
        return;

    const bool hasText = !m_logView->document()->isEmpty();
    if (hasText) {
        if (m_logStage->currentIndex() != 0)
            m_logStage->setCurrentIndex(0);
        return;
    }

    if (m_logLines.isEmpty() || (m_logFilter.isEmpty() && m_logLevelFilter < 0)) {
        if (m_logEmptyTitle)
            m_logEmptyTitle->setText(QStringLiteral("暂无日志"));
        if (m_logEmptyHint)
            m_logEmptyHint->setText(QStringLiteral("连接节点或导入订阅后，内核输出会显示在这里。"));
    } else {
        if (m_logEmptyTitle)
            m_logEmptyTitle->setText(QStringLiteral("没有匹配的日志"));
        if (m_logEmptyHint)
            m_logEmptyHint->setText(QStringLiteral("当前过滤条件没有命中任何一行，清空过滤词即可查看全部。"));
    }

    if (m_logStage->currentIndex() != 1)
        m_logStage->setCurrentIndex(1);
}

void MainWindow::showPage(int pageIndex)
{
    if (!m_pageStack)
        return;

    const int pageCount = m_pageStack->count();
    if (pageCount <= 0)
        return;
    const int page = qBound(0, pageIndex, pageCount - 1);
    const int previousPage = m_pageStack->currentIndex();

    m_pageStack->setCurrentIndex(page);
    if (page != previousPage)
        fadeInPage(m_pageStack->currentWidget());

    const bool onMapPage = (page == kOverviewPageIndex);
    if (m_pane)
        m_pane->setMapVisible(onMapPage);

    if (m_nav && m_nav->currentIndex() != page)
        m_nav->setCurrentIndex(page);
}

void MainWindow::fadeInPage(QWidget *page)
{
    if (m_pageFadeAnim) {
        m_pageFadeAnim->stop();
        m_pageFadeAnim->deleteLater();
        m_pageFadeAnim = nullptr;
    }
    if (m_pageFadeWidget && m_pageFadeEffect
        && m_pageFadeWidget->graphicsEffect() == m_pageFadeEffect) {
        m_pageFadeWidget->setGraphicsEffect(nullptr);
    }
    m_pageFadeWidget = nullptr;
    m_pageFadeEffect = nullptr;

    if (!page || !Motion::enabled())
        return;

    auto *effect = new QGraphicsOpacityEffect(page);
    effect->setOpacity(0.0);
    page->setGraphicsEffect(effect);

    auto *anim = new QVariantAnimation(this);
    anim->setStartValue(0.0);
    anim->setEndValue(1.0);
    anim->setDuration(Motion::duration(220));
    anim->setEasingCurve(QEasingCurve::OutCubic);

    m_pageFadeWidget = page;
    m_pageFadeEffect = effect;
    m_pageFadeAnim = anim;

    connect(anim, &QVariantAnimation::valueChanged, this, [this](const QVariant &v) {
        if (m_pageFadeEffect)
            m_pageFadeEffect->setOpacity(v.toReal());
    });
    connect(anim, &QVariantAnimation::finished, this, [this] {
        if (m_pageFadeWidget && m_pageFadeEffect
            && m_pageFadeWidget->graphicsEffect() == m_pageFadeEffect) {
            m_pageFadeWidget->setGraphicsEffect(nullptr);
        }
        m_pageFadeWidget = nullptr;
        m_pageFadeEffect = nullptr;
        if (m_pageFadeAnim) {
            m_pageFadeAnim->deleteLater();
            m_pageFadeAnim = nullptr;
        }
    });
    anim->start();
}

void MainWindow::onNavChanged(int index)
{
    if (index < 0)
        return;
    showPage(index);
}

void MainWindow::onOpenSettings()
{
    showPage(kSettingsPageIndex);
}

void MainWindow::setMapOpacity(int percent)
{
    m_mapOpacity = qBound(0, percent, 100);

    if (m_pane)
        m_pane->setMapOpacity(m_mapOpacity / 100.0);

    if (m_syncingAppearance)
        return;
    Settings &s = Settings::instance();
    s.setMapOpacity(m_mapOpacity / 100.0);
    s.save();
}

void MainWindow::setUiOpacity(int percent)
{
    m_uiOpacity = qBound(SettingsPage::kMinUiOpacity, percent, 100);
    applyUiOpacity();

    if (m_syncingAppearance)
        return;
    Settings &s = Settings::instance();
    s.setUiOpacity(m_uiOpacity / 100.0);
    s.save();
}

void MainWindow::applyUiOpacity()
{
    const int alpha = qRound(m_uiOpacity * 255.0 / 100.0);

    const Theme::Palette &theme = Theme::palette();
    if (m_nav) {
        m_nav->setPanelAlpha(alpha);
    }

    if (m_sheet)
        m_sheet->applyPanelAlpha(alpha);

    for (QWidget *surface : std::as_const(m_pageSurfaces)) {
        if (!surface)
            continue;
        QColor surfaceColor = theme.pageSurface;
        surfaceColor.setAlpha(alpha);
        QPalette pal = surface->palette();
        pal.setColor(QPalette::Window, surfaceColor);
        surface->setPalette(pal);
        surface->update();
    }
}

void MainWindow::updateSnackbarInsets()
{
    if (!m_snackbar)
        return;
    const bool onMapPage = m_pageStack && m_pageStack->currentIndex() == kOverviewPageIndex;
    const int bottom = (onMapPage && m_sheet) ? m_sheet->bottomInset() : 16;
    m_snackbar->setAreaInsets(kSidebarWidth, bottom);
}

void MainWindow::setWallpaper(const QString &path)
{
    if (path.isEmpty()) {
        m_host->clearWallpaper();
        return;
    }

    if (!m_host->setWallpaper(path))
        showSnack(QStringLiteral("壁纸加载失败：%1").arg(path), 5000);
}

void MainWindow::loadStoredAppearance()
{
    QSettings qs;

    m_syncingAppearance = true;
    setMapOpacity(qs.value(QStringLiteral("ui/mapOpacity"), 100).toInt());
    setUiOpacity(qs.value(QStringLiteral("ui/uiOpacity"), 100).toInt());
    setWallpaper(qs.value(QStringLiteral("ui/wallpaperPath")).toString());
    m_syncingAppearance = false;

    setAccentColor(qs.value(QStringLiteral("ui/accentColor"), Theme::defaultAccent()).toString());
}

void MainWindow::syncConnectionSettingsFromQSettings()
{
    QSettings qs;
    const QString migratedKey =
        QStringLiteral("migration/connectionSettingsFromJsonAuthoritative");
    if (qs.value(migratedKey, false).toBool())
        return;

    Settings &s = Settings::instance();
    if (QFileInfo::exists(Paths::settingsFile())) {
        qs.setValue(migratedKey, true);
        qs.sync();
        return;
    }

    bool changed = false;

    if (qs.contains(QStringLiteral("net/socksPort"))) {
        s.setSocksPort(qs.value(QStringLiteral("net/socksPort")).toInt());
        changed = true;
    }
    if (qs.contains(QStringLiteral("net/httpPort"))) {
        s.setHttpPort(qs.value(QStringLiteral("net/httpPort")).toInt());
        changed = true;
    }
    if (qs.contains(QStringLiteral("geo/mode"))) {
        switch (qs.value(QStringLiteral("geo/mode")).toInt()) {
        case 1:  s.setGeoMode(Settings::GeoMode::Offline); break;
        case 2:  s.setGeoMode(Settings::GeoMode::Online); break;
        default: s.setGeoMode(Settings::GeoMode::Offline); break;
        }
        changed = true;
    }
    if (changed && !s.save()) {
        appendLog(QStringLiteral("Failed to save migrated settings: %1").arg(s.lastError()));
        showSnack(QStringLiteral("旧版设置迁移保存失败：%1").arg(s.lastError()), 6000);
    }
    qs.setValue(migratedKey, true);
    qs.sync();
}

void MainWindow::setAccentColor(const QString &hex)
{
    const QColor base(hex);
    if (!base.isValid())
        return;

    m_accentColor = base.name();

    Theme::apply(*qApp,
                 m_themeMode == 1 ? Theme::Mode::Light : Theme::Mode::Dark,
                 base);

    QSettings().setValue(QStringLiteral("ui/accentColor"), m_accentColor);

    if (m_map)
        m_map->setAccentColor(Theme::palette().primary);
    if (m_sheet)
        m_sheet->setSparklineAccent(Theme::palette().primary);

    applyTheme();
}

void MainWindow::setThemeMode(int mode)
{
    const int normalized = (mode == 1) ? 1 : 0;
    if (normalized == m_themeMode)
        return;
    m_themeMode = normalized;

    Theme::apply(*qApp,
                 m_themeMode == 1 ? Theme::Mode::Light : Theme::Mode::Dark,
                 QColor(m_accentColor));
    QSettings().setValue(QStringLiteral("ui/themeMode"), m_themeMode);

    if (m_map)
        m_map->setAccentColor(Theme::palette().primary);
    if (m_sheet)
        m_sheet->setSparklineAccent(Theme::palette().primary);

    if (m_settingsPage)
        m_settingsPage->reload();

    applyTheme();
}

void MainWindow::applyTheme()
{
    applyUiOpacity();

    refreshNavIcons();

    if (m_logEmptyIcon) {
        m_logEmptyIcon->setPixmap(
            makeThemedIcon(QStringLiteral(":/icons/log.svg"),
                           Theme::palette().textTertiary, 44)
                .pixmap(44, 44));
    }
    if (m_logPage)
        m_logPage->header()->refreshTheme();
    if (m_logView && !m_logView->document()->isEmpty()) {
        // The document stores explicit colors, so palette changes alone leave
        // earlier entries unreadable. Preserve the reader's selection direction.
        const int anchor = m_logView->textCursor().anchor();
        const int position = m_logView->textCursor().position();
        const int vertical = m_logView->verticalScrollBar()->value();
        const int horizontal = m_logView->horizontalScrollBar()->value();
        rebuildLogView();
        QTextCursor cursor(m_logView->document());
        const int end = m_logView->document()->characterCount() - 1;
        cursor.setPosition(qMin(anchor, end));
        cursor.setPosition(qMin(position, end), QTextCursor::KeepAnchor);
        m_logView->setTextCursor(cursor);
        m_logView->verticalScrollBar()->setValue(vertical);
        m_logView->horizontalScrollBar()->setValue(horizontal);
    }
    for (M3::SearchField *field : findChildren<M3::SearchField *>())
        field->refreshTheme();
    if (m_statusPill)
        m_statusPill->refreshTheme();
    if (m_sheet)
        m_sheet->update();

    if (m_startButton)
        m_startButton->refreshTheme();
    if (m_captureModeButton)
        updateDockCaptureUi();

    if (m_statusDot)
        setStatusDotPhase(m_dotPhase);

    if (m_pane)
        m_pane->applyTheme();
    if (m_map)
        m_map->update();
    if (m_host)
        m_host->update();
    if (m_profilesPage)
        m_profilesPage->applyTheme();
    if (m_settingsPage)
        m_settingsPage->applyTheme();
    if (m_routingPage)
        m_routingPage->applyTheme();
    if (m_sheet)
        m_sheet->applyTheme();
    updateTrayIcon();
}

void MainWindow::refreshNavIcons()
{
    if (m_nav)
        m_nav->refreshTheme();
}

void MainWindow::updateSheetDetail(const Profile *profile)
{
    if (!profile) {
        if (m_sheet) {
            m_sheet->setOverviewNode(QString(), QString());
            m_sheet->setOverviewTransport(QString());
            m_sheet->setOverviewSecurity(QString());
            m_sheet->setLinkDetails(QString(), QString(), QString(), QString(), QString(),
                                    QString(), QString(), false, false);
            m_sheet->setSummaryDetail(QString());
        }
        return;
    }

    QString protocol = protocolDisplayName(profile->protocol);
    if (!isKernelSupported(profile->protocol))
        protocol += QStringLiteral("（内核不支持）");

    const QString transport = transportName(profile->transport);
    const QString security = normalizedSecurityLabel(profile->security);

    const Settings &settings = Settings::instance();
    if (m_sheet) {
        m_sheet->setOverviewNode(profile->name, protocol);
        m_sheet->setOverviewTransport(transport);
        m_sheet->setOverviewSecurity(security);
        m_sheet->setLinkDetails(profile->server,
                                QString::number(profile->port),
                                profile->flow,
                                profile->fingerprint,
                                profile->sni.isEmpty() ? profile->effectiveHost() : profile->sni,
                                profile->effectivePath(),
                                profile->effectiveHost(),
                                settings.muxEnabled(),
                                settings.allowInsecure());

        const QString latency = m_insightLatency.isEmpty() ? QStringLiteral("—")
                                                           : m_insightLatency;
        m_sheet->setSummaryDetail(QStringLiteral("%1 · %2 · %3")
                                      .arg(transport, security, latency));
        m_sheet->setProtocolText(protocol);
    }
}

const Profile *MainWindow::connectionProfile() const
{
    return m_conn && !m_conn->activeProfileId().isEmpty() ? &m_conn->activeProfile() : nullptr;
}

void MainWindow::setConnectButtonBusy(const QString &text)
{
    if (!m_startButton)
        return;
    m_startButton->setEnabled(false);
    m_startButton->setText(text);
    m_startButton->setLoading(true);
    m_startButton->setToolTip(QStringLiteral("正在处理，请稍候…"));
}

void MainWindow::setRunningState(bool running)
{
    m_connected = running;

    if (m_startButton) {
        m_startButton->setEnabled(true);
        m_startButton->setLoading(false);
        m_startButton->setText(running ? QStringLiteral("断开连接") : QStringLiteral("连接"));
        if (running) {
            m_startButton->setVariant(M3::ButtonVariant::Tonal);
            m_startButton->setLeadingIcon(QStringLiteral(":/icons/close.svg"),
                                          kButtonIconPixels);
            m_startButton->setToolTip(QStringLiteral("点击断开当前连接"));
            m_startButton->morphTo(1.0, true);
        } else {
            m_startButton->setVariant(M3::ButtonVariant::Filled);
            m_startButton->setLeadingIcon(QStringLiteral(":/icons/power.svg"),
                                          kButtonIconPixels);
            m_startButton->setToolTip(QStringLiteral("点击连接选中节点"));
            m_startButton->morphTo(0.0, true);
        }
        m_startButton->refreshTheme();
    }
    if (m_statusText)
        m_statusText->setText(running ? QStringLiteral("已连接") : QStringLiteral("已停止"));
    if (m_statusPill)
        m_statusPill->setRunning(running);
    if (m_nav) {
        m_nav->setStatusPhase(running ? 2 : 0);
        m_nav->setStatusText(running ? QStringLiteral("已连接") : QStringLiteral("未连接"));
    }
    updateSheetRuntime();

    if (m_sheet) {
        m_sheet->setSparklineRunning(running);
        if (!running) {
            m_sheet->clearSpeedSamples();
            m_sheet->setSpeedText(QStringLiteral("—"));
        }
    }

    resetCardSpeed();

    updateSheetDetail(currentProfile());

    if (m_stats != nullptr) {
        if (running) {
            const Settings &s = Settings::instance();
            m_statsLastError.clear();
            m_stats->start(s.corePath(), s.apiPort());
        } else {
            m_stats->stop();
            m_statsLastError.clear();
        }
    }

    if (m_statusDot) {
        setStatusDotPhase(running ? DotPhase::Connected : DotPhase::Idle);
        m_statusDot->setToolTip(running ? QStringLiteral("已连接") : QStringLiteral("未连接"));
    }
}

void MainWindow::resetCardSpeed()
{
    m_peakDownBps = 0;
    if (m_sheet) {
        m_sheet->setSpeedMetrics(QStringLiteral("—"), QStringLiteral("—"),
                                 QStringLiteral("—"), QStringLiteral("—"));
        m_sheet->clearSpeedSamples();
        m_sheet->setSparklineRunning(m_connected);
    }
}

void MainWindow::setStatusDotPhase(DotPhase phase)
{
    if (!m_statusDot)
        return;

    m_dotPhase = phase;
    m_statusDot->setPhase(static_cast<int>(phase));
    if (m_sheet)
        m_sheet->setConnectionPhase(static_cast<int>(phase));

    if (m_nav)
        m_nav->setStatusPhase(static_cast<int>(phase));
    if (m_statusPill)
        m_statusPill->setPhase(static_cast<int>(phase));
    switch (phase) {
    case DotPhase::Pending:  m_statusDot->setToolTip(QStringLiteral("正在连接…")); break;
    case DotPhase::Connected: m_statusDot->setToolTip(QStringLiteral("已连接")); break;
    case DotPhase::Failed:   m_statusDot->setToolTip(QStringLiteral("连接失败")); break;
    case DotPhase::Idle:     m_statusDot->setToolTip(QStringLiteral("未连接")); break;
    }
}

void MainWindow::setStatusPulse(bool enabled)
{
    if (!m_statusDot)
        return;

    if (!enabled || !Motion::enabled()) {
        if (m_statusPulseAnim) {
            m_statusPulseAnim->stop();
            m_statusPulseAnim->deleteLater();
            m_statusPulseAnim = nullptr;
        }
        if (m_statusDotEffect) {
            m_statusDot->setGraphicsEffect(nullptr);
            m_statusDotEffect = nullptr;
        }
        return;
    }

    if (m_statusPulseAnim && m_statusPulseAnim->state() == QAbstractAnimation::Running)
        return;

    auto *effect = new QGraphicsOpacityEffect(m_statusDot);
    effect->setOpacity(0.35);
    m_statusDot->setGraphicsEffect(effect);
    m_statusDotEffect = effect;

    auto *anim = new QVariantAnimation(this);
    anim->setStartValue(0.35);
    anim->setEndValue(1.0);
    anim->setDuration(Motion::duration(680));
    anim->setEasingCurve(QEasingCurve::InOutSine);
    anim->setLoopCount(-1);
    m_statusPulseAnim = anim;

    connect(anim, &QVariantAnimation::valueChanged, this, [this](const QVariant &v) {
        if (m_statusDotEffect)
            m_statusDotEffect->setOpacity(v.toReal());
    });
    anim->start();
}

void MainWindow::showSnack(const QString &text, int timeoutMs, const QString &actionText,
                           const std::function<void()> &action)
{
    if (m_snackbar) {
        m_snackbar->showMessage(text, timeoutMs, actionText, action);
        return;
    }
    statusBar()->showMessage(text, timeoutMs);
}

void MainWindow::appendLog(const QString &text)
{
    AppLog::instance().info(text);
}

void MainWindow::onAppLogLine(const QString &line)
{
    if (m_logLines.size() >= m_logMaxLines) {
        const QString removed = m_logLines.takeFirst();
        --m_logTotalCount;
        const int removedLevel = static_cast<int>(logLevelOf(removed));
        if (removedLevel >= 0 && removedLevel < 3 && m_logLevelCounts[removedLevel] > 0)
            --m_logLevelCounts[removedLevel];

        const bool removedVisible = logLineMatches(removed);
        if (removedVisible) {
            if (m_logVisibleCount > 0)
                --m_logVisibleCount;
            if ((!m_logFilter.isEmpty() || m_logLevelFilter >= 0) && m_logView) {
                QTextCursor cursor(m_logView->document());
                if (m_logView->document()->blockCount() > 1) {
                    cursor.movePosition(QTextCursor::Start);
                    cursor.movePosition(QTextCursor::NextBlock, QTextCursor::KeepAnchor);
                } else {
                    cursor.select(QTextCursor::Document);
                }
                cursor.removeSelectedText();
            }
        }
    }

    m_logLines.append(line);

    appendLogToView(line);
}

void MainWindow::onPickCoreClicked()
{
    const QString path = QFileDialog::getOpenFileName(
        this, QStringLiteral("选择 xray 可执行文件"), QString(), QStringLiteral("可执行文件 (*)"));
    if (path.isEmpty())
        return;

    m_corePath = path;
    appendLog(QStringLiteral("Core path: %1").arg(path));
    showSnack(QStringLiteral("内核：%1").arg(path), 5000);
}

void MainWindow::onStartClicked()
{
    if (m_conn && (m_conn->state() == ConnectionController::State::Connecting
                   || m_conn->state() == ConnectionController::State::Disconnecting)) {
        onStopClicked();
        return;
    }
    requestConnection(m_selectedProfileId);
}

void MainWindow::requestConnection(const QString &profileId, bool modeChanged)
{
    using State = ConnectionController::State;
    if (!m_conn || !m_store || m_quitting)
        return;
    const Profile *target = m_store->find(profileId);
    if (!target) {
        showSnack(QStringLiteral("未选择节点"), 5000);
        return;
    }
    ++m_connectionRequest;
    const auto state = m_conn->state();
    if (state == State::Disconnected || state == State::Failed) {
        m_pendingSwitchProfileId.clear();
        m_modeSwitchPending = false;
        startProfile(profileId);
        return;
    }
    if (state != State::Disconnecting && !modeChanged && m_conn->activeProfileId() == profileId) {
        if (state == State::Connected)
            showSnack(QStringLiteral("已经连接到「%1」").arg(target->name), 3000);
        return;
    }
    m_modeSwitchPending |= modeChanged;
    m_pendingSwitchProfileId = profileId;
    if (!modeChanged)
        showSnack(QStringLiteral("正在切换到「%1」…").arg(target->name), 4000);
    if (state != State::Disconnecting)
        m_conn->disconnect();
}

void MainWindow::startProfile(const QString &profileId)
{
    const auto *stored = m_store->find(profileId);
    if (!stored) {
        showSnack(QStringLiteral("目标节点已不存在"), 4000);
        return;
    }
    const Profile profile = *stored;
    Settings &settings = Settings::instance();
    if (!settings.load()) {
        showSnack(settings.lastError(), 6000);
        return;
    }

    QString currentCore = m_corePath.trimmed();
    if (currentCore.isEmpty())
        currentCore = settings.corePath().trimmed();

    const auto coreUsable = [](const QString &path) {
        return !path.isEmpty() && QFileInfo::exists(path) && QFileInfo(path).isExecutable();
    };

    if (!coreUsable(currentCore)) {
        QSettings qs;
        const QString legacyCorePath = qs.value(QStringLiteral("core/path")).toString();
        const CoreLocator::Result located =
            CoreLocator::locate(settings.corePath(), legacyCorePath);
        if (located.found) {
            currentCore = located.path;
            m_corePath = located.path;
            if (settings.corePath() != located.path) {
                settings.setCorePath(located.path);
                settings.save();
            }
            if (legacyCorePath != located.path) {
                qs.setValue(QStringLiteral("core/path"), located.path);
                qs.sync();
            }
            appendLog(QStringLiteral("Core: %1 (source: %2)")
                          .arg(located.path, coreSourceLogLabel(located.source)));
        }
    }

    if (!coreUsable(currentCore)) {
        m_corePath.clear();
        appendLog(QStringLiteral(
            "No Xray core detected; cannot connect. Place xray in the application/bin directory or select it in Settings."));
        M3::Dialog::warning(
            this, QStringLiteral("内核缺失"),
            QStringLiteral(
                "未检测到 Xray 核心。\n\n"
                "请将 xray（Windows 为 xray.exe）放到应用目录，或应用目录下的 bin 目录；\n"
                "也可以在「设置 → 内核」中点「浏览…」手动选择可执行文件。"));
        return;
    }

    settings.setCorePath(currentCore);

    // Section 1.7 exclusivity: for TUN/TPROXY/REDIRECT, restore the system
    // proxy and confirm success first; otherwise abort instead of starting
    // capture with the system proxy still active.
    const int targetMode =
        qBound(0, settings.captureMode(), Settings::kCaptureModeCount - 1);
    if (isPrivilegedCaptureMode(targetMode) && m_systemProxy && m_systemProxy->active()) {
        appendLog(QStringLiteral("Privileged capture mode selected; restoring system proxy first to avoid stacking"));
        if (!disableSystemProxy(true)) {
            appendLog(QStringLiteral("System proxy restore failed; connection aborted to avoid stacking"));
            showSnack(QStringLiteral("系统代理恢复失败，已中止连接"), 7000);
            refreshCaptureStatusUi();
            return;
        }
    }

    appendLog(QStringLiteral("Connecting: %1").arg(profile.name));
    // Stop any in-flight local-origin probe before capture routes change;
    // otherwise it could complete through the proxy and cache the exit IP as
    // the local origin.
    if (m_userLocation)
        m_userLocation->cancel();
    // Connecting is signalled synchronously. A second identical validation failure
    // may leave the controller in Failed without another stateChanged signal.
    m_conn->connect(profile, settings);
}

void MainWindow::onStopClicked()
{
    ++m_connectionRequest;
    m_pendingSwitchProfileId.clear();
    m_modeSwitchPending = false;
    if (!m_conn)
        return;
    using State = ConnectionController::State;
    const auto state = m_conn->state();
    if (state == State::Disconnected || state == State::Disconnecting)
        return;
    appendLog(QStringLiteral("Disconnecting..."));
    m_conn->disconnect();
}

void MainWindow::onImportSubscriptionClicked()
{
    const auto input = M3::Dialog::getText(
        this, QStringLiteral("导入订阅"),
        QStringLiteral("粘贴机场订阅链接（http/https），或直接粘贴分享链接文本："));
    if (!input || input->trimmed().isEmpty())
        return;

    const QString text = input->trimmed();

    if (!text.startsWith(QLatin1String("http://"), Qt::CaseInsensitive)
        && !text.startsWith(QLatin1String("https://"), Qt::CaseInsensitive)) {
        QString decodeErrorCode;
        QString decodeErrorDetail;
        auto parsed = UriParser::parseLines(text, &decodeErrorCode, &decodeErrorDetail);
        if (!decodeErrorCode.isEmpty()) {
            appendLog(QStringLiteral("Unrecognized pasted content [%1]: %2")
                          .arg(decodeErrorCode, decodeErrorDetail));
            showSnack(QStringLiteral("无法识别粘贴的内容"), 5000);
            return;
        }
        QVector<Profile> drafts;
        drafts.reserve(parsed.nodes.size());
        QStringList warnings;
        for (const auto &n : parsed.nodes) {
            drafts.append(n.outcome.profile);
            warnings.append(n.outcome.warnings);
        }
        for (const auto &n : parsed.skipped)
            warnings.append(n.outcome.warnings);
        warnings.removeDuplicates();
        for (const QString &warning : std::as_const(warnings)) {
            appendLog(QStringLiteral("[warn] Parse notice: %1").arg(warning));
        }
        if (drafts.isEmpty()) {
            appendLog(QStringLiteral("Paste import contained no valid profiles"));
            showSnack(QStringLiteral("没有识别到可用节点"), 5000);
            return;
        }
        m_subName = QStringLiteral("手动粘贴");
        const QString manualId = applyImportedProfiles(drafts, m_subName, QString());
        if (manualId.isEmpty()) {
            showSnack(QStringLiteral("节点导入失败（详见日志）"), 5000);
            return;
        }
        const int warningCount = warnings.size();
        appendLog(QStringLiteral("Paste import: %1 profiles, skipped %2 lines, %3 notices")
                      .arg(m_store->profilesOf(manualId).size())
                      .arg(parsed.skipped.size())
                      .arg(warningCount));
        showSnack(QStringLiteral("已导入 %1 个节点%2")
                      .arg(m_store->profilesOf(manualId).size())
                      .arg(warningCount > 0
                               ? QStringLiteral("，%1 条解析提示（详见日志）").arg(warningCount)
                               : QString()),
                  5000);
        return;
    }

    startSubscriptionFetch(text);
}

QString MainWindow::applyImportedProfiles(const QVector<Profile> &profiles,
                                          const QString &subscriptionName,
                                          const QString &subscriptionUrl,
                                          const SubscriptionMeta *userInfo,
                                          const QString &forcedSubscriptionId)
{
    if (!m_store || profiles.isEmpty())
        return QString();

    QString subscriptionId = ProfileStore::manualSubscriptionId();
    if (!forcedSubscriptionId.isEmpty()) {
        const Subscription *existing = m_store->findSubscription(forcedSubscriptionId);
        if (!existing || ProfileStore::normalizeUrl(existing->url)
                         != ProfileStore::normalizeUrl(subscriptionUrl))
            return {};
        subscriptionId = forcedSubscriptionId;
        Subscription sub = *existing;
        sub.lastRefreshAt = QDateTime::currentDateTimeUtc();
        sub.lastRefreshError.clear();
        if (userInfo) {
            if (userInfo->hasUserInfo) {
                sub.userInfo.hasUserInfo = true;
                sub.userInfo.upload = userInfo->upload;
                sub.userInfo.download = userInfo->download;
                sub.userInfo.total = userInfo->total;
                sub.userInfo.expire = userInfo->expire;
            }
            if (!userInfo->title.isEmpty())
                sub.userInfo.title = userInfo->title;
        }
        if (!m_store->upsertSubscription(sub))
            return {};
    } else if (!subscriptionUrl.trimmed().isEmpty()) {
        if (m_store->subscriptionUrlInUse(subscriptionUrl))
            return {};
        Subscription sub;
        sub.id = QUuid::createUuid().toString(QUuid::WithoutBraces);
        sub.url = subscriptionUrl.trimmed();
        sub.name = subscriptionName.trimmed().isEmpty() ? QUrl(subscriptionUrl).host()
                                                        : subscriptionName.trimmed();
        sub.lastRefreshAt = QDateTime::currentDateTimeUtc();
        sub.lastRefreshError.clear();
        if (userInfo)
            sub.userInfo = *userInfo;
        if (!m_store->upsertSubscription(sub)) {
            appendLog(QStringLiteral("Subscription limit reached (%1); not imported: %2")
                          .arg(ProfileStore::kMaxSubscriptions)
                          .arg(Redact::subscriptionUrl(subscriptionUrl)));
            showSnack(QStringLiteral("订阅数已达上限 %1").arg(ProfileStore::kMaxSubscriptions),
                                     5000);
            return QString();
        }

        subscriptionId = sub.id;
    }

    if (forcedSubscriptionId.isEmpty() && subscriptionUrl.trimmed().isEmpty()) {
        QVector<Profile> merged = m_store->profilesOf(subscriptionId);
        merged += profiles;
        m_store->replaceSubscription(subscriptionId, merged);
    } else {
        m_store->replaceSubscription(subscriptionId, profiles);
    }
    if (!m_store->save()) {
        showSnack(QStringLiteral("节点保存失败（详见日志）"), 5000);
        return QString();
    }
    return subscriptionId;
}

void MainWindow::startSubscriptionFetch(const QString &url)
{
    const QString normalized = ProfileStore::normalizeUrl(url);
    for (const Subscription &sub : m_store->subscriptions()) {
        if (ProfileStore::normalizeUrl(sub.url) == normalized) {
            startSubscriptionFetchForTarget(url, sub.id);
            return;
        }
    }
    startSubscriptionFetchForTarget(url, {});
}

void MainWindow::startSubscriptionFetchForTarget(const QString &url,
                                                  const QString &targetSubscriptionId,
                                                  bool batchRefresh)
{
    const QUrl parsed(url, QUrl::StrictMode);
    if (!parsed.isValid() || parsed.host().isEmpty()
        || (parsed.scheme() != QLatin1String("https") && parsed.scheme() != QLatin1String("http"))) {
        const QString reason = QStringLiteral("订阅地址必须以 http:// 或 https:// 开头。");
        showSnack(reason, 5000);
        finishQueuedSubscriptionRefresh(batchRefresh, false, reason);
        return;
    }
    const int mode = Settings::instance().subscriptionFetchMode();
    const bool connected = m_conn
                           && m_conn->state() == ConnectionController::State::Connected;
    bool useProxy = (mode == 1 && connected);
    if (mode == 1 && !connected)
        appendLog(QStringLiteral("Subscription fetch is set to use the active proxy, but no connection is active; using direct connection"));
    fetchSubscription(url, useProxy, mode, targetSubscriptionId, batchRefresh);
}

void MainWindow::fetchSubscription(const QString &url, bool useProxy, int fetchMode,
                                   const QString &targetSubscriptionId, bool batchRefresh)
{
    auto *network = new QNetworkAccessManager(this);
    if (useProxy) {
        network->setProxy(QNetworkProxy(QNetworkProxy::HttpProxy, QStringLiteral("127.0.0.1"),
                                        static_cast<quint16>(m_conn->httpPort())));
    } else {
        network->setProxy(QNetworkProxy(QNetworkProxy::NoProxy));
    }

    QNetworkRequest req{QUrl(url)};
    QString userAgent = QStringLiteral("Xraya/0.1.0");
    const QString normalized = ProfileStore::normalizeUrl(url);
    if (const auto *sub = m_store->findSubscription(targetSubscriptionId)) {
        const QString custom = sub->userAgent.trimmed();
        if (!custom.isEmpty() && custom.size() <= 512
            && std::all_of(custom.cbegin(), custom.cend(), [](QChar ch) {
                return ch.unicode() >= 32 && ch.unicode() < 127;
            }))
            userAgent = custom;
    }
    req.setMaximumRedirectsAllowed(5);
    req.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                     QNetworkRequest::NoLessSafeRedirectPolicy);
    req.setHeader(QNetworkRequest::UserAgentHeader, userAgent);
    req.setTransferTimeout(15000);

    appendLog(useProxy ? QStringLiteral("Fetching subscription through proxy")
                       : QStringLiteral("Fetching subscription"));
    QNetworkReply *reply = network->get(req);
    m_latestSubscriptionRequests.insert(normalized, reply);
    connect(reply, &QNetworkReply::finished, network, &QObject::deleteLater);
    reply->setProperty("subUrl", url);
    reply->setProperty("usedProxy", useProxy);
    reply->setProperty("fetchMode", fetchMode);
    reply->setProperty("targetSubscriptionId", targetSubscriptionId);
    reply->setProperty("batchRefresh", batchRefresh);
    connect(reply, &QNetworkReply::readyRead, this,
            [reply] {
                const qint64 received = reply->bytesAvailable();
                constexpr qint64 kMaxSubscriptionBodyBytes = 2 * 1024 * 1024;
                if (received > kMaxSubscriptionBodyBytes
                    && !reply->property("subTooLarge").toBool()) {
                    reply->setProperty("subTooLarge", true);
                    reply->abort();
                }
            });
    connect(reply, &QNetworkReply::finished, this, &MainWindow::onSubscriptionFetched);
}

void MainWindow::recordSubscriptionRefreshFailure(const QString &subscriptionId,
                                                  const QString &reason)
{
    if (!m_store || subscriptionId.isEmpty())
        return;
    const Subscription *existing = m_store->findSubscription(subscriptionId);
    if (!existing)
        return;
    Subscription updated = *existing;
    updated.lastRefreshError = reason.left(240);
    if (m_store->upsertSubscription(updated) && !m_store->save()) {
        appendLog(QStringLiteral("Failed to persist subscription refresh failure"));
    }
}

void MainWindow::onSubscriptionFetched()
{
    auto *reply = qobject_cast<QNetworkReply *>(sender());
    if (!reply)
        return;
    reply->deleteLater();

    const QString url = reply->property("subUrl").toString();
    const int fetchMode = reply->property("fetchMode").toInt();
    const bool usedProxy = reply->property("usedProxy").toBool();
    const QString targetSubscriptionId =
        reply->property("targetSubscriptionId").toString();
    const bool batchRefresh = reply->property("batchRefresh").toBool();
    const bool tooLarge = reply->property("subTooLarge").toBool();
    constexpr qint64 kMaxSubscriptionBodyBytes = 2 * 1024 * 1024;

    const QString key = ProfileStore::normalizeUrl(url);
    const bool latest = m_latestSubscriptionRequests.value(key) == reply;
    if (latest)
        m_latestSubscriptionRequests.remove(key);
    const auto *target = m_store->findSubscription(targetSubscriptionId);
    const bool matches = targetSubscriptionId.isEmpty()
        ? !m_store->subscriptionUrlInUse(url)
        : target && ProfileStore::normalizeUrl(target->url) == key;
    if (!latest || !matches) {
        appendLog(QStringLiteral("Discarded a superseded subscription response"));
        if (latest && !target && !targetSubscriptionId.isEmpty())
            showSnack(QStringLiteral("目标订阅已删除，已忽略本次刷新结果"), 5000);
        finishQueuedSubscriptionRefresh(batchRefresh, false, QStringLiteral("refresh superseded"));
        return;
    }

    auto failFetch = [&](const QString &reason) {
        const QString detail = reason.isEmpty() ? QStringLiteral("unknown error") : reason;
        appendLog(QStringLiteral("Subscription fetch failed%1: %2")
                      .arg(targetSubscriptionId.isEmpty()
                               ? QString()
                               : QStringLiteral(" (subscription %1)").arg(targetSubscriptionId),
                           detail));
        recordSubscriptionRefreshFailure(targetSubscriptionId, detail);
        showSnack(QStringLiteral("订阅拉取失败：%1").arg(detail), 5000);
        finishQueuedSubscriptionRefresh(batchRefresh, false, detail);
    };

    if (tooLarge) {
        failFetch(QStringLiteral("订阅内容超过 2 MiB 上限"));
        return;
    }
    if (reply->error() != QNetworkReply::NoError) {
        const bool connectedNow = m_conn
                                  && m_conn->state() == ConnectionController::State::Connected;
        const QString detail = QStringLiteral("HTTP %1 (network error %2)")
            .arg(reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt())
            .arg(static_cast<int>(reply->error()));
        if (fetchMode == 2 && !usedProxy && connectedNow) {
            appendLog(QStringLiteral("Direct subscription fetch failed (%1); retrying through the active proxy")
                          .arg(detail));
            fetchSubscription(url, true, fetchMode, targetSubscriptionId, batchRefresh);
            return;
        }
        failFetch(detail);
        return;
    }

    const QByteArray body = reply->readAll();
    if (body.size() > kMaxSubscriptionBodyBytes) {
        failFetch(QStringLiteral("订阅内容超过 2 MiB 上限"));
        return;
    }
    if (body.isEmpty()) {
        failFetch(QStringLiteral("服务器返回 0 字节"));
        return;
    }

    QString decodeErrorCode;
    QString decodeErrorDetail;
    auto parsed = UriParser::parseLines(QString::fromUtf8(body), &decodeErrorCode,
                                       &decodeErrorDetail);
    if (!decodeErrorCode.isEmpty()) {
        failFetch(QStringLiteral("%1 %2").arg(decodeErrorCode, decodeErrorDetail));
        return;
    }
    if (parsed.decodedFromBase64) {
        appendLog(QStringLiteral("Subscription body was base64-encoded and decoded (%1 profiles)")
                      .arg(parsed.nodes.size()));
    }

    QVector<Profile> drafts;
    drafts.reserve(parsed.nodes.size());
    QStringList warnings;
    for (const auto &n : parsed.nodes) {
        drafts.append(n.outcome.profile);
        warnings.append(n.outcome.warnings);
    }
    for (const auto &n : parsed.skipped)
        warnings.append(n.outcome.warnings);
    warnings.removeDuplicates();
    for (const QString &warning : std::as_const(warnings)) {
        appendLog(QStringLiteral("[warn] Subscription parse notice: %1").arg(warning));
    }
    if (drafts.isEmpty()) {
        failFetch(QStringLiteral("响应中没有可识别的有效节点"));
        return;
    }

    const QString refreshTarget = targetSubscriptionId;
    if (refreshTarget.isEmpty())
        m_subName = QUrl(url).host();
    else if (const Subscription *existing = m_store->findSubscription(refreshTarget))
        m_subName = existing->name;

    SubscriptionMeta userInfo;
    userInfo.hasUserInfo = parsed.meta.hasUserInfo;
    userInfo.upload = parsed.meta.upload;
    userInfo.download = parsed.meta.download;
    userInfo.total = parsed.meta.total;
    userInfo.expire = parsed.meta.expire;
    userInfo.title = parsed.meta.title;
    userInfo.updateIntervalHours = parsed.meta.updateIntervalHours;
    const QString subscriptionId = applyImportedProfiles(
        drafts, m_subName, url, &userInfo, refreshTarget);
    if (subscriptionId.isEmpty()) {
        failFetch(QStringLiteral("无法保存订阅节点"));
        return;
    }

    const QVector<Profile> stored = m_store->profilesOf(subscriptionId);
    const int unsupported = std::count_if(stored.cbegin(), stored.cend(),
                                          [](const Profile &p) { return !isKernelSupported(p.protocol); });
    QString message = QStringLiteral("订阅导入完成：%1 个节点（%2 个内核不支持），跳过 %3 行")
                          .arg(stored.size())
                          .arg(unsupported)
                          .arg(parsed.skipped.size());
    if (m_store->truncated())
        message += QStringLiteral("，已截断至 %1 条").arg(ProfileStore::kMaxProfiles);
    if (!warnings.isEmpty())
        message += QStringLiteral("，%1 条解析提示").arg(warnings.size());
    appendLog(QStringLiteral("Subscription import completed: %1 profiles (%2 unsupported), skipped %3 lines%4%5")
                  .arg(stored.size())
                  .arg(unsupported)
                  .arg(parsed.skipped.size())
                  .arg(m_store->truncated()
                           ? QStringLiteral(", truncated to %1").arg(ProfileStore::kMaxProfiles)
                           : QString())
                  .arg(warnings.isEmpty()
                           ? QString()
                           : QStringLiteral(", %1 parse notices").arg(warnings.size())));
    showSnack(warnings.isEmpty()
                  ? QStringLiteral("已导入 %1 个节点").arg(stored.size())
                  : QStringLiteral("已导入 %1 个节点，%2 条解析提示（详见日志）")
                        .arg(stored.size())
                        .arg(warnings.size()),
              5000);
    finishQueuedSubscriptionRefresh(batchRefresh, true);
}

void MainWindow::onStoreChanged()
{
    if (!m_store)
        return;
    if (!m_pendingSwitchProfileId.isEmpty() && !m_store->find(m_pendingSwitchProfileId)) {
        ++m_connectionRequest;
        m_pendingSwitchProfileId.clear();
        m_modeSwitchPending = false;
        showSnack(QStringLiteral("目标节点已不存在"), 4000);
    }
    if (!m_store->find(m_selectedProfileId))
        m_selectedProfileId.clear();
    if (!m_insightProfileId.isEmpty() && !m_store->find(m_insightProfileId))
        clearConnectionInsight();
    if (const Profile *active = connectionProfile()) {
        if (!m_store->find(active->id) && m_conn->state() != ConnectionController::State::Disconnecting) {
            appendLog(QStringLiteral("The active profile was deleted; disconnecting"));
            m_conn->disconnect();
        }
        return;
    }
    refreshProfileSummary();
}

void MainWindow::startConnectionInsight(const Profile *profile)
{
    const int gen = ++m_insightGeneration;
    m_insightRequestGeneration = gen;
    m_insightConnected = true;
    m_insightProfileId = profile ? profile->id : QString();

    m_insightIp.clear();
    m_insightRegion.clear();
    m_insightLocation.clear();
    m_insightIsp.clear();
    m_insightLatency.clear();
    m_nodeGeo = IpGeoLookup::GeoInfo{};

    ++m_routeGeneration;
    m_routeProbeGeneration = m_routeGeneration;
    m_hopGeoGeneration = m_routeGeneration;
    if (m_routeProbe)
        m_routeProbe->cancel();
    if (m_hopGeo)
        m_hopGeo->cancel();
    m_hopDisplays.clear();
    m_hopGeoIndex = 0;
    m_routeTestBusy = false;
    m_hopCountText = QStringLiteral("—");
    m_routeTruncated = false;

    if (m_sheet) {
        m_sheet->clearConnectionInfo();
        m_sheet->setConnectionInfo(QStringLiteral("—"), QStringLiteral("定位中…"));
        m_sheet->setLatencyText(QStringLiteral("—"));
        m_sheet->clearIpDetail();
        m_sheet->setRouteTestBusy(false);
        m_sheet->setShowHopRoute(false);
        m_sheet->clearRouteHops();
        m_sheet->setRouteStatus(QStringLiteral("尚未测试当前线路"));
        m_sheet->setIpBarData(QStringLiteral("—"), QStringLiteral("—"),
                              QStringLiteral("定位中…"), QStringLiteral("—"));
    }
    if (m_map) {
        m_map->setRouteHops({});
        m_map->setShowHopRoute(false);
        m_map->clearRoute();
    }

    updateMapInsight();

    if (profile == nullptr)
        return;

    if (m_latency)
        m_latency->probe(profile->server, profile->port);

    if (!Settings::instance().exitIpLookup()) {
        appendLog(QStringLiteral("Exit IP lookup is disabled; skipping geolocation request"));
        m_insightIp = QStringLiteral("—");
        m_insightRegion = QStringLiteral("—");
        m_insightLocation = QStringLiteral("未查询");
        m_insightIsp = QStringLiteral("—");
        refreshIpPresentation();
        return;
    }

    const Settings &settings = Settings::instance();
    const int localSocksPort =
        (m_conn && m_conn->socksPort() > 0) ? m_conn->socksPort() : settings.socksPort();
    if (m_geo) {
        m_geo->setSocksProxy(QStringLiteral("127.0.0.1"),
                             static_cast<quint16>(localSocksPort));
    }
    switch (settings.geoMode()) {
    case Settings::GeoMode::Online:
        if (settings.geoQueryConsented()) {
            if (m_geo)
                m_geo->lookupExit();
            if (settings.captureMode() == Settings::kCaptureModeLocalOnly
                && m_userLocation && !m_userLocation->isBusy()) {
                m_userLocation->query();
            }
        } else {
            appendLog(QStringLiteral("Online geolocation is not authorized; skipping exit IP lookup"));
            m_insightIp = QStringLiteral("—");
            m_insightRegion = QStringLiteral("—");
            m_insightLocation = QStringLiteral("未授权");
            m_insightIsp = QStringLiteral("—");
            refreshIpPresentation();
            updateMapInsight();
        }
        break;
    case Settings::GeoMode::Offline: {
        if (!m_offlineGeo)
            m_offlineGeo = new OfflineGeoDb;
        bool loaded = m_offlineGeo->loaded();
        if (!loaded) {
            QString geoError;
            QString csvPath = settings.geoipCsvPath().trimmed();
            if (csvPath.isEmpty() || !QFileInfo::exists(csvPath))
                csvPath = Paths::geoipCsvFile();
            if (QFileInfo::exists(csvPath))
                loaded = m_offlineGeo->load(csvPath, &geoError);
            if (!loaded) {
                const QString datPath = Paths::dataDir() + QStringLiteral("/geoip.dat");
                if (QFileInfo::exists(datPath))
                    loaded = m_offlineGeo->loadGeoipDat(datPath, &geoError);
            }
            if (!loaded)
                appendLog(QStringLiteral("Offline GeoIP database unavailable (%1)")
                              .arg(geoError.isEmpty()
                                       ? QStringLiteral("CSV or geoip.dat not found")
                                       : geoError));
        }
        if (!loaded) {
            m_insightIp = QStringLiteral("—");
            m_insightRegion = QStringLiteral("—");
            m_insightLocation = QStringLiteral("未知");
            m_insightIsp = QStringLiteral("—");
            refreshIpPresentation();
            updateMapInsight();
            break;
        }

        const int gen = m_insightRequestGeneration;
        QHostInfo::lookupHost(profile->server, this, [this, gen](const QHostInfo &info) {
            if (!m_insightConnected || m_insightRequestGeneration != gen)
                return;
            if (info.error() != QHostInfo::NoError || info.addresses().isEmpty()) {
                appendLog(QStringLiteral("Offline geolocation failed: could not resolve the node hostname"));
                return;
            }
            QHostAddress address = info.addresses().first();
            for (const QHostAddress &candidate : info.addresses()) {
                if (candidate.protocol() == QAbstractSocket::IPv4Protocol) {
                    address = candidate;
                    break;
                }
            }
            m_insightIp = address.toString();
            const OfflineGeoDb::Lookup result =
                m_offlineGeo ? m_offlineGeo->lookup(address) : OfflineGeoDb::Lookup{};
            if (result.ok) {
                m_insightRegion = result.regionCode;
                m_insightLocation = result.countryName;
                m_insightIsp = QStringLiteral("离线库");
                appendLog(QStringLiteral("Node IP: %1 (offline database: %2 %3)")
                              .arg(m_insightIp, result.regionCode, result.countryName));
            } else {
                m_insightRegion = QStringLiteral("—");
                m_insightLocation = QStringLiteral("未知");
                m_insightIsp = QStringLiteral("—");
                appendLog(QStringLiteral("Node IP: %1 (address not in the offline database)").arg(m_insightIp));
            }
            refreshIpPresentation();
            updateMapInsight();
        });
        break;
    }
    }
}

void MainWindow::clearConnectionInsight()
{
    ++m_insightGeneration;
    m_insightRequestGeneration = 0;
    m_insightConnected = false;
    m_insightProfileId.clear();

    if (m_geo)
        m_geo->cancel();
    if (m_latency)
        m_latency->cancel();

    m_insightIp.clear();
    m_insightRegion.clear();
    m_insightLocation.clear();
    m_insightIsp.clear();
    m_insightLatency.clear();
    m_nodeGeo = IpGeoLookup::GeoInfo{};

    ++m_routeGeneration;
    m_routeProbeGeneration = m_routeGeneration;
    m_hopGeoGeneration = m_routeGeneration;
    if (m_routeProbe)
        m_routeProbe->cancel();
    if (m_hopGeo)
        m_hopGeo->cancel();
    m_hopDisplays.clear();
    m_hopGeoIndex = 0;
    m_routeTestBusy = false;
    m_hopCountText = QStringLiteral("—");
    m_routeTruncated = false;

    if (m_sheet) {
        m_sheet->clearConnectionInfo();
        m_sheet->setLatencyText(QStringLiteral("—"));
        m_sheet->setIpBarData(QStringLiteral("—"), QStringLiteral("—"),
                              QStringLiteral("本地直连"), QStringLiteral("—"));
        m_sheet->setExitInfo(QStringLiteral("—"), QStringLiteral("—"), geoModeName());
        m_sheet->clearIpDetail();
        m_sheet->clearRouteHops();
        m_sheet->setRouteTestBusy(false);
        m_sheet->setRouteStatus(QStringLiteral("尚未测试当前线路"));
        m_sheet->setShowHopRoute(false);
    }
    if (m_map) {
        m_map->setRouteHops({});
        m_map->setShowHopRoute(false);
        m_map->clearRoute();
        m_map->clearMarker();
        m_map->setMarkerActive(false);
    }
    if (m_pane)
        m_pane->setExitSummary(QStringLiteral("本地直连"));

    updateSheetRuntime();
    updateSheetDetail(currentProfile());
}

void MainWindow::requestLocalOrigin()
{
    if (m_conn) {
        const auto state = m_conn->state();
        if (state != ConnectionController::State::Disconnected
            && state != ConnectionController::State::Failed) {
            return;
        }
    }
    const Settings &s = Settings::instance();
    if (!s.exitIpLookup() || s.geoMode() != Settings::GeoMode::Online
        || !s.geoQueryConsented()) {
        return;
    }
    if (m_userLocation && !m_userLocation->isBusy())
        m_userLocation->query();
}

void MainWindow::refreshIpPresentation()
{
    if (!m_sheet)
        return;

    if (!m_insightConnected) {
        m_sheet->clearConnectionInfo();
        m_sheet->setLatencyText(QStringLiteral("—"));
        m_sheet->setIpBarData(QStringLiteral("—"), QStringLiteral("—"),
                              QStringLiteral("本地直连"), QStringLiteral("—"));
        m_sheet->setExitInfo(QStringLiteral("—"), QStringLiteral("—"), geoModeName());
        m_sheet->clearIpDetail();
        updateSheetRuntime();
        if (m_pane)
            m_pane->setExitSummary(QStringLiteral("本地直连"));
        return;
    }

    const QString ip = m_insightIp.isEmpty() ? QStringLiteral("—") : m_insightIp;
    const QString region = m_insightRegion.isEmpty() ? QStringLiteral("定位中…")
                                                      : m_insightRegion;
    const QString location = m_insightLocation.isEmpty() ? QStringLiteral("定位中…")
                                                         : m_insightLocation;
    const QString isp = m_insightIsp.isEmpty() ? QStringLiteral("—") : m_insightIsp;
    const QString latency = m_insightLatency.isEmpty() ? QStringLiteral("—")
                                                       : m_insightLatency;

    m_sheet->setConnectionInfo(m_insightIp, region);
    m_sheet->setLatencyText(m_insightLatency);
    m_sheet->setIpBarData(region, ip, location, latency);
    m_sheet->setExitInfo(ip, location, geoModeName());
    m_sheet->setIpDetailData(ip, location, isp, latency, m_hopCountText);
    updateSheetDetail(currentProfile());
    updateSheetRuntime();
    if (m_pane) {
        m_pane->setExitSummary(QStringLiteral("出口：%1%2")
                                   .arg(ip)
                                   .arg(region.isEmpty() || region == QStringLiteral("—")
                                            ? QString()
                                            : QStringLiteral(" · %1").arg(region)));
    }
    if (m_nav) {
        m_nav->setStatusText(m_insightLatency.isEmpty()
                                 ? QStringLiteral("已连接")
                                 : QStringLiteral("已连接 · %1").arg(m_insightLatency));
    }
}

void MainWindow::reprobeExitIp()
{
    const bool connected = m_conn
                           && m_conn->state() == ConnectionController::State::Connected;
    if (connected && connectionProfile()) {
        appendLog(QStringLiteral("Manually re-probing the exit IP..."));
        startConnectionInsight(connectionProfile());
    } else {
        showSnack(QStringLiteral("未连接，当前为本地直连"), 3000);
    }
}

void MainWindow::updateMapInsight()
{
    if (!m_insightConnected || !m_map)
        return;

    QPointF destination;
    QString destinationLabel;
    bool destinationValid = false;
    QString destinationCode;
    if (m_nodeGeo.ok && validGeoPoint(m_nodeGeo.lon, m_nodeGeo.lat)) {
        destination = QPointF(m_nodeGeo.lon, m_nodeGeo.lat);
        destinationLabel = joinNonEmpty({m_nodeGeo.city, m_nodeGeo.region, m_nodeGeo.country});
        destinationCode = m_nodeGeo.countryCode;
        destinationValid = true;
    }
    const QString markerFlag = countryFlag(destinationCode);
    if (!markerFlag.isEmpty())
        destinationLabel = markerFlag + QLatin1Char(' ') + destinationLabel;
    if (!m_insightLatency.isEmpty() && m_insightLatency != QStringLiteral("—"))
        destinationLabel += QStringLiteral(" · %1").arg(m_insightLatency);

    if (destinationValid) {
        m_map->setMarker(destination, destinationLabel);
        m_map->setMarkerActive(true);
        m_map->setRoutePreview(false);
        m_map->centerOn(destination.x(), destination.y());
    } else {
        m_map->clearMarker();
    }

    if (destinationValid && m_hasOrigin
        && validGeoPoint(m_originLonLat.x(), m_originLonLat.y())) {
        m_map->setRouteEndpoints(m_originLonLat, QStringLiteral("本机"),
                                 destination, destinationLabel);
    } else if (m_map->showHopRoute()) {
        const QPointF invalid(qQNaN(), qQNaN());
        m_map->setRouteEndpoints(invalid, QString(), invalid, QString());
    } else {
        m_map->clearRoute();
    }
}

void MainWindow::startRouteTest()
{
    if (!m_sheet)
        return;

    const bool connectedNow = m_insightConnected && m_connected && m_conn
                              && m_conn->state() == ConnectionController::State::Connected;
    if (!connectedNow) {
        m_sheet->setRouteStatus(QStringLiteral("请先连接节点"), true);
        return;
    }

    const Profile *p = connectionProfile();
    if (!p)
        p = currentProfile();
    if (!p) {
        m_sheet->setRouteStatus(QStringLiteral("请先选择节点"), true);
        return;
    }

    ++m_routeGeneration;
    m_routeProbeGeneration = m_routeGeneration;
    m_hopGeoGeneration = m_routeGeneration;
    if (m_hopGeo)
        m_hopGeo->cancel();

    m_hopDisplays.clear();
    m_hopGeoIndex = 0;
    m_routeTestBusy = true;
    m_hopCountText = QStringLiteral("—");
    m_routeTruncated = false;

    m_sheet->clearRouteHops();
    m_sheet->setRouteStatus(QStringLiteral("正在测试线路…"));
    m_sheet->setRouteTestBusy(true);
    if (m_map) {
        m_map->setRouteHops({});
        m_map->setShowHopRoute(false);
    }
    refreshIpPresentation();

    appendLog(QStringLiteral("Starting route test: %1").arg(p->server));
    const Settings &settings = Settings::instance();
    const int localSocksPort =
        (m_conn && m_conn->socksPort() > 0) ? m_conn->socksPort() : settings.socksPort();
    if (m_hopGeo) {
        m_hopGeo->setSocksProxy(QStringLiteral("127.0.0.1"),
                                static_cast<quint16>(localSocksPort));
    }
    if (m_routeProbe) {
        m_routeProbe->start(p->server, RouteProbe::defaultRouteInterface());
    }
}

void MainWindow::resolveNextHopGeo()
{
    if (!m_routeTestBusy || !m_hopGeo)
        return;

    while (m_hopGeoIndex < m_hopDisplays.size()) {
        const HopDisplay &hop = m_hopDisplays.at(m_hopGeoIndex);
        if (hop.hasReply && !hop.address.isEmpty()) {
            if (isPrivateOrReservedAddress(hop.address)) {
                m_hopDisplays[m_hopGeoIndex].location = QStringLiteral("本地网络");
                ++m_hopGeoIndex;
                continue;
            }
            m_hopGeoGeneration = m_routeGeneration;
            m_hopGeo->lookup(hop.address);
            return;
        }
        ++m_hopGeoIndex;
    }
    finishHopGeolocation();
}

void MainWindow::finishHopGeolocation()
{
    m_routeTestBusy = false;
    if (!m_sheet)
        return;

    m_sheet->setRouteTestBusy(false);

    QVector<BottomSheet::RouteHopView> views;
    views.reserve(m_hopDisplays.size());
    for (const HopDisplay &hop : m_hopDisplays) {
        BottomSheet::RouteHopView view;
        view.ttl = hop.ttl;
        view.address = hop.address;
        view.rttText = hop.rttText;
        view.hasReply = hop.hasReply;
        if (!hop.hasReply) {
            view.location = QStringLiteral("无应答");
        } else if (hop.geoOk) {
            view.location = hop.location.isEmpty() ? QStringLiteral("未知") : hop.location;
        } else {
            view.location = QStringLiteral("未知");
        }
        views.append(view);
    }
    m_sheet->setRouteHops(views);

    QString status = QStringLiteral("线路测试完成（%1）").arg(m_hopCountText);
    if (m_routeTruncated)
        status += QStringLiteral("（部分结果）");
    m_sheet->setRouteStatus(status, false);

    refreshIpPresentation();

    if (m_sheet->showHopRoute() && !applyHopRouteToMap()) {
        m_sheet->setShowHopRoute(false);
        m_sheet->setRouteStatus(status + QStringLiteral("；可用跳点不足以绘制连线"), false);
    }
}

bool MainWindow::applyHopRouteToMap()
{
    if (!m_map)
        return false;

    QVector<MapView::RoutePoint> points;
    points.reserve(m_hopDisplays.size() + 1);
    int validCount = 0;

    if (m_hasOrigin && validGeoPoint(m_originLonLat.x(), m_originLonLat.y())) {
        MapView::RoutePoint origin;
        origin.lon = m_originLonLat.x();
        origin.lat = m_originLonLat.y();
        origin.label = QStringLiteral("本机");
        origin.valid = true;
        points.append(origin);
        ++validCount;
    }

    for (const HopDisplay &hop : m_hopDisplays) {
        MapView::RoutePoint point;
        point.lon = hop.lon;
        point.lat = hop.lat;
        point.ip = hop.address;
        point.label = hop.location.isEmpty() ? hop.address : hop.location;
        point.valid = hop.hasReply && hop.geoOk && validGeoPoint(hop.lon, hop.lat);
        if (point.valid)
            ++validCount;
        points.append(point);
    }

    if (validCount < 2)
        return false;

    m_map->setRouteHops(points);
    m_map->setShowHopRoute(true);
    return true;
}

void MainWindow::onProfileSelected(const QString &profileId)
{
    m_selectedProfileId = profileId;

    if (connectionProfile()) {
        syncQuickSwitchSelection();
        return;
    }
    refreshProfileSummary();
}

void MainWindow::refreshProfileSummary()
{
    const Profile *p = currentProfile();
    if (!p) {
        if (m_sheet) {
            m_sheet->setSummaryText(QStringLiteral("未选择节点"));
            m_sheet->setSummaryDetail(QString());
            m_sheet->setProtocolText(QString());
            m_sheet->setSummaryRegion(QString());
        }
        updateSheetDetail(nullptr);
        if (m_map) {
            m_map->clearRoute();
            m_map->setRouteHops({});
            m_map->setShowHopRoute(false);
            m_map->clearMarker();
        }
        if (m_sheet) {
            m_sheet->setShowHopRoute(false);
            m_sheet->clearRouteHops();
        }
        syncQuickSwitchSelection();
        return;
    }

    m_sheet->setSummaryText(p->name);
    m_sheet->setProtocolText(protocolDisplayName(p->protocol));
    {
        QString latency;
        if (m_connected && m_conn && m_conn->activeProfileId() == p->id)
            latency = m_insightLatency;
        else if (p->latencyMs.isValid() && p->latencyMs.toInt() >= 0)
            latency = QStringLiteral("%1 ms").arg(p->latencyMs.toInt());
        if (latency.isEmpty() || latency == QStringLiteral("—"))
            latency = QStringLiteral("—");
        m_sheet->setSummaryDetail(QStringLiteral("%1 · %2 · %3")
                                      .arg(transportName(p->transport),
                                           normalizedSecurityLabel(p->security), latency));
    }
    updateSheetDetail(p);

    // Geolocation comes only from the real exit IP or the offline GeoIP
    // database; node names are never used to guess a location.
    m_sheet->setSummaryText(p->name);
    const bool sameConnectedProfile =
        m_connected && m_conn && m_conn->activeProfileId() == p->id && m_nodeGeo.ok;
    m_sheet->setSummaryRegion(sameConnectedProfile ? m_nodeGeo.countryCode : QString());

    if (sameConnectedProfile) {
        updateMapInsight();
    } else {
        if (m_map) {
            m_map->clearRoute();
            m_map->setRouteHops({});
            m_map->setShowHopRoute(false);
            m_map->clearMarker();
        }
        if (m_sheet) {
            m_sheet->setShowHopRoute(false);
            m_sheet->clearRouteHops();
        }
    }

    syncQuickSwitchSelection();
}

void MainWindow::refreshSubscriptionById(const QString &subscriptionId)
{
    refreshSubscriptionByIdInternal(subscriptionId, false);
}

void MainWindow::refreshSubscriptionByIdInternal(const QString &subscriptionId, bool batchRefresh)
{
    if (!m_store) {
        finishQueuedSubscriptionRefresh(batchRefresh, false,
                                        QStringLiteral("profile store unavailable"));
        return;
    }
    if (!batchRefresh && m_subscriptionRefreshActive) {
        appendLog(QStringLiteral("Subscription update already in progress"));
        showSnack(QStringLiteral("订阅更新已在进行中"), 3000);
        return;
    }
    const Subscription *sub = m_store->findSubscription(subscriptionId);
    if (!sub) {
        const QString reason =
            QStringLiteral("This group has no subscription URL and cannot be refreshed; "
                           "manually added profiles must be removed and re-added");
        appendLog(reason);
        showSnack(QStringLiteral("这一组没有订阅地址，无法刷新"), 5000);
        finishQueuedSubscriptionRefresh(batchRefresh, false, reason);
        return;
    }
    if (sub->url.trimmed().isEmpty()) {
        const QString reason = QStringLiteral("Subscription \"%1\" has no saved URL; skipping")
                                   .arg(sub->name);
        appendLog(reason);
        recordSubscriptionRefreshFailure(subscriptionId, reason);
        finishQueuedSubscriptionRefresh(batchRefresh, false, reason);
        return;
    }

    const QString url = sub->url;
    const QString name = sub->name;

    m_subName = name;
    appendLog(QStringLiteral("Refreshing subscription \"%1\": %2")
                  .arg(name, Redact::subscriptionUrl(url)));
    startSubscriptionFetchForTarget(url, subscriptionId, batchRefresh);
}

void MainWindow::refreshAllSubscriptions()
{
    if (!m_store)
        return;
    if (m_subscriptionRefreshActive) {
        showSnack(QStringLiteral("订阅更新已在进行中"), 3000);
        return;
    }
    QStringList ids;
    for (const Subscription &sub : m_store->subscriptions()) {
        if (sub.enabled && !sub.url.trimmed().isEmpty())
            ids.append(sub.id);
    }
    if (ids.isEmpty()) {
        showSnack(QStringLiteral("没有启用中的订阅可更新"), 4000);
        return;
    }
    m_subscriptionRefreshQueue = ids;
    m_subscriptionRefreshActive = true;
    m_subscriptionRefreshSuccess = 0;
    m_subscriptionRefreshFailed = 0;
    m_subscriptionRefreshLastError.clear();
    appendLog(QStringLiteral("Starting update of all subscriptions (%1)").arg(ids.size()));
    startNextQueuedSubscriptionRefresh();
}

void MainWindow::startNextQueuedSubscriptionRefresh()
{
    if (!m_subscriptionRefreshActive)
        return;
    if (m_subscriptionRefreshQueue.isEmpty()) {
        m_subscriptionRefreshActive = false;
        const int total = m_subscriptionRefreshSuccess + m_subscriptionRefreshFailed;
        if (m_subscriptionRefreshFailed == 0) {
            appendLog(QStringLiteral("All subscriptions updated (%1 succeeded)").arg(total));
            showSnack(QStringLiteral("全部订阅更新完成（%1 个）").arg(total), 4000);
        } else {
            appendLog(QStringLiteral("Subscription update finished: %1 succeeded, %2 failed%3")
                          .arg(m_subscriptionRefreshSuccess)
                          .arg(m_subscriptionRefreshFailed)
                          .arg(m_subscriptionRefreshLastError.isEmpty()
                                   ? QString()
                                   : QStringLiteral(" (last error: %1)")
                                         .arg(m_subscriptionRefreshLastError)));
            showSnack(QStringLiteral("订阅更新完成：成功 %1，失败 %2（详见日志）")
                          .arg(m_subscriptionRefreshSuccess)
                          .arg(m_subscriptionRefreshFailed),
                      6000);
        }
        return;
    }
    const QString id = m_subscriptionRefreshQueue.takeFirst();
    if (!m_store || !m_store->findSubscription(id)) {
        ++m_subscriptionRefreshFailed;
        m_subscriptionRefreshLastError = QStringLiteral("subscription was removed");
        QTimer::singleShot(0, this, &MainWindow::startNextQueuedSubscriptionRefresh);
        return;
    }
    refreshSubscriptionByIdInternal(id, true);
}

void MainWindow::finishQueuedSubscriptionRefresh(bool batchRefresh, bool ok,
                                                 const QString &error)
{
    if (batchRefresh) {
        if (ok) {
            ++m_subscriptionRefreshSuccess;
        } else {
            ++m_subscriptionRefreshFailed;
            if (!error.isEmpty())
                m_subscriptionRefreshLastError = error;
        }
    }
    if (!batchRefresh || !m_subscriptionRefreshActive)
        return;
    QTimer::singleShot(0, this, &MainWindow::startNextQueuedSubscriptionRefresh);
}

void MainWindow::checkSubscriptionAutoRefresh(bool startup)
{
    if (!m_store || m_subscriptionRefreshActive)
        return;
    const QDateTime now = QDateTime::currentDateTimeUtc();
    QStringList due;
    for (const Subscription &sub : m_store->subscriptions()) {
        if (!sub.enabled || sub.url.trimmed().isEmpty()
            || m_latestSubscriptionRequests.contains(ProfileStore::normalizeUrl(sub.url)))
            continue;
        const int hours = sub.userInfo.updateIntervalHours;
        if (hours == -1) {
            if (startup)
                due.append(sub.id);
            continue;
        }
        if (hours <= 0)
            continue;
        if (!sub.lastRefreshAt.isValid()
            || sub.lastRefreshAt.secsTo(now) >= static_cast<qint64>(hours) * 3600) {
            due.append(sub.id);
        }
    }
    if (due.isEmpty())
        return;
    m_subscriptionRefreshQueue = due;
    m_subscriptionRefreshActive = true;
    m_subscriptionRefreshSuccess = 0;
    m_subscriptionRefreshFailed = 0;
    m_subscriptionRefreshLastError.clear();
    appendLog(QStringLiteral("Auto-updating subscriptions (%1 due)").arg(due.size()));
    startNextQueuedSubscriptionRefresh();
}

const Profile *MainWindow::currentProfile() const
{
    if (!m_store)
        return nullptr;

    if (const auto *active = connectionProfile())
        return active;
    return m_store->find(m_selectedProfileId);
}

void MainWindow::onConnectionStateChanged(int state)
{
    using S = ConnectionController::State;
    if (m_profilesPage)
        m_profilesPage->refreshConnectionState();
    switch (static_cast<S>(state)) {
    case S::Connecting:
        m_statusText->setText(QStringLiteral("连接中…"));
        m_sessionStartedAt = QDateTime();
        m_sessionDownBytes = 0;
        m_sessionUpBytes = 0;
        m_sessionTrafficKnown = false;
        updateSessionLabels();
        if (m_startButton) {
            m_startButton->setEnabled(true);
            m_startButton->setText(QStringLiteral("取消连接"));
            m_startButton->setLoading(true);
            m_startButton->setToolTip(QStringLiteral("点击取消连接"));
        }
        if (m_nav)
            m_nav->setStatusText(QStringLiteral("连接中…"));
        clearConnectionInsight();
        refreshProfileSummary();
        setStatusDotPhase(DotPhase::Pending);
        setStatusPulse(true);
        if (m_statusDot)
            m_statusDot->setToolTip(QStringLiteral("连接中…"));
        break;
    case S::Connected: {
        setRunningState(true);
        m_statusText->setText(QStringLiteral("已连接"));
        appendLog(QStringLiteral("Connected (local proxy 127.0.0.1:%1 / :%2)")
                      .arg(m_conn->socksPort()).arg(m_conn->httpPort()));
        if (const auto *active = connectionProfile()) {
            auto &settings = Settings::instance();
            if (settings.lastProfileId() != active->id) {
                const QString previous = settings.lastProfileId();
                settings.setLastProfileId(active->id);
                if (!settings.save()) {
                    settings.setLastProfileId(previous);
                    showSnack(settings.lastError(), 6000);
                }
            }
            refreshProfileSummary();
        }
        const Profile *p = connectionProfile();
        if (!p)
            p = currentProfile();
        startConnectionInsight(p);
        setStatusPulse(false);
        resetSessionStats();
        startSessionTimer();
        const int connectedCaptureMode = m_conn
            ? qBound(0, m_conn->captureMode(), Settings::kCaptureModeCount - 1)
            : qBound(0, Settings::instance().captureMode(),
                     Settings::kCaptureModeCount - 1);
        if (isPrivilegedCaptureMode(connectedCaptureMode) && m_systemProxy
            && m_systemProxy->active()) {
            appendLog(QStringLiteral("Transparent capture is active; restoring system proxy settings immediately to avoid stacking"));
            disableSystemProxy(false);
        }
        refreshCaptureStatusUi();
        break;
    }
    case S::Disconnecting:
        m_statusText->setText(QStringLiteral("断开中…"));
        setConnectButtonBusy(QStringLiteral("断开中…"));
        if (m_nav)
            m_nav->setStatusText(QStringLiteral("断开中…"));
        if (m_sessionTimer)
            m_sessionTimer->stop();
        updateSessionLabels();
        clearConnectionInsight();
        setStatusDotPhase(DotPhase::Pending);
        setStatusPulse(true);
        if (m_statusDot)
            m_statusDot->setToolTip(QStringLiteral("断开中…"));
        break;
    case S::Disconnected:
        setRunningState(false);
        m_statusText->setText(QStringLiteral("已停止"));
        setStatusPulse(false);
        if (m_sessionTimer)
            m_sessionTimer->stop();
        updateSessionLabels();
        disableSystemProxy(false);
        clearConnectionInsight();
        refreshProfileSummary();
        if (!m_pendingSwitchProfileId.isEmpty()) {
            QTimer::singleShot(0, this, [this, request = m_connectionRequest] {
                if (m_quitting || request != m_connectionRequest
                    || m_conn->state() != ConnectionController::State::Disconnected)
                    return;
                const QString target = std::exchange(m_pendingSwitchProfileId, {});
                m_modeSwitchPending = false;
                startProfile(target);
            });
        } else {
            requestLocalOrigin();
        }
        break;
    case S::Failed:
        setRunningState(false);
        m_statusText->setText(QStringLiteral("连接失败"));
        if (m_sessionTimer)
            m_sessionTimer->stop();
        updateSessionLabels();
        disableSystemProxy(false);
        ++m_connectionRequest;
        m_pendingSwitchProfileId.clear();
        if (std::exchange(m_modeSwitchPending, false)) {
            appendLog(QStringLiteral("Rollback failed; automatic mode switch cancelled"));
            showSnack(QStringLiteral("旧接管回滚失败，未切换到新模式"), 7000);
        }
        setStatusDotPhase(DotPhase::Failed);
        setStatusPulse(false);
        if (m_nav)
            m_nav->setStatusText(QStringLiteral("连接失败"));
        if (m_statusDot)
            m_statusDot->setToolTip(QStringLiteral("连接失败"));
        clearConnectionInsight();
        refreshProfileSummary();
        requestLocalOrigin();
        break;
    }
    rebuildTrayMenus();
    updateTrayIcon();
}

void MainWindow::onConnectionLog(const QString &line)
{
    const QString lower = line.toLower();
    if (line.contains(QStringLiteral("[ERROR]")) || lower.contains(QStringLiteral("error"))
        || lower.contains(QStringLiteral("failed"))) {
        AppLog::instance().error(line);
    } else if (line.contains(QStringLiteral("[WARN")) || lower.contains(QStringLiteral("warn"))) {
        AppLog::instance().warn(line);
    } else {
        AppLog::instance().info(line);
    }
}

void MainWindow::onConnectionError(const QString &message, const QString &code)
{
    const QString detail = message.trimmed().isEmpty() ? code : message.trimmed();
    if (code == QLatin1String("XE-CAPTURE-ROLLBACK-064")) {
        appendLog(QStringLiteral(
            "Capture rollback failed; dirty state may remain. Offering residual cleanup action"));
        showSnack(
            QStringLiteral("接管规则回滚失败，可能有残留规则。请点击「清理残留」重试；"
                           "若仍失败，请检查 xraya-captured.service 与 nft/ip rule 残留。"),
            15000, QStringLiteral("清理残留"), [this] {
                appendLog(QStringLiteral("Retrying residual capture cleanup from user action"));
                if (m_conn)
                    m_conn->cleanupCaptureResidualAsync();
            });
        return;
    }
    if (code == QLatin1String("XE-CAPTURE-HELPER-061")) {
        showSnack(QStringLiteral("接管助手不可用：%1。请确认 xraya-captured.socket 已启用，"
                                 "必要时重新安装或重启接管服务。")
                      .arg(detail),
                  10000);
        return;
    }
    if (code == QLatin1String("XE-CAPTURE-APPLY-063")) {
        showSnack(QStringLiteral("应用接管规则失败：%1（请检查 nft/iptables 与内核模块状态）")
                      .arg(detail),
                  10000);
        return;
    }
    showSnack(detail, 10000);
}
