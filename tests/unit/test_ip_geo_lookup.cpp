//
// test_ip_geo_lookup.cpp —— IpGeoLookup 的契约测试
//
// 这个模块负责在主界面上显示节点 IP 的归属地 / 运营商，数据来自在线服务。
// 这里钉住四类不变式：
//   ① 正常 IPv4 / IPv6 响应的字段映射完整（含 isp / org / asn）；
//   ② success=false、缺经纬度、(0,0)、越界坐标都必须失败，且 error 非空；
//   ③ 失败结果不得留下 (0,0) 这种"看起来像坐标"的值；
//   ④ 同一 IP 第二次查询走缓存，**不发网络请求**也能得到第一次的结果。
//
// 另含两条纯函数契约：
//   · 服务地址 URL 必须用 IPv4 字面量 + 目标 IP 原样路径（IPv4/IPv6 都可）；
//   · UserLocation 的 ipinfo.io 响应解析（回退路径的数据来源）。
//
// 全部用例不依赖外网：解析用例只喂字符串；缓存用例用 setResponseForTest()
// 注入响应体，第二次查询前再清掉注入，若真发了请求就会超时失败。
//

#include "IpGeoLookup.h"
#include "UserLocation.h"

#include "test_registry.h"

#include <QElapsedTimer>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSignalSpy>
#include <QUrl>
#include <QtTest>

namespace {

// 一份正常的 IPv4 响应，asn 用数字（ipwho.is 的实际形态）。
QByteArray ipv4Response()
{
    QJsonObject conn;
    conn.insert(QStringLiteral("isp"), QStringLiteral("Level 3 Communications"));
    conn.insert(QStringLiteral("org"), QStringLiteral("Level 3 Parent, LLC"));
    conn.insert(QStringLiteral("asn"), 3356);

    QJsonObject o;
    o.insert(QStringLiteral("success"), true);
    o.insert(QStringLiteral("ip"), QStringLiteral("203.0.113.7"));
    o.insert(QStringLiteral("country_code"), QStringLiteral("US"));
    o.insert(QStringLiteral("country"), QStringLiteral("United States"));
    o.insert(QStringLiteral("region"), QStringLiteral("California"));
    o.insert(QStringLiteral("city"), QStringLiteral("Los Angeles"));
    o.insert(QStringLiteral("latitude"), 34.0522);
    o.insert(QStringLiteral("longitude"), -118.2437);
    o.insert(QStringLiteral("connection"), conn);
    return QJsonDocument(o).toJson(QJsonDocument::Compact);
}

// 一份正常的 IPv6 响应，asn 用字符串（服务端两种形态都出现过）。
QByteArray ipv6Response()
{
    QJsonObject conn;
    conn.insert(QStringLiteral("isp"), QStringLiteral("Cloudflare, Inc."));
    conn.insert(QStringLiteral("org"), QStringLiteral("Cloudflare, Inc."));
    conn.insert(QStringLiteral("asn"), QStringLiteral("13335"));

    QJsonObject o;
    o.insert(QStringLiteral("success"), true);
    o.insert(QStringLiteral("ip"), QStringLiteral("2606:4700:4700::1111"));
    o.insert(QStringLiteral("country_code"), QStringLiteral("SG"));
    o.insert(QStringLiteral("country"), QStringLiteral("Singapore"));
    o.insert(QStringLiteral("region"), QStringLiteral("Singapore"));
    o.insert(QStringLiteral("city"), QStringLiteral("Singapore"));
    o.insert(QStringLiteral("latitude"), 1.2921);
    o.insert(QStringLiteral("longitude"), 103.8513);
    o.insert(QStringLiteral("connection"), conn);
    return QJsonDocument(o).toJson(QJsonDocument::Compact);
}

QByteArray objectBody(const QJsonObject &o)
{
    return QJsonDocument(o).toJson(QJsonDocument::Compact);
}

} // namespace

class IpGeoLookupTest : public QObject
{
    Q_OBJECT

private slots:
    void parseIpv4Response();
    void parseIpv6Response();
    void successFalseReportsError();
    void missingCoordinatesFails();
    void zeroCoordinatesFails();
    void outOfRangeCoordinatesFails();
    void mismatchedIpFails();
    void cacheIsReusedWithoutNetwork();
    void emptyInputFails();
    void toolSourceIsIpWho();
    void serviceUrlUsesIpv4Literal();
};

void IpGeoLookupTest::parseIpv4Response()
{
    const IpGeoLookup::GeoInfo info =
        IpGeoLookup::parseIpWho(ipv4Response(), QStringLiteral("203.0.113.7"));

    QVERIFY2(info.ok, qPrintable(info.error));
    QCOMPARE(info.ip, QStringLiteral("203.0.113.7"));
    QCOMPARE(info.countryCode, QStringLiteral("US"));
    QCOMPARE(info.country, QStringLiteral("United States"));
    QCOMPARE(info.region, QStringLiteral("California"));
    QCOMPARE(info.city, QStringLiteral("Los Angeles"));
    QCOMPARE(info.isp, QStringLiteral("Level 3 Communications"));
    QCOMPARE(info.org, QStringLiteral("Level 3 Parent, LLC"));
    // asn 是数字，必须稳健转成 "3356" 而不是空串。
    QCOMPARE(info.asn, QStringLiteral("3356"));
    QVERIFY(qAbs(info.lat - 34.0522) < 1e-9);
    QVERIFY(qAbs(info.lon - (-118.2437)) < 1e-9);
    QVERIFY(info.error.isEmpty());
}

void IpGeoLookupTest::parseIpv6Response()
{
    const IpGeoLookup::GeoInfo info =
        IpGeoLookup::parseIpWho(ipv6Response(), QStringLiteral("2606:4700:4700::1111"));

    QVERIFY2(info.ok, qPrintable(info.error));
    QCOMPARE(info.ip, QStringLiteral("2606:4700:4700::1111"));
    QCOMPARE(info.countryCode, QStringLiteral("SG"));
    QCOMPARE(info.region, QStringLiteral("Singapore"));
    QCOMPARE(info.city, QStringLiteral("Singapore"));
    QCOMPARE(info.asn, QStringLiteral("13335"));
    QVERIFY(qAbs(info.lat - 1.2921) < 1e-9);
    QVERIFY(qAbs(info.lon - 103.8513) < 1e-9);
}

void IpGeoLookupTest::successFalseReportsError()
{
    QJsonObject o;
    o.insert(QStringLiteral("success"), false);
    o.insert(QStringLiteral("ip"), QStringLiteral("203.0.113.7"));
    o.insert(QStringLiteral("message"), QStringLiteral("invalid IP address"));

    const IpGeoLookup::GeoInfo info =
        IpGeoLookup::parseIpWho(objectBody(o), QStringLiteral("203.0.113.7"));

    QVERIFY(!info.ok);
    QVERIFY2(!info.error.isEmpty(), "失败必须给出可展示的原因");
    QCOMPARE(info.lat, 0.0);
    QCOMPARE(info.lon, 0.0);
}

void IpGeoLookupTest::missingCoordinatesFails()
{
    QJsonObject o;
    o.insert(QStringLiteral("success"), true);
    o.insert(QStringLiteral("ip"), QStringLiteral("203.0.113.7"));
    o.insert(QStringLiteral("city"), QStringLiteral("Los Angeles"));

    const IpGeoLookup::GeoInfo info =
        IpGeoLookup::parseIpWho(objectBody(o), QStringLiteral("203.0.113.7"));

    QVERIFY(!info.ok);
    QVERIFY2(!info.error.isEmpty(), "缺坐标时必须给出原因");
    QCOMPARE(info.lat, 0.0);
    QCOMPARE(info.lon, 0.0);

    // 只有一半坐标同样无效。
    QJsonObject half;
    half.insert(QStringLiteral("success"), true);
    half.insert(QStringLiteral("ip"), QStringLiteral("203.0.113.7"));
    half.insert(QStringLiteral("latitude"), 34.0522);
    const IpGeoLookup::GeoInfo halfInfo =
        IpGeoLookup::parseIpWho(objectBody(half), QStringLiteral("203.0.113.7"));
    QVERIFY(!halfInfo.ok);
    QVERIFY(!halfInfo.error.isEmpty());
}

void IpGeoLookupTest::zeroCoordinatesFails()
{
    QJsonObject o;
    o.insert(QStringLiteral("success"), true);
    o.insert(QStringLiteral("ip"), QStringLiteral("203.0.113.7"));
    o.insert(QStringLiteral("latitude"), 0.0);
    o.insert(QStringLiteral("longitude"), 0.0);

    const IpGeoLookup::GeoInfo info =
        IpGeoLookup::parseIpWho(objectBody(o), QStringLiteral("203.0.113.7"));

    QVERIFY2(!info.ok, "(0,0) 是几内亚湾，不能当作有效坐标");
    QVERIFY(!info.error.isEmpty());
    QCOMPARE(info.lat, 0.0);
    QCOMPARE(info.lon, 0.0);
}

void IpGeoLookupTest::outOfRangeCoordinatesFails()
{
    QJsonObject o;
    o.insert(QStringLiteral("success"), true);
    o.insert(QStringLiteral("ip"), QStringLiteral("203.0.113.7"));
    o.insert(QStringLiteral("latitude"), 123.0);
    o.insert(QStringLiteral("longitude"), 45.0);

    const IpGeoLookup::GeoInfo info =
        IpGeoLookup::parseIpWho(objectBody(o), QStringLiteral("203.0.113.7"));

    QVERIFY(!info.ok);
    QVERIFY(!info.error.isEmpty());
    QCOMPARE(info.lat, 0.0);
    QCOMPARE(info.lon, 0.0);
}

void IpGeoLookupTest::mismatchedIpFails()
{
    // 返回的 IP 与查询目标不一致，说明请求参数可能丢了 —— 数据不能用。
    QJsonObject o;
    o.insert(QStringLiteral("success"), true);
    o.insert(QStringLiteral("ip"), QStringLiteral("198.51.100.1"));
    o.insert(QStringLiteral("latitude"), 34.0522);
    o.insert(QStringLiteral("longitude"), -118.2437);

    const IpGeoLookup::GeoInfo info =
        IpGeoLookup::parseIpWho(objectBody(o), QStringLiteral("203.0.113.7"));

    QVERIFY(!info.ok);
    QVERIFY(!info.error.isEmpty());
}

void IpGeoLookupTest::cacheIsReusedWithoutNetwork()
{
    IpGeoLookup lookup;
    QSignalSpy spy(&lookup, &IpGeoLookup::finished);

    // 第一次：注入响应，模拟一次成功的网络查询。
    lookup.setResponseForTest(ipv4Response());
    lookup.lookup(QStringLiteral("203.0.113.7"));
    QVERIFY2(spy.wait(2000), "注入响应后应在超时内返回结果");
    QCOMPARE(spy.count(), 1);

    const IpGeoLookup::GeoInfo first =
        spy.at(0).at(0).value<IpGeoLookup::GeoInfo>();
    QVERIFY2(first.ok, qPrintable(first.error));
    QCOMPARE(first.city, QStringLiteral("Los Angeles"));
    QVERIFY(!lookup.isBusy());

    // 第二次：清掉注入。若缓存不生效，这里只能去真实网络，超时后会是失败。
    lookup.clearResponseForTest();

    QElapsedTimer clock;
    clock.start();
    lookup.lookup(QStringLiteral("203.0.113.7"));
    QVERIFY2(spy.wait(1000), "同一 IP 第二次查询应命中缓存并异步返回");
    const qint64 elapsed = clock.elapsed();

    QCOMPARE(spy.count(), 2);
    QVERIFY2(elapsed < IpGeoLookup::kTimeoutMs,
             "缓存命中不应等到网络超时");
    const IpGeoLookup::GeoInfo second =
        spy.at(1).at(0).value<IpGeoLookup::GeoInfo>();
    QVERIFY2(second.ok, "缓存结果应保持成功");
    QCOMPARE(second.ip, first.ip);
    QCOMPARE(second.city, first.city);
    QCOMPARE(second.lat, first.lat);
    QCOMPARE(second.lon, first.lon);
    QVERIFY(!lookup.isBusy());
}

void IpGeoLookupTest::emptyInputFails()
{
    IpGeoLookup lookup;
    QSignalSpy spy(&lookup, &IpGeoLookup::finished);

    lookup.lookup(QStringLiteral("   "));

    QCOMPARE(spy.count(), 1);   // 参数无效时同步收敛，不留"进行中"
    const IpGeoLookup::GeoInfo info =
        spy.at(0).at(0).value<IpGeoLookup::GeoInfo>();
    QVERIFY(!info.ok);
    QVERIFY(!info.error.isEmpty());
    QVERIFY(!lookup.isBusy());
}

void IpGeoLookupTest::toolSourceIsIpWho()
{
    IpGeoLookup lookup;
    QCOMPARE(lookup.toolSource(), QStringLiteral("ipwho.is"));
}

void IpGeoLookupTest::serviceUrlUsesIpv4Literal()
{
    // 主机必须是服务 IPv4 字面量，而不是域名 ipwho.is。
    const QUrl v4 = IpGeoLookup::serviceUrl(QStringLiteral("104.21.1.2"),
                                            QStringLiteral("8.8.8.8"));
    QCOMPARE(v4.scheme(), QStringLiteral("https"));
    QCOMPARE(v4.host(), QStringLiteral("104.21.1.2"));
    QCOMPARE(v4.path(), QStringLiteral("/8.8.8.8"));

    // IPv6 目标放进 path，冒号不应被转义；主机仍是 IPv4。
    const QUrl v6 = IpGeoLookup::serviceUrl(QStringLiteral("104.21.1.2"),
                                            QStringLiteral("2606:4700:4700::1111"));
    QCOMPARE(v6.scheme(), QStringLiteral("https"));
    QCOMPARE(v6.host(), QStringLiteral("104.21.1.2"));
    QCOMPARE(v6.path(), QStringLiteral("/2606:4700:4700::1111"));
}

// ---------------------------------------------------------------------------
// UserLocation 的 ipinfo.io 回退解析（纯函数，不触网）
// ---------------------------------------------------------------------------
class UserLocationParseTest : public QObject
{
    Q_OBJECT

private slots:
    void parseIpinfoResponse();
    void parseIpinfoRejectsInvalid();
};

void UserLocationParseTest::parseIpinfoResponse()
{
    QJsonObject o;
    o.insert(QStringLiteral("ip"), QStringLiteral("8.8.8.8"));
    o.insert(QStringLiteral("city"), QStringLiteral("Mountain View"));
    o.insert(QStringLiteral("region"), QStringLiteral("California"));
    o.insert(QStringLiteral("country"), QStringLiteral("US"));
    o.insert(QStringLiteral("loc"), QStringLiteral("37.4056,-122.0775"));
    o.insert(QStringLiteral("org"), QStringLiteral("AS15169 Google LLC"));

    UserLocation::Sample sample;
    QString ip;
    QVERIFY(UserLocation::parseIpInfo(objectBody(o), &sample, &ip));

    QVERIFY(sample.ok);
    QCOMPARE(ip, QStringLiteral("8.8.8.8"));
    QCOMPARE(sample.ip, QStringLiteral("8.8.8.8"));
    QCOMPARE(sample.city, QStringLiteral("Mountain View"));
    QCOMPARE(sample.region, QStringLiteral("California"));
    QCOMPARE(sample.country, QStringLiteral("US"));
    QCOMPARE(sample.org, QStringLiteral("AS15169 Google LLC"));
    QVERIFY(qAbs(sample.lat - 37.4056) < 1e-9);
    QVERIFY(qAbs(sample.lon - (-122.0775)) < 1e-9);
}

void UserLocationParseTest::parseIpinfoRejectsInvalid()
{
    UserLocation::Sample sample;
    QString ip;

    // 非 JSON 对象。
    QVERIFY(!UserLocation::parseIpInfo("not json", &sample, &ip));

    // 缺 loc。
    {
        QJsonObject o;
        o.insert(QStringLiteral("ip"), QStringLiteral("8.8.8.8"));
        QVERIFY(!UserLocation::parseIpInfo(objectBody(o), &sample, &ip));
    }

    // loc 不是 "lat,lon"。
    {
        QJsonObject o;
        o.insert(QStringLiteral("ip"), QStringLiteral("8.8.8.8"));
        o.insert(QStringLiteral("loc"), QStringLiteral("37.4056"));
        QVERIFY(!UserLocation::parseIpInfo(objectBody(o), &sample, &ip));
    }

    // (0,0) 是"没查到"的伪装。
    {
        QJsonObject o;
        o.insert(QStringLiteral("ip"), QStringLiteral("8.8.8.8"));
        o.insert(QStringLiteral("loc"), QStringLiteral("0,0"));
        QVERIFY(!UserLocation::parseIpInfo(objectBody(o), &sample, &ip));
    }

    // 越界坐标。
    {
        QJsonObject o;
        o.insert(QStringLiteral("ip"), QStringLiteral("8.8.8.8"));
        o.insert(QStringLiteral("loc"), QStringLiteral("91,0"));
        QVERIFY(!UserLocation::parseIpInfo(objectBody(o), &sample, &ip));
    }

    // 缺 IP：回退结果必须能展示一个公网 IP。
    {
        QJsonObject o;
        o.insert(QStringLiteral("loc"), QStringLiteral("37.4056,-122.0775"));
        QVERIFY(!UserLocation::parseIpInfo(objectBody(o), &sample, &ip));
    }
}

XRAYA_REGISTER_TEST(IpGeoLookupTest)
XRAYA_REGISTER_TEST(UserLocationParseTest)

#include "test_ip_geo_lookup.moc"
