#include "CoreLocator.h"

#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QVector>

namespace {

// 候选的统一表示：路径 + 它来自哪一档优先级。
// 去重必须在这里做，而不是在调用方 —— 否则"候选列表"与"命中来源"
// 可能各算各的，出现列表里有、来源却对不上的分裂。
struct Candidate
{
    QString path;
    QString source;
};

// 按固定优先级构造候选并去重。candidatePaths() 与 locate() 共用这一份，
// 保证两个公开接口看到的顺序永远一致。
QVector<Candidate> buildCandidates(const QString &explicitPath,
                                   const QString &legacyPath,
                                   const QString &appDir,
                                   const QString &exeName)
{
    QVector<Candidate> out;

    // 用下标遍历而不是 range-for：后者在非 const QVector 上会触发 detach，
    // 这里只是个临时列表，没必要深拷贝一遍。
    const auto appendUnique = [&out](const QString &rawPath, const char *source) {
        const QString path = rawPath.trimmed();
        if (path.isEmpty())
            return;
        for (int i = 0; i < out.size(); ++i) {
            if (out.at(i).path == path)
                return;   // 同一路径只保留首次出现（即优先级更高的那一档）
        }
        out.append(Candidate{path, QString::fromLatin1(source)});
    };

    // ① 权威配置，② 旧版本兼容配置
    appendUnique(explicitPath, "settings");
    appendUnique(legacyPath, "qsettings");

    // ③④ 应用自带位置。appDir 为空时不能拼出 "/bin/xray"（那会变成一个
    //    指向根目录的假候选），exeName 为空同理。
    const QString dir = appDir.trimmed();
    const QString exe = exeName.trimmed();
    if (!dir.isEmpty() && !exe.isEmpty()) {
        const QDir base(dir);
        appendUnique(base.filePath(QStringLiteral("bin/") + exe), "app-bin");
        appendUnique(base.filePath(exe), "app-dir");
    }

#ifndef Q_OS_WIN
    // ⑤ Unix 传统安装位置。Windows 没有这个约定，加入它只会制造无效候选。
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
        // 只认"存在且可执行"：存在但没执行位的文件（选错文件 / 权限丢失）
        // 不能算命中，否则连接时才在内核启动阶段失败，错误归因会更难。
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
