#pragma once
//
// CoreLocator —— Xray 核心程序的唯一定位点
//
// 为什么必须单点：内核路径原先散落在三处（MainWindow 启动、onStartClicked、
// SettingsPage::reload），每处都自带一段 "/usr/bin/xray 存在就用它" 的回落。
// 三份逻辑迟早会漂移，表现为"实际连的路径"与"设置页显示的路径"不是同一个。
// 现在所有候选顺序都收敛到这里，界面层只消费结果，不再自己拼路径。
//
// 候选顺序（严格按优先级，不扫描 PATH）：
//   ① explicitPath  —— Settings::corePath()（settings.json，权威）
//   ② legacyPath    —— QSettings 的 core/path（老版本兼容）
//   ③ <appDir>/bin/<exeName>
//   ④ <appDir>/<exeName>
//   ⑤ /usr/bin/xray —— 仅 Unix 传统位置，Windows 不参与
//
// 去空、去重：同一路径只保留首次出现（优先级更高）的那一项。
// 不扫描 PATH：遍历 PATH 既慢又容易命中用户根本没想用的同名程序，
// SPEC 决策 9 也明确禁止。
//

#include <QString>
#include <QStringList>

namespace CoreLocator {

struct Result
{
    bool found = false;
    QString path;            // 命中的可执行文件绝对路径（未命中为空）
    QString source;          // 命中来源：settings/qsettings/app-bin/app-dir/system
    QStringList candidates;  // 实际尝试的全部候选（按优先级，已去重）
};

// 平台默认的可执行文件名：Linux/macOS 是 "xray"，Windows 是 "xray.exe"。
QString defaultExecutableName();

// 生成候选路径列表（纯函数，不碰文件系统）。
// appDir 为空时不生成 ③④（避免拼出 "/bin/xray" 这种根目录路径）。
QStringList candidatePaths(const QString &explicitPath,
                           const QString &legacyPath,
                           const QString &appDir,
                           const QString &exeName);

// 按候选顺序定位内核，返回第一个"存在且可执行"的文件。
// appDir 为空 → QCoreApplication::applicationDirPath()；
// exeName 为空 → defaultExecutableName()。
// 注意：这里只校验 exists() && isExecutable()，不启动进程、不读取版本。
Result locate(const QString &explicitPath,
              const QString &legacyPath,
              const QString &appDir = QString(),
              const QString &exeName = QString());

} // namespace CoreLocator
