
#include "OfflineGeoDb.h"

#include "test_registry.h"

#include <QFile>
#include <QHostAddress>
#include <QTemporaryDir>
#include <QtTest>

class OfflineGeoDbTest : public QObject
{
    Q_OBJECT

private slots:
    void missingFileFailsExplicitly();
    void loadsCsvAndFindsRanges();
    void ipv6AndOutsideRangesMiss();
    void loadsGeoipDatProtobuf();
};

namespace {

void appendVarint(QByteArray *out, quint64 value)
{
    while (value >= 0x80) {
        out->append(static_cast<char>((value & 0x7F) | 0x80));
        value >>= 7;
    }
    out->append(static_cast<char>(value));
}

QByteArray makeCidr(quint8 a, quint8 b, quint8 c, quint8 d, quint32 prefix)
{
    QByteArray cidr;
    cidr.append(QByteArray::fromHex("0a04"));
    cidr.append(static_cast<char>(a));
    cidr.append(static_cast<char>(b));
    cidr.append(static_cast<char>(c));
    cidr.append(static_cast<char>(d));
    cidr.append(QByteArray::fromHex("10"));
    appendVarint(&cidr, prefix);
    return cidr;
}

QByteArray makeGeoipDat()
{
    const QByteArray cidr = makeCidr(1, 2, 3, 0, 24);
    QByteArray geo;
    geo.append(QByteArray::fromHex("0a02434e"));   // country_code = "CN"
    geo.append(QByteArray::fromHex("12"));
    appendVarint(&geo, static_cast<quint64>(cidr.size()));
    geo.append(cidr);

    QByteArray list;
    list.append(QByteArray::fromHex("0a"));
    appendVarint(&list, static_cast<quint64>(geo.size()));
    list.append(geo);
    return list;
}

} // namespace

void OfflineGeoDbTest::missingFileFailsExplicitly()
{
    OfflineGeoDb db;
    QString error;
    QVERIFY(!db.load(QStringLiteral("/nonexistent/geo.csv"), &error));
    QVERIFY(!error.isEmpty());
    QVERIFY(!db.loaded());
}

void OfflineGeoDbTest::loadsCsvAndFindsRanges()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString path = dir.path() + QStringLiteral("/geo.csv");
    QFile file(path);
    QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Text));
    file.write("\"1.0.0.0\",\"1.0.0.255\",\"AU\",\"Australia\"\n"
               "\"8.8.8.0\",\"8.8.8.255\",\"US\",\"United States\"\n"
               "\"223.5.5.0\",\"223.5.5.255\",\"CN\",\"China\"\n");
    file.close();

    OfflineGeoDb db;
    QString error;
    QVERIFY2(db.load(path, &error), qPrintable(error));
    QVERIFY(db.loaded());

    const auto us = db.lookup(QHostAddress(QStringLiteral("8.8.8.8")));
    QVERIFY(us.ok);
    QCOMPARE(us.regionCode, QStringLiteral("US"));
    QCOMPARE(us.countryName, QStringLiteral("United States"));

    const auto cn = db.lookup(QHostAddress(QStringLiteral("223.5.5.5")));
    QVERIFY(cn.ok);
    QCOMPARE(cn.regionCode, QStringLiteral("CN"));

    QVERIFY(!db.lookup(QHostAddress(QStringLiteral("1.0.1.0"))).ok);
}

void OfflineGeoDbTest::ipv6AndOutsideRangesMiss()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString path = dir.path() + QStringLiteral("/geo.csv");
    QFile file(path);
    QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Text));
    file.write("\"1.0.0.0\",\"1.0.0.255\",\"AU\",\"Australia\"\n");
    file.close();

    OfflineGeoDb db;
    QVERIFY(db.load(path));
    QVERIFY(!db.lookup(QHostAddress(QStringLiteral("2001:db8::1"))).ok);
    QVERIFY(!db.lookup(QHostAddress(QStringLiteral("0.0.0.0"))).ok);
}

void OfflineGeoDbTest::loadsGeoipDatProtobuf()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString path = dir.path() + QStringLiteral("/geoip.dat");
    QFile file(path);
    QVERIFY(file.open(QIODevice::WriteOnly));
    file.write(makeGeoipDat());
    file.close();

    OfflineGeoDb db;
    QString error;
    QVERIFY2(db.loadGeoipDat(path, &error), qPrintable(error));
    const auto result = db.lookup(QHostAddress(QStringLiteral("1.2.3.5")));
    QVERIFY(result.ok);
    QCOMPARE(result.regionCode, QStringLiteral("CN"));
    QVERIFY(!db.lookup(QHostAddress(QStringLiteral("1.2.4.1"))).ok);
}

XRAYA_REGISTER_TEST(OfflineGeoDbTest)
#include "test_offline_geo_db.moc"
