#pragma once
//
// Parser for sing-box outbound JSON documents.

#include "Profile.h"
#include "UriParser.h"

#include <QString>
#include <QStringList>
#include <QVector>

namespace SingBoxSubset {

struct Result {
    bool ok = false;
    QString errorDetail;
    QVector<UriParser::LineResult> nodes;
    QVector<UriParser::LineResult> skipped;
    QString title;
    QStringList warnings;
    int nonNodeOutbounds = 0;
};

Result parse(const QString &jsonText);

bool looksLikeSingBox(const QString &text);

} // namespace SingBoxSubset
