#pragma once
//
// Locates the xray-core executable and validates its version.

#include <QString>
#include <QStringList>

namespace CoreLocator {

struct Result
{
    bool found = false;
    QString path;
    QString source;
    QStringList candidates;
};

QString defaultExecutableName();

QStringList candidatePaths(const QString &explicitPath,
                           const QString &legacyPath,
                           const QString &appDir,
                           const QString &exeName);

Result locate(const QString &explicitPath,
              const QString &legacyPath,
              const QString &appDir = QString(),
              const QString &exeName = QString());

} // namespace CoreLocator
