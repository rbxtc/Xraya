#pragma once
//
// Parser for the Clash proxy subset used by subscription payloads.

#include "Profile.h"
#include "UriParser.h"
#include "YamlLite.h"

#include <QString>
#include <QVector>

namespace ClashSubset {

struct Result {
    bool ok = false;
    QString errorDetail;
    int errorLine = 0;
    QVector<UriParser::LineResult> nodes;
    QVector<UriParser::LineResult> skipped;
    QString title;
    QStringList warnings;
};

Result parse(const QString &yamlText);

UriParser::LineResult convertOne(const YamlLite::Value &entry, int sequenceNo);

} // namespace ClashSubset
