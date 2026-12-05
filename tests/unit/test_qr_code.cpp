
#include "QrCode.h"

#include "test_registry.h"

#include <QDir>
#include <QProcess>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QtTest>

class QrCodeTest : public QObject
{
    Q_OBJECT

private slots:
    void emptyAndOversizeRejected();
    void shortTextUsesVersionOneAndFinderPatterns();
    void longTextGrowsVersion();
    void encodesShareLinkWithZbar();
};

void QrCodeTest::emptyAndOversizeRejected()
{
    QVERIFY(!QrCode::canEncode(QString()));
    QVERIFY(!QrCode::canEncode(QString(800, QLatin1Char('a'))));
    QVERIFY(QrCode::canEncode(QStringLiteral("vless://example")));
    QVERIFY(QrCode::matrix(QString()).isEmpty());
}

void QrCodeTest::shortTextUsesVersionOneAndFinderPatterns()
{
    const QVector<QVector<bool>> modules = QrCode::matrix(QStringLiteral("HELLO"));
    QCOMPARE(modules.size(), 21);
    for (const QVector<bool> &row : modules)
        QCOMPARE(row.size(), 21);

    for (int y = 0; y < 7; ++y) {
        for (int x = 0; x < 7; ++x) {
            const int distance = qMax(qAbs(x - 3), qAbs(y - 3));
            const bool expected = distance != 2;
            QCOMPARE(modules[y][x], expected);
        }
    }
    QVERIFY(modules[0][20]);
    QVERIFY(modules[20][0]);
    QCOMPARE(modules[6][8], true);
    QCOMPARE(modules[6][9], false);
    QCOMPARE(modules[13][8], true);   // (8, size-8) → y=13
}

void QrCodeTest::longTextGrowsVersion()
{
    const QVector<QVector<bool>> small = QrCode::matrix(QStringLiteral("abc"));
    const QVector<QVector<bool>> large =
        QrCode::matrix(QStringLiteral("https://example.com/sub?token=%1")
                           .arg(QString(180, QLatin1Char('x'))));
    QCOMPARE(small.size(), 21);
    QVERIFY(large.size() > small.size());
    QCOMPARE(large.size() % 4, 1);
}

void QrCodeTest::encodesShareLinkWithZbar()
{
    const QString zbar = QStandardPaths::findExecutable(QStringLiteral("zbarimg"));
    if (zbar.isEmpty())
        QSKIP("未安装 zbarimg，跳过真实解码校验");

    const QStringList payloads = {
        QStringLiteral("vless://11111111-2222-3333-4444-555555555555@example.com:443"
                       "?security=tls&type=ws&path=%2Fws#Tokyo"),
        QStringLiteral("vmess://eyJ2IjoiMiIsInBzIjoi5rWL6K+VIiwiYWRkIjoiZXhhbXBsZS5jb20iLCJwb3J0Ijo0NDMsImlkIjoiMTExMTExMTEtMjIyMi0zMzMzLTQ0NDQtNTU1NTU1NTU1NTU1In0="),
    };
    for (const QString &payload : payloads) {
        const QImage image = QrCode::encode(payload, 6);
        QVERIFY(!image.isNull());
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString path = dir.path() + QStringLiteral("/qr.png");
        QVERIFY(image.save(path));

        QProcess process;
        process.start(zbar, {QStringLiteral("--raw"), QStringLiteral("-q"), path});
        QVERIFY(process.waitForFinished(10000));
        const QString decoded = QString::fromUtf8(process.readAllStandardOutput()).trimmed();
        QCOMPARE(process.exitCode(), 0);
        QCOMPARE(decoded, payload);
    }
}

XRAYA_REGISTER_TEST(QrCodeTest)
#include "test_qr_code.moc"
