#pragma once
//
// Connection state machine: validates a profile, builds and persists the core config, launches xray-core and reports state transitions.

#include "Profile.h"
#include "Settings.h"

#include <QObject>
#include <QString>

class XrayProcess;

class ConnectionController : public QObject
{
    Q_OBJECT

public:
    // Connected means the local proxy ports accept connections; it does not
    // guarantee that the remote node is reachable.
    enum class State { Disconnected, Connecting, Connected, Disconnecting, Failed };
    Q_ENUM(State)

    explicit ConnectionController(QObject *parent = nullptr);
    ~ConnectionController() override;

    // Asynchronous. Returns while still Connecting in the normal case; the
    // final outcome is reported through stateChanged(). Invalid arguments or
    // a busy state fail immediately with errorOccurred().
    void connect(const Profile &p, const Settings &s);

    // Idempotent. Calling it while disconnected is a no-op.
    void disconnect();

    // Called on application shutdown; guarantees that no core process or
    // lock file is left behind when it returns.
    void shutdownForExit();

    State state() const { return m_state; }
    // Effective local ports, which may differ from the configured values when
    // the preferred ports are occupied.
    int socksPort() const { return m_socksPort; }
    int httpPort() const { return m_httpPort; }
    // PID of the running core, or 0 when no core process is alive.
    int processId() const;

    QString lastErrorCode() const { return m_lastErrorCode; }
    QString lastErrorDetail() const { return m_lastErrorDetail; }

    // Profile used by the current connection; selection changes in the UI do
    // not affect an established tunnel.
    QString activeProfileId() const { return m_activeProfileId; }

    static QString stateName(State s);

signals:
    void stateChanged(State s);
    void logLine(const QString &line);
    // Emitted for terminal failures with a stable error code and a
    // user-readable description.
    void errorOccurred(const QString &message, const QString &code);
    void localPortsChanged(int socksPort, int httpPort);

private slots:
    void onCoreStateChanged(int state);
    void onCoreReady();
    void onCoreStopped(int exitCode);
    void onCoreError(const QString &message, const QString &code);
    void onCoreLog(const QString &line);

private:
    void setState(State s);
    void fail(const QString &code, const QString &detail);
    void appendLog(const QString &line);
    bool persistConfigFile(const QJsonObject &config);

    XrayProcess *m_core = nullptr;
    State m_state = State::Disconnected;
    QString m_activeProfileId;
    int m_socksPort = 0;
    int m_httpPort = 0;
    QString m_lastErrorCode;
    QString m_lastErrorDetail;
    bool m_configWritten = false;
};
