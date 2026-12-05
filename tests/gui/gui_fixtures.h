#pragma once

#include <QFile>
#include <QString>

namespace XrayaGuiTest {

inline constexpr int kFixtureProfileCount = 8;

inline QString writeProfilesJson(const QString &dataDir)
{
    const char *kJson = R"JSON({
  "version": 2,
  "subscriptions": [
    { "id": "sub-1", "url": "https://sub.example.com/api?token=x", "name": "测试机场",
      "nodeCount": 7, "lastRefreshError": "",
      "userInfo": { "upload": 1073741824, "download": 21474836480,
                    "total": 107374182400, "expire": null } },
    { "id": "sub-2", "url": "https://backup.example.com/sub", "name": "备用机场",
      "nodeCount": 1, "lastRefreshError": "" }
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
    { "id": "p-de-1", "subscriptionId": "sub-2", "name": "🇩🇪 法兰克福 01", "protocol": "trojan",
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
