#pragma once
//
// Encoder and decoder for the xhttp extra JSON payload.

#include <QJsonObject>
#include <QString>
#include <QStringList>

namespace UriParser::detail {

struct XhttpExtra {
    bool        present = false;
    bool        usable = false;
    QJsonObject json;
};

XhttpExtra parseXhttpExtra(const QString &queryRaw, QStringList *warnings);

struct EchSetting {
    bool    present = false;
    QString configList;
    bool    supported = false;
};

EchSetting parseEch(const QString &queryRaw, QStringList *warnings);

} // namespace UriParser::detail
