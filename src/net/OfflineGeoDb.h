#pragma once

#include <QHostAddress>
#include <QString>
#include <QVector>

class OfflineGeoDb
{
public:
    struct Lookup
    {
        bool ok = false;
        QString regionCode;   // ISO 3166-1 alpha-2
        QString countryName;
    };

    bool load(const QString &csvPath, QString *error = nullptr);
    bool loadGeoipDat(const QString &datPath, QString *error = nullptr);
    bool loaded() const { return m_loaded; }
    QString path() const { return m_path; }

    Lookup lookup(const QHostAddress &address) const;

private:
    struct Range
    {
        quint32 start = 0;
        quint32 end = 0;
        QString code;
        QString name;
    };

    QVector<Range> m_ranges;
    QString m_path;
    bool m_loaded = false;
};
