#include "StatsPoller.h"

#include "test_registry.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QtTest>

#include <limits>

namespace {

QByteArray statsJson(const QJsonArray &entries)
{
    QJsonObject root;
    root.insert(QStringLiteral("stat"), entries);
    return QJsonDocument(root).toJson(QJsonDocument::Compact);
}

QJsonObject statEntry(const QString &direction, double value)
{
    QJsonObject entry;
    entry.insert(QStringLiteral("name"),
                 QStringLiteral("inbound>>>socks>>>traffic>>>") + direction);
    entry.insert(QStringLiteral("value"), value);
    return entry;
}

} // namespace

class StatsPollerTest : public QObject
{
    Q_OBJECT

private slots:
    void rejectsNegativeAndOutOfRangeValues();
    void acceptsFractionalBytesThroughTruncation();
    void clampsAccumulatedCounters();
};

void StatsPollerTest::rejectsNegativeAndOutOfRangeValues()
{
    const QJsonArray entries{
        statEntry(QStringLiteral("uplink"), -1.0),
        statEntry(QStringLiteral("downlink"), 1.0e30),
    };
    qint64 up = -1;
    qint64 down = -1;
    QVERIFY(!StatsPoller::parseStatsJson(statsJson(entries), &up, &down));
    QCOMPARE(up, qint64(-1));
    QCOMPARE(down, qint64(-1));
}

void StatsPollerTest::acceptsFractionalBytesThroughTruncation()
{
    const QJsonArray entries{
        statEntry(QStringLiteral("uplink"), 12.9),
        statEntry(QStringLiteral("downlink"), 0.4),
    };
    qint64 up = -1;
    qint64 down = -1;
    QVERIFY(StatsPoller::parseStatsJson(statsJson(entries), &up, &down));
    QCOMPARE(up, qint64(12));
    QCOMPARE(down, qint64(0));
}

void StatsPollerTest::clampsAccumulatedCounters()
{
    constexpr double kNearMax = 9223372036854774784.0;
    const QJsonArray entries{
        statEntry(QStringLiteral("uplink"), kNearMax),
        statEntry(QStringLiteral("uplink"), kNearMax),
    };
    qint64 up = -1;
    qint64 down = -1;
    QVERIFY(StatsPoller::parseStatsJson(statsJson(entries), &up, &down));
    QCOMPARE(up, std::numeric_limits<qint64>::max());
    QCOMPARE(down, qint64(0));
}

XRAYA_REGISTER_TEST(StatsPollerTest)

#include "test_stats_poller.moc"
