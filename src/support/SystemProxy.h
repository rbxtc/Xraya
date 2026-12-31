#pragma once
//
// Desktop environment system proxy integration.

#include <QObject>
#include <QString>
#include <QStringList>

#include <functional>

class SystemProxy : public QObject
{
    Q_OBJECT

public:
    enum class Desktop { Unknown, Gnome, Kde };
    Q_ENUM(Desktop)

    using CommandRunner = std::function<bool(const QStringList &argv, QString *stdoutText,
                                             QString *errorText)>;

    explicit SystemProxy(QObject *parent = nullptr);
    ~SystemProxy() override;

    static Desktop detectDesktopFromEnv(const QString &currentDesktop,
                                        const QString &sessionDesktop, bool hasGsettings,
                                        bool hasKwriteconfig6, bool hasKwriteconfig5);
    static QStringList normalizeBypass(const QString &bypass);
    static QString gnomeIgnoreHostsValue(const QString &bypass);
    static QList<QStringList> gnomeEnableCommands(int httpPort, int socksPort,
                                                   const QString &bypass);
    static QList<QStringList> gnomeDisableCommands(const QString &previousMode);
    static QList<QStringList> kdeEnableCommands(const QString &tool, int httpPort, int socksPort,
                                                const QString &bypass);
    static QList<QStringList> kdeDisableCommands(const QString &tool, int previousType);
    static QString gnomeModeFromOutput(const QString &output);

    static QString desktopKey(Desktop desktop);
    static Desktop desktopFromKey(const QString &key);
    static QString stateFilePath();

    void setRunnerForTesting(CommandRunner runner);
    void setDesktopForTesting(Desktop desktop, const QString &kdeTool = QString(),
                              const QString &kdeReadTool = QString());

    Desktop desktop() const;
    bool active() const;
    QString lastError() const { return m_lastError; }

    bool enable(int httpPort, int socksPort, const QString &bypass, QString *error = nullptr);
    bool disable(QString *error = nullptr);

    static bool cleanupResidual(SystemProxy *proxy, QString *error = nullptr);

signals:
    void activeChanged(bool active);
    void message(const QString &text);

private:
    bool run(const QStringList &argv, QString *out, QString *err) const;
    bool runAll(const QList<QStringList> &commands, QString *err) const;
    bool runAllBestEffort(const QList<QStringList> &commands, QString *err) const;
    QString kwriteTool() const;
    QString kreadTool() const;

    CommandRunner m_runner;
    bool m_hasDesktopOverride = false;
    Desktop m_desktopOverride = Desktop::Unknown;
    QString m_kdeToolOverride;
    QString m_kdeReadToolOverride;
    QString m_lastError;
};
