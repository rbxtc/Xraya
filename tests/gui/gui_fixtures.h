#pragma once
//
// GUI 测试的公共夹具（fixture）。
//
// 为什么单独放一个头：GUI 用例与它的 main 都需要"同一批节点数据"，
// 若两边各写一份 JSON，节点数一变就会一边改一边漏 —— 而"计数 8/8"这类
// 断言正是靠节点数成立的，漏改的下场是测试莫名其妙地红。
//
// 这里用 inline 函数（C++17 起允许头文件里定义），不额外加 .cpp：
// GUI 测试目标只有一个可执行文件，没必要再为两三个小函数开一个编译单元。
//

#include <QFile>
#include <QString>

namespace XrayaGuiTest {

// 夹具节点总数。断言里的 "8/8" 全部由它推导，不写字面量 8。
inline constexpr int kFixtureProfileCount = 8;

// 造一份 version 2 的 profiles.json（1 个订阅 + 8 条节点）到指定数据目录。
//
// 数据内容照搬 temp/verify_wiring.cpp（那份是 T14/T15 手工验证时用过的）：
//   · 3 条「香港」+ 1 条「香港 TUIC」 → 搜「香港」命中 4 条，一次同时验证
//     "名称命中" 与 "不因协议不支持而被隐藏"
//   · 东京 / 洛杉矶 / 新加坡 / 法兰克福各 1 条 → 覆盖 guessLocation() 的
//     几种启发式分支（地图打点要用）
// 返回写好的绝对路径；失败返回空串（调用方必须据此退出，不许静默继续）。
inline QString writeProfilesJson(const QString &dataDir)
{
    const char *kJson = R"JSON({
  "version": 2,
  "subscriptions": [
    { "id": "sub-1", "url": "https://sub.example.com/api?token=x", "name": "测试机场",
      "nodeCount": 8, "lastRefreshError": "" }
  ],
  "profiles": [
    { "id": "p-hk-1", "subscriptionId": "sub-1", "name": "🇭🇰 香港 01", "protocol": "trojan",
      "server": "hk1.example.com", "port": 443, "credentialPw": "pw",
      "transport": "tcp", "security": "tls", "sni": "hk1.example.com" },
    { "id": "p-hk-2", "subscriptionId": "sub-1", "name": "🇭🇰 香港 02", "protocol": "trojan",
      "server": "hk2.example.com", "port": 443, "credentialPw": "pw",
      "transport": "tcp", "security": "tls", "sni": "hk2.example.com" },
    { "id": "p-hk-3", "subscriptionId": "sub-1", "name": "🇭🇰 香港 03", "protocol": "trojan",
      "server": "hk3.example.com", "port": 443, "credentialPw": "pw",
      "transport": "tcp", "security": "tls", "sni": "hk3.example.com" },
    { "id": "p-tk-1", "subscriptionId": "sub-1", "name": "🇯🇵 东京 01", "protocol": "trojan",
      "server": "tk1.example.com", "port": 443, "credentialPw": "pw",
      "transport": "tcp", "security": "tls", "sni": "tk1.example.com" },
    { "id": "p-us-1", "subscriptionId": "sub-1", "name": "🇺🇸 洛杉矶 01", "protocol": "trojan",
      "server": "us1.example.com", "port": 443, "credentialPw": "pw",
      "transport": "tcp", "security": "tls", "sni": "us1.example.com" },
    { "id": "p-sg-1", "subscriptionId": "sub-1", "name": "🇸🇬 新加坡 01", "protocol": "trojan",
      "server": "sg1.example.com", "port": 443, "credentialPw": "pw",
      "transport": "tcp", "security": "tls", "sni": "sg1.example.com" },
    { "id": "p-de-1", "subscriptionId": "sub-1", "name": "🇩🇪 法兰克福 01", "protocol": "trojan",
      "server": "de1.example.com", "port": 443, "credentialPw": "pw",
      "transport": "tcp", "security": "tls", "sni": "de1.example.com" },
    { "id": "p-tuic-1", "subscriptionId": "sub-1", "name": "🇭🇰 香港 TUIC", "protocol": "tuic",
      "server": "hk9.example.com", "port": 443, "credentialPw": "pw",
      "transport": "tcp", "security": "tls" }
  ]
})JSON";

    const QString path = dataDir + QStringLiteral("/profiles.json");
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        return QString();
    }
    const bool ok = file.write(kJson) > 0;
    file.close();
    return ok ? path : QString();
}

} // namespace XrayaGuiTest
