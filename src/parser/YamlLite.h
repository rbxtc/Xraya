#pragma once

#include <QString>
#include <QVector>

namespace YamlLite {

class Value
{
public:
    enum class Kind {
        Null,
        Bool,    // true / false / yes / no / on / off
        Number,
        String,
        Seq,
        Map,
    };

    Value() = default;

    Kind kind() const { return m_kind; }
    bool isNull() const { return m_kind == Kind::Null; }
    bool isMap() const { return m_kind == Kind::Map; }
    bool isSeq() const { return m_kind == Kind::Seq; }
    bool isString() const { return m_kind == Kind::String; }
    bool isBool() const { return m_kind == Kind::Bool; }
    bool isNumber() const { return m_kind == Kind::Number; }

    const QString &string() const { return m_string; }
    bool boolean() const { return m_bool; }
    double number() const { return m_number; }

    const QVector<Value> &items() const { return m_seq; }
    const QVector<QPair<QString, Value>> &entries() const { return m_map; }

    const Value *find(const QString &key) const;

    QString asString() const;

    bool asInt(int *out) const;
    bool asBool(bool *out) const;

    bool isEmptyLike() const { return m_kind == Kind::Null
                                      || (m_kind == Kind::String && m_string.isEmpty()); }

    static Value makeNull();
    static Value makeBool(bool v);
    static Value makeNumber(double v);
    static Value makeString(const QString &v);
    static Value makeSeq();
    static Value makeMap();

    void appendItem(const Value &v) { m_seq.append(v); }
    void insertEntry(const QString &key, const Value &v) { m_map.append({key, v}); }
    void setEntry(const QString &key, const Value &v);

    int line() const { return m_line; }
    void setLine(int line) { m_line = line; }

private:
    Kind m_kind = Kind::Null;
    QString m_string;
    bool m_bool = false;
    double m_number = 0.0;
    QVector<Value> m_seq;
    QVector<QPair<QString, Value>> m_map;
    int m_line = 0;
};

struct Document
{
    bool ok = false;
    Value root;
    QString errorDetail;
    int errorLine = 0;
};

Document parse(const QString &text);

bool looksLikeClashYaml(const QString &text);

} // namespace YamlLite
