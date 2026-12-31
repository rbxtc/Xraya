
#include "StatsPoller.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>
#include <QProcess>
#include <QTimer>

#include <cmath>
#include <limits>

namespace {

qint64 addClamped(qint64 left, qint64 right)
{
    constexpr qint64 kMax = std::numeric_limits<qint64>::max();
    if (right > kMax - left)
        return kMax;
    return left + right;
}

qint64 scaledRate(qint64 deltaBytes, qint64 elapsedMs)
{
    if (deltaBytes <= 0 || elapsedMs <= 0)
        return 0;
    constexpr qint64 kMax = std::numeric_limits<qint64>::max();
    const long double rate = static_cast<long double>(deltaBytes) * 1000.0L
                             / static_cast<long double>(elapsedMs);
    if (rate >= static_cast<long double>(kMax))
        return kMax;
    return static_cast<qint64>(rate);
}

} // namespace

StatsPoller::StatsPoller(QObject *parent)
    : QObject(parent)
{
    m_timer = new QTimer(this);
    m_timer->setInterval(kDefaultIntervalMs);
    connect(m_timer, &QTimer::timeout, this, &StatsPoller::tick);

    m_watchdog = new QTimer(this);
    m_watchdog->setSingleShot(true);
    m_watchdog->setInterval(kQueryTimeoutMs);
    connect(m_watchdog, &QTimer::timeout, this, [this]() {
        if (m_process != nullptr && m_process->state() != QProcess::NotRunning) {
            m_process->kill();
        }
    });
}

StatsPoller::~StatsPoller()
{
    stop();
}

bool StatsPoller::isRunning() const
{
    return m_timer->isActive();
}

void StatsPoller::start(const QString &corePath, int apiPort)
{
    stop();
    m_corePath = corePath;
    m_apiPort = apiPort;
    m_hasBaseline = false;
    m_lastUplink = 0;
    m_lastDownlink = 0;

    m_timer->start();
    tick();
}

void StatsPoller::stop()
{
    if (m_timer != nullptr) {
        m_timer->stop();
    }
    if (m_watchdog != nullptr) {
        m_watchdog->stop();
    }

    QProcess *proc = m_process;
    m_process = nullptr;
    m_inFlight = false;
    m_hasBaseline = false;

    if (proc != nullptr) {
        if (proc->state() != QProcess::NotRunning) {
            proc->kill();
            proc->waitForFinished(200);
        }
        proc->deleteLater();
    }
}

void StatsPoller::tick()
{
    if (m_corePath.trimmed().isEmpty() || m_apiPort < 1 || m_apiPort > 65535) {
        failWith(QStringLiteral("内核路径或 API 端口无效"));
        return;
    }
    if (m_inFlight) {
        return;
    }

    m_inFlight = true;
    m_process = new QProcess(this);
    m_process->setProcessChannelMode(QProcess::MergedChannels);

    connect(m_process, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished),
            this, [this](int, QProcess::ExitStatus) { onProcessFinished(); });
    connect(m_process, &QProcess::errorOccurred, this, [this](QProcess::ProcessError) {
        if (m_inFlight) {
            onProcessFinished();
        }
    });

    m_process->start(m_corePath,
                     {QStringLiteral("api"), QStringLiteral("statsquery"),
                      QStringLiteral("--server=127.0.0.1:%1").arg(m_apiPort)});

    m_watchdog->start();
}

void StatsPoller::onProcessFinished()
{
    if (m_process == nullptr || !m_inFlight) {
        return;
    }
    m_inFlight = false;
    m_watchdog->stop();

    const QByteArray output = m_process->readAll();
    const int exitCode = m_process->exitCode();
    m_process->deleteLater();
    m_process = nullptr;

    if (exitCode != 0) {
        QString text = QString::fromUtf8(output).trimmed();
        if (text.isEmpty()) {
            text = QStringLiteral("退出码 %1").arg(exitCode);
        }
        failWith(text.left(200));
        return;
    }

    qint64 upTotal = 0;
    qint64 downTotal = 0;
    if (!parseStatsJson(output, &upTotal, &downTotal)) {
        failWith(QStringLiteral("统计输出无法解析"));
        return;
    }

    if (!m_hasBaseline) {
        m_hasBaseline = true;
        m_lastUplink = upTotal;
        m_lastDownlink = downTotal;
        m_sinceLastSample.start();
        emit sampled(0, 0, true);
        return;
    }

    const qint64 elapsedMs = m_sinceLastSample.elapsed();
    if (elapsedMs < 500) {
        return;
    }

    const qint64 upDelta = upTotal - m_lastUplink;
    const qint64 downDelta = downTotal - m_lastDownlink;
    m_lastUplink = upTotal;
    m_lastDownlink = downTotal;
    m_sinceLastSample.start();

    const qint64 upBps = scaledRate(upDelta, elapsedMs);
    const qint64 downBps = scaledRate(downDelta, elapsedMs);
    emit sampled(upBps, downBps, false);
}

void StatsPoller::failWith(const QString &reason)
{
    emit unavailable(reason);
}

bool StatsPoller::parseStatsJson(const QByteArray &json, qint64 *uplink, qint64 *downlink)
{
    QJsonParseError error{};
    const QJsonDocument doc = QJsonDocument::fromJson(json, &error);
    if (error.error != QJsonParseError::NoError || !doc.isObject()) {
        return false;
    }
    const QJsonValue statValue = doc.object().value(QStringLiteral("stat"));
    if (!statValue.isArray()) {
        return false;
    }

    qint64 up = 0;
    qint64 down = 0;
    bool sawAny = false;

    for (const QJsonValue &item : statValue.toArray()) {
        if (!item.isObject()) {
            continue;
        }
        const QJsonObject entry = item.toObject();
        const QString name = entry.value(QStringLiteral("name")).toString();
        if (name.isEmpty()) {
            continue;
        }
        const QJsonValue value = entry.value(QStringLiteral("value"));
        if (!value.isDouble()) {
            continue;
        }
        const double raw = value.toDouble();
        constexpr double kMaxAsDouble =
            static_cast<double>(std::numeric_limits<qint64>::max());
        if (!std::isfinite(raw) || raw < 0.0 || raw >= kMaxAsDouble)
            continue;
        const qint64 bytes = static_cast<qint64>(raw);

        const QStringList parts = name.split(QStringLiteral(">>>"));
        if (parts.size() != 4) {
            continue;
        }
        if (parts.at(0) != QLatin1String("inbound")) {
            continue;
        }
        if (parts.at(1) == QLatin1String("api-in")) {
            continue;
        }
        if (parts.at(2) != QLatin1String("traffic")) {
            continue;
        }
        if (parts.at(3) == QLatin1String("uplink")) {
            up = addClamped(up, bytes);
            sawAny = true;
        } else if (parts.at(3) == QLatin1String("downlink")) {
            down = addClamped(down, bytes);
            sawAny = true;
        }
    }

    if (!sawAny) {
        return false;
    }
    if (uplink != nullptr) {
        *uplink = up;
    }
    if (downlink != nullptr) {
        *downlink = down;
    }
    return true;
}
