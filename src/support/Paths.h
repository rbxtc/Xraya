#pragma once
//
// Paths —— 全工程唯一的路径拼装点（CONTRACT §9.1、T03）
//
// 为什么必须单点：路径一旦在两处拼，就会有一天只改了一处，
// 于是"用户数据凭空消失"这种最难查的 bug 出现。任何模块都**只许**调这里，
// 禁止出现第二个 `QDir::homePath() + "/.local/share/..."`。
//
// 路径优先级（从高到低）：
//   ① Paths::setOverrideRoot(root)  —— 单测用，把**所有**路径整体重定向到临时目录
//   ② 环境变量 XRAYA_DATA_DIR       —— qa 的自动化隔离靠它（CONTRACT §9.1 硬要求）
//   ③ QStandardPaths::AppDataLocation / AppConfigLocation（Linux 下即
//      ~/.local/share/Xraya 与 ~/.config/Xraya）
//
// 注意：AppDataLocation 的正确性依赖 main.cpp 里 `setApplicationName("Xraya")`
// 且**不设** organizationName，见 src/main.cpp 的注释。
//
// 目录权限：数据目录与运行时目录一律 0700（内含订阅 URL / 凭据），
// 数据文件由 JsonStore 落盘时设 0600。
//

#include <QString>

namespace Paths {

// —— 根目录 ——

// 数据根目录（profiles/subscriptions/geo/logs 都在这下面）。调用即确保存在。
QString dataDir();

// 配置根目录（settings.json）。正式运行时是 AppConfigLocation；
// 设了 override root 时是 <root>/config，保证单测能整体隔离。
QString configDir();

// —— 数据文件 ——

QString profilesFile();  // dataDir()/profiles.json
QString subsFile();      // dataDir()/subscriptions.json
inline QString subscriptionsFile() { return subsFile(); }  // 别名，读起来更顺
QString settingsFile();  // configDir()/settings.json
QString geoCacheFile();  // dataDir()/geo-cache.json
QString geoDbDir();      // dataDir()/geo/

// 内核配置落盘位置（ConfigBuilder 产出、XrayProcess 消费）
QString configFile();        // dataDir()/config/config.json
QString configBackupFile();  // dataDir()/config/config.json.bak

// 日志目录（AppLog 用，app-YYYYMMDD.log）
QString logDir();  // dataDir()/logs/

// 离线 GeoIP 库（csv，纯文本 + 二分查找，见 CONTRACT §8.4）
QString geoipCsvFile();  // dataDir()/geoip/server-country-ipv4.csv

// —— 运行时态（不参与备份/迁移）——

QString runtimeDir();    // dataDir()/runtime/
QString lockFile();      // runtimeDir()/xraya.lock   ← QLockFile 单实例锁
QString corePidFile();   // runtimeDir()/xray.pid     ← 内核 PID，供孤儿清理

// —— 测试与工具 ——

// 把所有路径重定向到 root（传空串 = 取消重定向）。
// 单测必须先调用它，否则会污染真实的 ~/.local/share/Xraya。
void setOverrideRoot(const QString &root);

// 当前生效的重定向根（未设置时为空串）。供诊断/日志使用。
QString overrideRoot();

// 创建目录并设 0700；已存在时也补一次权限。失败返回 false。
bool ensureDir(const QString &dir);

} // namespace Paths
