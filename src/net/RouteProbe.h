#pragma once
//
// Route tracing probe that resolves hop addresses and locations for the map route.

#include <QByteArray>
#include <QObject>
#include <QProcess>
#include <QString>
#include <QStringList>
#include <QVector>

class QTimer;

class RouteProbe : public QObject
{
    Q_OBJECT

public:
    struct Hop
    {
        int ttl = 0;
        QString address;
        int rttMs = -1;
        bool hasReply = false;
    };

    explicit RouteProbe(QObject *parent = nullptr);
    ~RouteProbe() override;

    static constexpr int kTimeoutMs = 50000;

    void start(const QString &host, const QString &interfaceName = QString());

    // Linux: returns the interface that owns the IPv4 default route.
    static QString defaultRouteInterface();

    void cancel();

    bool isBusy() const { return m_busy; }

    QString toolName() const { return m_toolName; }

    static QString findToolExecutable(const QStringList &candidates);

    static QVector<Hop> parseTraceroute(const QString &output);
    static QVector<Hop> parseTracepath(const QString &output);

signals:
    void finished(const QVector<RouteProbe::Hop> &hops, bool truncated);

    void failed(const QString &reason);

private:
    void onReadyRead();
    void onProcessFinished(int exitCode, QProcess::ExitStatus exitStatus);
    void onProcessError(QProcess::ProcessError error);
    void onTimeout();

    QVector<Hop> parseCurrentOutput() const;
    void finishWith(const QVector<Hop> &hops, bool truncated);
    void failWith(const QString &reason);
    void teardownProcess();
    static QString failureReason(const QString &tool, int exitCode, const QString &output);

    QProcess *m_process = nullptr;
    QTimer *m_timeout = nullptr;
    QByteArray m_buffer;
    QString m_toolName;
    QString m_toolPath;
    bool m_busy = false;
};
