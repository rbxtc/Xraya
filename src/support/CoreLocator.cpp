#include "CoreLocator.h"

#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QVector>

namespace {

struct Candidate
{
    QString path;
    QString source;
};

QVector<Candidate> buildCandidates(const QString &explicitPath,
                                   const QString &legacyPath,
                                   const QString &appDir,
                                   const QString &exeName)
{
    QVector<Candidate> out;

    const auto appendUnique = [&out](const QString &rawPath, const char *source) {
        const QString path = rawPath.trimmed();
        if (path.isEmpty())
            return;
        for (int i = 0; i < out.size(); ++i) {
            if (out.at(i).path == path)
                return;
        }
        out.append(Candidate{path, QString::fromLatin1(source)});
    };

    appendUnique(explicitPath, "settings");
    appendUnique(legacyPath, "qsettings");

    const QString dir = appDir.trimmed();
    const QString exe = exeName.trimmed();
    if (!dir.isEmpty() && !exe.isEmpty()) {
        const QDir base(dir);
        appendUnique(base.filePath(QStringLiteral("bin/") + exe), "app-bin");
        appendUnique(base.filePath(exe), "app-dir");
    }

#ifndef Q_OS_WIN
    appendUnique(QStringLiteral("/usr/bin/xray"), "system");
#endif

    return out;
}

} // namespace

namespace CoreLocator {

QString defaultExecutableName()
{
#ifdef Q_OS_WIN
    return QStringLiteral("xray.exe");
#else
    return QStringLiteral("xray");
#endif
}

QStringList candidatePaths(const QString &explicitPath,
                           const QString &legacyPath,
                           const QString &appDir,
                           const QString &exeName)
{
    const QVector<Candidate> candidates = buildCandidates(explicitPath, legacyPath, appDir, exeName);

    QStringList paths;
    paths.reserve(candidates.size());
    for (int i = 0; i < candidates.size(); ++i)
        paths.append(candidates.at(i).path);
    return paths;
}

Result locate(const QString &explicitPath,
              const QString &legacyPath,
              const QString &appDir,
              const QString &exeName)
{
    const QString exe = exeName.trimmed().isEmpty() ? defaultExecutableName() : exeName;
    const QString dir = appDir.trimmed().isEmpty()
                            ? QCoreApplication::applicationDirPath()
                            : appDir;

    const QVector<Candidate> candidates = buildCandidates(explicitPath, legacyPath, dir, exe);

    Result result;
    result.candidates.reserve(candidates.size());
    for (int i = 0; i < candidates.size(); ++i) {
        const Candidate &candidate = candidates.at(i);
        result.candidates.append(candidate.path);

        const QFileInfo info(candidate.path);
        if (info.exists() && info.isExecutable()) {
            result.found = true;
            result.path = candidate.path;
            result.source = candidate.source;
            break;
        }
    }
    return result;
}

} // namespace CoreLocator
