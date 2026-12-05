
#include "Subscription.h"

#include "test_registry.h"

#include <QJsonObject>
#include <QtTest>

class SubscriptionSerializationTest : public QObject
{
    Q_OBJECT

private slots:
    void intervalOnlyDoesNotCreateUserInfo();
    void fullUserInfoRoundTrips();
    void defaultIntervalIsOmitted();
    void enabledAndUserAgentRoundTrip();
};

void SubscriptionSerializationTest::intervalOnlyDoesNotCreateUserInfo()
{
    Subscription sub;
    sub.id = QStringLiteral("11111111-2222-3333-4444-555555555555");
    sub.url = QStringLiteral("https://example.com/sub/token");
    sub.name = QStringLiteral("测试订阅");
    sub.userInfo.updateIntervalHours = -1;

    const QJsonObject json = sub.toJson();
    QVERIFY(json.contains(QStringLiteral("userInfo")));
    const QJsonObject info = json.value(QStringLiteral("userInfo")).toObject();
    QVERIFY(!info.contains(QStringLiteral("upload")));
    QVERIFY(!info.contains(QStringLiteral("download")));
    QVERIFY(!info.contains(QStringLiteral("total")));
    QCOMPARE(info.value(QStringLiteral("updateIntervalHours")).toInt(), -1);

    const Subscription restored = Subscription::fromJson(json);
    QVERIFY(!restored.userInfo.hasUserInfo);
    QCOMPARE(restored.userInfo.updateIntervalHours, -1);
    QCOMPARE(restored.name, sub.name);
}

void SubscriptionSerializationTest::fullUserInfoRoundTrips()
{
    Subscription sub;
    sub.id = QStringLiteral("11111111-2222-3333-4444-555555555555");
    sub.url = QStringLiteral("https://example.com/sub/token");
    sub.name = QStringLiteral("订阅");
    sub.userInfo.hasUserInfo = true;
    sub.userInfo.upload = 1024;
    sub.userInfo.download = 2048;
    sub.userInfo.total = 100LL * 1024 * 1024;
    sub.userInfo.updateIntervalHours = 12;

    const Subscription restored = Subscription::fromJson(sub.toJson());
    QVERIFY(restored.userInfo.hasUserInfo);
    QCOMPARE(restored.userInfo.upload, sub.userInfo.upload);
    QCOMPARE(restored.userInfo.download, sub.userInfo.download);
    QCOMPARE(restored.userInfo.total, sub.userInfo.total);
    QCOMPARE(restored.userInfo.updateIntervalHours, 12);
}

void SubscriptionSerializationTest::defaultIntervalIsOmitted()
{
    Subscription sub;
    sub.id = QStringLiteral("11111111-2222-3333-4444-555555555555");
    sub.url = QStringLiteral("https://example.com/sub");
    sub.name = QStringLiteral("订阅");
    sub.userInfo.updateIntervalHours = 0;

    const QJsonObject json = sub.toJson();
    QVERIFY(!json.contains(QStringLiteral("userInfo")));
}

void SubscriptionSerializationTest::enabledAndUserAgentRoundTrip()
{
    Subscription sub;
    sub.id = QStringLiteral("11111111-2222-3333-4444-555555555555");
    sub.url = QStringLiteral("https://example.com/sub");
    sub.name = QStringLiteral("订阅");
    sub.enabled = false;
    sub.userAgent = QStringLiteral("Clash/1.18");

    const QJsonObject json = sub.toJson();
    QCOMPARE(json.value(QStringLiteral("enabled")).toBool(true), false);
    QCOMPARE(json.value(QStringLiteral("userAgent")).toString(), sub.userAgent);

    const Subscription restored = Subscription::fromJson(json);
    QCOMPARE(restored.enabled, false);
    QCOMPARE(restored.userAgent, sub.userAgent);

    Subscription defaults;
    defaults.id = sub.id;
    defaults.url = sub.url;
    defaults.name = sub.name;
    const QJsonObject defaultJson = defaults.toJson();
    QVERIFY(!defaultJson.contains(QStringLiteral("enabled")));
    QVERIFY(!defaultJson.contains(QStringLiteral("userAgent")));
    QCOMPARE(Subscription::fromJson(defaultJson).enabled, true);
}

XRAYA_REGISTER_TEST(SubscriptionSerializationTest)
#include "test_subscription_serialization.moc"
