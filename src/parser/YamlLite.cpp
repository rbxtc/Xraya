//
// YamlLite.cpp —— Clash / Mihomo 订阅用得到的 YAML 子集解析器
//
// 设计取舍全部写在 YamlLite.h 头部；这里只补充三条实现层面的规则：
//
//   ① **绝不自动把标量转成数字**。
//      YAML 的隐式类型解析是这行当里最经典的坑：`password: 0123` 在严格 YAML 里
//      会变成八进制整数 83，trojan / ss 节点当场变成"能解析、连不上"。
//      所以纯量一律保持 String，需要数字的地方（port / alterId）由 asInt() 按需转换。
//      唯一的隐式类型是 null 与 true/false —— 它们不可能与密码撞车。
//
//   ② 缩进就是结构，**不猜**。
//      缩进比父级浅 = 当前块结束；缩进既非父级也非"更深一层"（比如深了 3 格）时
//      视为格式错误并报出行号。宁可让整份订阅报"格式无法识别"，也不要吐出一棵
//      看似正常、实则把 `ws-opts` 挂错层级的树 —— 后者会产出连不上的节点。
//
//   ③ 折叠跨行的流式集合。
//      `alpn: [h2, http/1.1]` 常被写成跨多行。行扫描阶段就把未闭合的 [ / { 拼成
//      一条逻辑行，之后的缩进逻辑才不会被这些续行打乱。
//

#include "YamlLite.h"

#include <QStringList>

#include <cmath>

namespace YamlLite {
namespace {

// ---------------------------------------------------------------------------
// 引号感知的注释剥离
//
// YAML 规则：'#' 只有在行首或前面是空白时才起注释作用；`a#b` 里的 '#' 是值的一部分。
// 但引号内的 '#' 永远不是注释 —— `password: "p#ss"` 必须保住那个 '#'。
// ---------------------------------------------------------------------------
QString stripComment(const QString &line)
{
    bool inSingle = false;
    bool inDouble = false;
    bool escaped = false;

    for (qsizetype i = 0; i < line.size(); ++i) {
        const QChar c = line.at(i);

        if (inDouble) {
            if (escaped) {
                escaped = false;
            } else if (c == QLatin1Char('\\')) {
                escaped = true;
            } else if (c == QLatin1Char('"')) {
                inDouble = false;
            }
            continue;
        }
        if (inSingle) {
            // YAML 单引号串里只有 '' 是转义（表示一个单引号）
            if (c == QLatin1Char('\'')) {
                if (i + 1 < line.size() && line.at(i + 1) == QLatin1Char('\'')) {
                    ++i;
                } else {
                    inSingle = false;
                }
            }
            continue;
        }

        if (c == QLatin1Char('"')) {
            inDouble = true;
        } else if (c == QLatin1Char('\'')) {
            inSingle = true;
        } else if (c == QLatin1Char('#')
                   && (i == 0 || line.at(i - 1) == QLatin1Char(' ')
                       || line.at(i - 1) == QLatin1Char('\t'))) {
            return line.left(i);
        }
    }
    return line;
}

// 统计一行里未闭合的 [ / { 数量（引号内的括号不算）。
int flowDepthDelta(const QString &text)
{
    bool inSingle = false;
    bool inDouble = false;
    bool escaped = false;
    int depth = 0;

    for (qsizetype i = 0; i < text.size(); ++i) {
        const QChar c = text.at(i);
        if (inDouble) {
            if (escaped) {
                escaped = false;
            } else if (c == QLatin1Char('\\')) {
                escaped = true;
            } else if (c == QLatin1Char('"')) {
                inDouble = false;
            }
            continue;
        }
        if (inSingle) {
            if (c == QLatin1Char('\'')) {
                if (i + 1 < text.size() && text.at(i + 1) == QLatin1Char('\'')) {
                    ++i;
                } else {
                    inSingle = false;
                }
            }
            continue;
        }
        if (c == QLatin1Char('"')) {
            inDouble = true;
        } else if (c == QLatin1Char('\'')) {
            inSingle = true;
        } else if (c == QLatin1Char('[') || c == QLatin1Char('{')) {
            ++depth;
        } else if (c == QLatin1Char(']') || c == QLatin1Char('}')) {
            --depth;
        }
    }
    return depth;
}

bool isBlankOrDocMarker(const QString &trimmed)
{
    if (trimmed.isEmpty()) {
        return true;
    }
    if (trimmed == QLatin1String("---") || trimmed == QLatin1String("...")) {
        return true;
    }
    // `--- # comment` 形态
    if (trimmed.startsWith(QLatin1String("---")) || trimmed.startsWith(QLatin1String("..."))) {
        const QChar next = trimmed.size() > 3 ? trimmed.at(3) : QLatin1Char(' ');
        return next.isSpace();
    }
    return false;
}

// 一条逻辑行：缩进（空格数）、去掉缩进与注释后的正文、原始行号（1-based）
struct Line
{
    int indent = 0;
    QString text;
    int no = 0;
};

struct Parser
{
    QVector<Line> lines;
    QString error;
    int errorLine = 0;

    bool fail(int line, const QString &detail)
    {
        if (error.isEmpty()) {
            error = detail;
            errorLine = line;
        }
        return false;
    }

    // 把「未闭合的流式集合」拼成一条逻辑行。
    // 拼接时用空格连接，这样 `[a,\n b]` 与 `[a, b]` 等价（YAML 的折叠语义）。
    bool scan(const QString &text);

    Value parseBlock(qsizetype *index, int indent);
    Value parseMapping(qsizetype *index, int indent);
    Value parseSequence(qsizetype *index, int indent);
    Value parseInlineValue(const QString &text, int lineNo, bool *ok);

    // 从 "key: rest" 里切出 key 与 rest。找不到顶层冒号返回 false。
    static bool splitKeyValue(const QString &text, QString *key, QString *rest);
    // 序列项 `- foo` 里切掉 "- " 前缀，返回剩余部分与其相对于原行的列偏移。
    static bool splitSeqIndicator(const QString &text, QString *rest, int *columnOffset);
};

// ---------------------------------------------------------------------------
// 流式标量 / 集合解析（[ ] { } 内部）
// ---------------------------------------------------------------------------
struct FlowParser
{
    const QString &text;
    int lineNo = 0;
    qsizetype pos = 0;
    QString error;
    // 当前所在的流式集合层数。**0 = 顶层纯量**（`key: 值` 的值部分）。
    //
    // 为什么必须区分：YAML 里 ',' ']' '}' 只在流式集合内是分隔符。
    // 顶层的 `rules: [MATCH,DIRECT]` 的括号内是流式，逗号是分隔符；
    // 但 `- MATCH,自动选择` 是一条**块序列的纯量项**，整串（含逗号）就是一个值。
    // 早期版本不分层，把 `MATCH,自动选择` 截成 `MATCH` 并在后面报
    // "值后面还有无法识别的内容" —— 一份正常的 Clash 配置直接导不进来。
    int depth = 0;

    explicit FlowParser(const QString &t, int no) : text(t), lineNo(no) {}

    void skipSpaces()
    {
        while (pos < text.size() && (text.at(pos) == QLatin1Char(' ')
                                     || text.at(pos) == QLatin1Char('\t')
                                     || text.at(pos) == QLatin1Char('\n'))) {
            ++pos;
        }
    }

    bool atEnd() const { return pos >= text.size(); }
    QChar peek() const { return pos < text.size() ? text.at(pos) : QChar(); }
    bool consume(QChar c)
    {
        skipSpaces();
        if (peek() == c) {
            ++pos;
            return true;
        }
        return false;
    }

    // 双引号串：支持 \\ \" \n \t \r \0 \uXXXX \xXX
    QString parseDoubleQuoted()
    {
        ++pos; // 吃掉开引号
        QString out;
        while (pos < text.size()) {
            const QChar c = text.at(pos++);
            if (c == QLatin1Char('"')) {
                return out;
            }
            if (c != QLatin1Char('\\')) {
                out.append(c);
                continue;
            }
            if (pos >= text.size()) {
                break;
            }
            const QChar e = text.at(pos++);
            switch (e.unicode()) {
            case 'n': out.append(QLatin1Char('\n')); break;
            case 't': out.append(QLatin1Char('\t')); break;
            case 'r': out.append(QLatin1Char('\r')); break;
            case '0': out.append(QChar(u'\0')); break;
            case '\\': out.append(QLatin1Char('\\')); break;
            case '"': out.append(QLatin1Char('"')); break;
            case '/': out.append(QLatin1Char('/')); break;
            case 'u': {
                // \uXXXX：四位十六进制。**必须用 QString::fromUtf16 之外的直白路径**，
                // 因为这里是逐字符追加，代理对由两个 \u 转义各自追加后自然拼成。
                if (pos + 4 <= text.size()) {
                    bool ok = false;
                    const uint code = text.mid(pos, 4).toUInt(&ok, 16);
                    if (ok && code <= 0xFFFF) {
                        out.append(QChar(static_cast<char16_t>(code)));
                        pos += 4;
                        break;
                    }
                }
                // 不是合法 \uXXXX：按 YAML 的宽容口径保留 'u'（后面四位原样跟着走）
                out.append(QLatin1Char('u'));
                break;
            }
            default:
                // 未知转义：原样保留反斜杠后的字符（YAML 会报错，这里宽容）
                out.append(e);
                break;
            }
        }
        error = QStringLiteral("双引号字符串没有闭合");
        return QString();
    }

    QString parseSingleQuoted()
    {
        ++pos;
        QString out;
        while (pos < text.size()) {
            const QChar c = text.at(pos++);
            if (c == QLatin1Char('\'')) {
                if (pos < text.size() && text.at(pos) == QLatin1Char('\'')) {
                    ++pos;
                    out.append(QLatin1Char('\''));
                    continue;
                }
                return out;
            }
            out.append(c);
        }
        error = QStringLiteral("单引号字符串没有闭合");
        return QString();
    }

    // 纯量：到 , ] } 或行尾为止（这些是流式上下文里的分隔符）
    QString parsePlain()
    {
        skipSpaces();
        const qsizetype start = pos;
        while (pos < text.size()) {
            const QChar c = text.at(pos);
            // 分隔符只在流式集合内部生效（见 depth 的注释）
            if (depth > 0) {
                if (c == QLatin1Char(',')) {
                    break;
                }
                if (c == QLatin1Char(']') || c == QLatin1Char('}')) {
                    break;
                }
            }
            ++pos;
        }
        return text.mid(start, pos - start).trimmed();
    }

    Value parseValue()
    {
        skipSpaces();
        if (atEnd()) {
            return Value::makeNull();
        }
        const QChar c = peek();
        if (c == QLatin1Char('[')) {
            return parseSeq();
        }
        if (c == QLatin1Char('{')) {
            return parseMap();
        }
        if (c == QLatin1Char('"')) {
            Value v = Value::makeString(parseDoubleQuoted());
            v.setLine(lineNo);
            return v;
        }
        if (c == QLatin1Char('\'')) {
            Value v = Value::makeString(parseSingleQuoted());
            v.setLine(lineNo);
            return v;
        }
        return makeScalar(parsePlain(), lineNo);
    }

    Value parseSeq()
    {
        Value out = Value::makeSeq();
        out.setLine(lineNo);
        ++pos; // '['
        ++depth;
        skipSpaces();
        if (peek() == QLatin1Char(']')) {
            ++pos;
            --depth;
            return out;
        }
        while (!atEnd()) {
            out.appendItem(parseValue());
            skipSpaces();
            if (consume(QLatin1Char(','))) {
                skipSpaces();
                if (peek() == QLatin1Char(']')) {
                    ++pos;
                    --depth;
                    return out;
                }
                continue;
            }
            if (consume(QLatin1Char(']'))) {
                --depth;
                return out;
            }
            error = QStringLiteral("流式序列缺少 ']'");
            return out;
        }
        error = QStringLiteral("流式序列没有闭合");
        return out;
    }

    Value parseMap()
    {
        Value out = Value::makeMap();
        out.setLine(lineNo);
        ++pos; // '{'
        ++depth;
        skipSpaces();
        if (peek() == QLatin1Char('}')) {
            ++pos;
            --depth;
            return out;
        }
        while (!atEnd()) {
            skipSpaces();
            QString key;
            if (peek() == QLatin1Char('"')) {
                key = parseDoubleQuoted();
            } else if (peek() == QLatin1Char('\'')) {
                key = parseSingleQuoted();
            } else {
                const qsizetype start = pos;
                while (pos < text.size() && text.at(pos) != QLatin1Char(':')
                       && text.at(pos) != QLatin1Char(',') && text.at(pos) != QLatin1Char('}')) {
                    ++pos;
                }
                key = text.mid(start, pos - start).trimmed();
            }
            if (consume(QLatin1Char(':'))) {
                out.setEntry(key, parseValue());
            } else {
                out.setEntry(key, Value::makeNull());
            }
            skipSpaces();
            if (consume(QLatin1Char(','))) {
                skipSpaces();
                if (peek() == QLatin1Char('}')) {
                    ++pos;
                    --depth;
                    return out;
                }
                continue;
            }
            if (consume(QLatin1Char('}'))) {
                --depth;
                return out;
            }
            error = QStringLiteral("流式映射缺少 '}'");
            return out;
        }
        error = QStringLiteral("流式映射没有闭合");
        return out;
    }

    // 纯量 → Value。只做 null / true / false 三种隐式类型（理由见文件头 ①）。
    static Value makeScalar(const QString &raw, int no)
    {
        const QString text = raw.trimmed();
        Value v;
        if (text.isEmpty() || text == QLatin1String("~") || text == QLatin1String("null")
            || text == QLatin1String("Null") || text == QLatin1String("NULL")) {
            v = Value::makeNull();
        } else if (text == QLatin1String("true") || text == QLatin1String("True")
                   || text == QLatin1String("TRUE")) {
            v = Value::makeBool(true);
        } else if (text == QLatin1String("false") || text == QLatin1String("False")
                   || text == QLatin1String("FALSE")) {
            v = Value::makeBool(false);
        } else {
            v = Value::makeString(text);
        }
        v.setLine(no);
        return v;
    }
};

bool Parser::scan(const QString &source)
{
    const QString normalized = QString(source).replace(QLatin1String("\r\n"), QLatin1String("\n"))
                                   .replace(QLatin1Char('\r'), QLatin1Char('\n'));
    const QStringList rawLines = normalized.split(QLatin1Char('\n'));

    QString pending;        // 跨行流式集合的累积缓冲
    int pendingIndent = 0;
    int pendingLineNo = 0;
    int pendingDepth = 0;

    for (qsizetype i = 0; i < rawLines.size(); ++i) {
        const int lineNo = static_cast<int>(i) + 1;
        const QString withoutComment = stripComment(rawLines.at(i));
        const QString trimmed = withoutComment.trimmed();

        // —— 续行：正在拼一个跨行的流式集合 ——
        if (pendingDepth > 0) {
            if (isBlankOrDocMarker(trimmed)) {
                continue;
            }
            pending += QLatin1Char(' ');
            pending += trimmed;
            pendingDepth += flowDepthDelta(trimmed);
            if (pendingDepth <= 0) {
                lines.append(Line{pendingIndent, pending, pendingLineNo});
                pending.clear();
                pendingDepth = 0;
            }
            continue;
        }

        if (isBlankOrDocMarker(trimmed)) {
            continue;
        }

        int indent = 0;
        while (indent < withoutComment.size() && withoutComment.at(indent) == QLatin1Char(' ')) {
            ++indent;
        }
        if (indent < withoutComment.size() && withoutComment.at(indent) == QLatin1Char('\t')) {
            return fail(lineNo, QStringLiteral("使用了制表符缩进（YAML 只允许空格）"));
        }

        const int depth = flowDepthDelta(trimmed);
        if (depth > 0) {
            pending = trimmed;
            pendingIndent = indent;
            pendingLineNo = lineNo;
            pendingDepth = depth;
            continue;
        }

        lines.append(Line{indent, trimmed, lineNo});
    }

    if (pendingDepth > 0) {
        return fail(pendingLineNo, QStringLiteral("流式集合跨行未闭合"));
    }
    return true;
}

bool Parser::splitKeyValue(const QString &text, QString *key, QString *rest)
{
    bool inSingle = false;
    bool inDouble = false;
    bool escaped = false;
    int flow = 0;

    for (qsizetype i = 0; i < text.size(); ++i) {
        const QChar c = text.at(i);
        if (inDouble) {
            if (escaped) {
                escaped = false;
            } else if (c == QLatin1Char('\\')) {
                escaped = true;
            } else if (c == QLatin1Char('"')) {
                inDouble = false;
            }
            continue;
        }
        if (inSingle) {
            if (c == QLatin1Char('\'')) {
                if (i + 1 < text.size() && text.at(i + 1) == QLatin1Char('\'')) {
                    ++i;
                } else {
                    inSingle = false;
                }
            }
            continue;
        }
        if (c == QLatin1Char('"')) {
            inDouble = true;
            continue;
        }
        if (c == QLatin1Char('\'')) {
            inSingle = true;
            continue;
        }
        if (c == QLatin1Char('[') || c == QLatin1Char('{')) {
            ++flow;
            continue;
        }
        if (c == QLatin1Char(']') || c == QLatin1Char('}')) {
            --flow;
            continue;
        }
        // 顶层冒号：后面必须是空白或行尾（`http://a` 里的冒号不算）
        if (c == QLatin1Char(':') && flow == 0) {
            const QChar next = (i + 1 < text.size()) ? text.at(i + 1) : QLatin1Char(' ');
            if (next.isSpace()) {
                if (key != nullptr) {
                    *key = text.left(i).trimmed();
                }
                if (rest != nullptr) {
                    *rest = text.mid(i + 1).trimmed();
                }
                return true;
            }
        }
    }
    return false;
}

bool Parser::splitSeqIndicator(const QString &text, QString *rest, int *columnOffset)
{
    if (!text.startsWith(QLatin1Char('-'))) {
        return false;
    }
    if (text.size() == 1) {
        if (rest != nullptr) {
            rest->clear();
        }
        if (columnOffset != nullptr) {
            *columnOffset = 1;
        }
        return true;
    }
    if (!text.at(1).isSpace()) {
        return false; // "-foo" 不是序列项，是负数字面量或普通标量
    }
    qsizetype i = 1;
    while (i < text.size() && text.at(i) == QLatin1Char(' ')) {
        ++i;
    }
    if (rest != nullptr) {
        *rest = text.mid(i).trimmed();
    }
    if (columnOffset != nullptr) {
        *columnOffset = static_cast<int>(i);
    }
    return true;
}

Value Parser::parseInlineValue(const QString &text, int lineNo, bool *ok)
{
    // 锚点 / 别名：`&name` / `*name` 出现在**值**的位置（键的位置由 parseMapping 挡）。
    // 明确不支持 —— 必须报错而不是把它当普通字符串跑下去：
    // 一份带锚点复用的 Clash 配置，如果被"尽力解析"，别名节点会变成
    // 名字叫 "*x" 的空节点，用户看到一堆连不上的假节点，比直接报格式错糟得多。
    const QString head = text.trimmed();
    if (head.startsWith(QLatin1Char('&')) || head.startsWith(QLatin1Char('*'))) {
        if (ok != nullptr) {
            *ok = false;
        }
        fail(lineNo, QStringLiteral("不支持 YAML 锚点/别名（& 或 *）"));
        return Value::makeNull();
    }

    FlowParser flow(text, lineNo);
    Value v = flow.parseValue();
    if (!flow.error.isEmpty()) {
        if (ok != nullptr) {
            *ok = false;
        }
        fail(lineNo, flow.error);
        return Value::makeNull();
    }
    // 流式解析必须吃掉整段（允许尾随空白）
    flow.skipSpaces();
    if (!flow.atEnd()) {
        if (ok != nullptr) {
            *ok = false;
        }
        fail(lineNo, QStringLiteral("值后面还有无法识别的内容"));
        return Value::makeNull();
    }
    if (ok != nullptr) {
        *ok = true;
    }
    return v;
}

Value Parser::parseMapping(qsizetype *index, int indent)
{
    Value out = Value::makeMap();
    while (*index < lines.size()) {
        const Line &line = lines.at(*index);
        if (line.indent < indent) {
            break;
        }
        if (line.indent > indent) {
            fail(line.no, QStringLiteral("缩进比所在层更深，无法判断归属"));
            break;
        }
        if (line.text.startsWith(QLatin1Char('-'))) {
            // 同一层里映射与序列混排：YAML 语法错误
            fail(line.no, QStringLiteral("同一层里同时出现映射与序列项"));
            break;
        }

        QString key;
        QString rest;
        if (!splitKeyValue(line.text, &key, &rest)) {
            fail(line.no, QStringLiteral("这一行不是合法的 \"键: 值\" 形式"));
            break;
        }
        if (key.isEmpty()) {
            fail(line.no, QStringLiteral("键为空"));
            break;
        }
        if (key == QLatin1String("<<") || key.startsWith(QLatin1Char('&'))
            || key.startsWith(QLatin1Char('*'))) {
            fail(line.no, QStringLiteral("不支持 YAML 锚点/别名/合并键（<< & *）"));
            break;
        }

        const int thisNo = line.no;
        ++(*index);

        Value child;
        if (rest.isEmpty()) {
            // "key:" 后面可能跟子块（缩进更深），也可能是空值
            if (*index < lines.size() && lines.at(*index).indent > indent) {
                child = parseBlock(index, lines.at(*index).indent);
            } else {
                child = Value::makeNull();
            }
        } else if (rest.startsWith(QLatin1Char('|')) || rest.startsWith(QLatin1Char('>'))) {
            fail(thisNo, QStringLiteral("不支持 YAML 块标量（| 或 >）"));
            break;
        } else {
            bool ok = false;
            child = parseInlineValue(rest, thisNo, &ok);
            if (!ok) {
                break;
            }
        }
        child.setLine(child.line() != 0 ? child.line() : thisNo);
        out.setEntry(key, child);
    }
    return out;
}

Value Parser::parseSequence(qsizetype *index, int indent)
{
    Value out = Value::makeSeq();
    while (*index < lines.size()) {
        const Line &line = lines.at(*index);
        if (line.indent < indent) {
            break;
        }
        if (line.indent > indent) {
            fail(line.no, QStringLiteral("序列项的缩进比序列本身更深"));
            break;
        }
        QString rest;
        int columnOffset = 0;
        if (!splitSeqIndicator(line.text, &rest, &columnOffset)) {
            break; // 这一层已经不再是序列，交回上层
        }

        const int thisNo = line.no;
        ++(*index);

        if (rest.isEmpty()) {
            // `-` 单独一行：子块在下面
            if (*index < lines.size() && lines.at(*index).indent > indent) {
                out.appendItem(parseBlock(index, lines.at(*index).indent));
            } else {
                Value v = Value::makeNull();
                v.setLine(thisNo);
                out.appendItem(v);
            }
            continue;
        }

        // `- key: value`：序列项**内联了映射的第一个键**。
        // 这里必须把后续同层的键也收进同一个映射，否则
        //     - name: a
        //       type: vless
        // 会变成两个序列项 —— 而 Clash 订阅里每个节点都是这个形态。
        QString key;
        QString keyRest;
        if (splitKeyValue(rest, &key, &keyRest) && !key.isEmpty()
            && !key.startsWith(QLatin1Char('&')) && !key.startsWith(QLatin1Char('*'))) {
            const int itemIndent = indent + columnOffset;

            Value item = Value::makeMap();
            item.setLine(thisNo);

            Value child;
            if (keyRest.isEmpty()) {
                if (*index < lines.size() && lines.at(*index).indent > itemIndent) {
                    child = parseBlock(index, lines.at(*index).indent);
                } else {
                    child = Value::makeNull();
                }
            } else {
                bool ok = false;
                child = parseInlineValue(keyRest, thisNo, &ok);
                if (!ok) {
                    return out;
                }
            }
            item.setEntry(key, child);

            // 同一项的后续键（缩进 == itemIndent）
            while (*index < lines.size() && lines.at(*index).indent == itemIndent
                   && !lines.at(*index).text.startsWith(QLatin1Char('-'))) {
                const Line &cont = lines.at(*index);
                QString contKey;
                QString contRest;
                if (!splitKeyValue(cont.text, &contKey, &contRest)) {
                    fail(cont.no, QStringLiteral("序列项里的这一行不是 \"键: 值\" 形式"));
                    break;
                }
                const int contNo = cont.no;
                ++(*index);
                Value contChild;
                if (contRest.isEmpty()) {
                    if (*index < lines.size() && lines.at(*index).indent > itemIndent) {
                        contChild = parseBlock(index, lines.at(*index).indent);
                    } else {
                        contChild = Value::makeNull();
                    }
                } else if (contRest.startsWith(QLatin1Char('|'))
                           || contRest.startsWith(QLatin1Char('>'))) {
                    fail(contNo, QStringLiteral("不支持 YAML 块标量（| 或 >）"));
                    break;
                } else {
                    bool ok = false;
                    contChild = parseInlineValue(contRest, contNo, &ok);
                    if (!ok) {
                        break;
                    }
                }
                contChild.setLine(contChild.line() != 0 ? contChild.line() : contNo);
                item.setEntry(contKey, contChild);
            }
            out.appendItem(item);
            continue;
        }

        // 普通标量项
        bool ok = false;
        Value v = parseInlineValue(rest, thisNo, &ok);
        if (!ok) {
            break;
        }
        if (v.line() == 0) {
            v.setLine(thisNo);
        }
        out.appendItem(v);
    }
    return out;
}

Value Parser::parseBlock(qsizetype *index, int indent)
{
    if (*index >= lines.size()) {
        return Value::makeNull();
    }
    if (lines.at(*index).text.startsWith(QLatin1Char('-'))) {
        return parseSequence(index, indent);
    }
    return parseMapping(index, indent);
}

} // namespace

// ============================================================================
// Value
// ============================================================================

const Value *Value::find(const QString &key) const
{
    if (m_kind != Kind::Map) {
        return nullptr;
    }
    for (const auto &entry : m_map) {
        if (entry.first == key) {
            return &entry.second;
        }
    }
    return nullptr;
}

QString Value::asString() const
{
    switch (m_kind) {
    case Kind::Null:
        return QString();
    case Kind::Bool:
        return m_bool ? QStringLiteral("true") : QStringLiteral("false");
    case Kind::Number: {
        // 端口这类整数不要输出 "443.000000"
        if (std::abs(m_number - std::llround(m_number)) < 1e-9) {
            return QString::number(static_cast<qlonglong>(std::llround(m_number)));
        }
        return QString::number(m_number);
    }
    case Kind::String:
        return m_string;
    case Kind::Seq:
    case Kind::Map:
        return QString();
    }
    return QString();
}

bool Value::asInt(int *out) const
{
    if (m_kind == Kind::Number) {
        const auto value = static_cast<int>(std::llround(m_number));
        if (out != nullptr) {
            *out = value;
        }
        return true;
    }
    bool ok = false;
    const int value = asString().trimmed().toInt(&ok);
    if (!ok) {
        return false;
    }
    if (out != nullptr) {
        *out = value;
    }
    return true;
}

bool Value::asBool(bool *out) const
{
    if (m_kind == Kind::Bool) {
        if (out != nullptr) {
            *out = m_bool;
        }
        return true;
    }
    const QString text = asString().trimmed().toLower();
    // 兼容 YAML 1.1 的布尔写法：Clash 配置里 `udp: yes` / `tfo: on` 都出现过。
    if (text == QLatin1String("true") || text == QLatin1String("yes")
        || text == QLatin1String("on") || text == QLatin1String("1")) {
        if (out != nullptr) {
            *out = true;
        }
        return true;
    }
    if (text == QLatin1String("false") || text == QLatin1String("no")
        || text == QLatin1String("off") || text == QLatin1String("0")) {
        if (out != nullptr) {
            *out = false;
        }
        return true;
    }
    return false;
}

Value Value::makeNull()
{
    return Value();
}

Value Value::makeBool(bool v)
{
    Value value;
    value.m_kind = Kind::Bool;
    value.m_bool = v;
    return value;
}

Value Value::makeNumber(double v)
{
    Value value;
    value.m_kind = Kind::Number;
    value.m_number = v;
    return value;
}

Value Value::makeString(const QString &v)
{
    Value value;
    value.m_kind = Kind::String;
    value.m_string = v;
    return value;
}

Value Value::makeSeq()
{
    Value value;
    value.m_kind = Kind::Seq;
    return value;
}

Value Value::makeMap()
{
    Value value;
    value.m_kind = Kind::Map;
    return value;
}

void Value::setEntry(const QString &key, const Value &v)
{
    if (m_kind != Kind::Map) {
        *this = makeMap();
    }
    for (auto &entry : m_map) {
        if (entry.first == key) {
            entry.second = v;
            return;
        }
    }
    m_map.append({key, v});
}

// ============================================================================
// 公开入口
// ============================================================================

Document parse(const QString &text)
{
    Document doc;
    Parser parser;
    if (!parser.scan(text)) {
        doc.errorDetail = parser.error;
        doc.errorLine = parser.errorLine;
        return doc;
    }
    if (parser.lines.isEmpty()) {
        doc.errorDetail = QStringLiteral("YAML 正文没有任何有效行");
        return doc;
    }

    qsizetype index = 0;
    // 顶层允许首行有缩进（有些导出器会在整份文档前加两格），
    // 以第一条有效行的缩进作为顶层缩进 —— 这只影响"根块从哪开始"，
    // 不影响任何层级关系（层级一律由**相对**缩进决定）。
    const int rootIndent = parser.lines.first().indent;
    Value root = parser.parseBlock(&index, rootIndent);

    if (!parser.error.isEmpty()) {
        doc.errorDetail = parser.error;
        doc.errorLine = parser.errorLine;
        return doc;
    }
    if (index < parser.lines.size()) {
        doc.errorDetail = QStringLiteral("第 %1 行之后的缩进无法归属到任何块")
                              .arg(parser.lines.at(index).no);
        doc.errorLine = parser.lines.at(index).no;
        return doc;
    }

    doc.ok = true;
    doc.root = root;
    return doc;
}

bool looksLikeClashYaml(const QString &text)
{
    // 只看行首（顶格或两格内）出现的关键键。
    // 判据刻意保守：宁可让调用方走"无法识别"分支，也不要把一份
    // 恰好含 "proxies:" 字样的普通文本当成配置解析出半个节点表。
    static const QStringList kMarkers = {
        QStringLiteral("proxies:"),
        QStringLiteral("proxy-providers:"),
        QStringLiteral("proxy-groups:"),
    };
    const QStringList lines = QString(text).replace(QLatin1String("\r\n"), QLatin1String("\n"))
                                  .split(QLatin1Char('\n'));
    bool sawTopLevelKey = false;
    bool sawModeOrPort = false;
    for (const QString &raw : lines) {
        const QString trimmed = stripComment(raw).trimmed();
        if (trimmed.isEmpty()) {
            continue;
        }
        for (const QString &marker : kMarkers) {
            if (trimmed == marker) {
                return true;
            }
        }
        if (trimmed.startsWith(QLatin1String("mixed-port:"))
            || trimmed.startsWith(QLatin1String("socks-port:"))
            || trimmed.startsWith(QLatin1String("mode:"))) {
            sawModeOrPort = true;
        }
        if (trimmed == QLatin1String("rules:") || trimmed.startsWith(QLatin1String("rule-providers:"))) {
            sawTopLevelKey = true;
        }
    }
    // `port:` + `mode:` + `rules:` 是 Clash 配置的骨架，三者齐了也认。
    return sawModeOrPort && sawTopLevelKey;
}

} // namespace YamlLite
