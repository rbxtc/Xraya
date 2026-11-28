#pragma once
//
// YamlLite.h —— 只够解析 Clash / Mihomo 订阅正文的 YAML 子集（无第三方依赖）
//
// 【为什么自己写，而不是引入 yaml-cpp】
//   SPEC 开篇的硬约束是「不新增第三方库、不引入构建步骤、不要求用户改配置」。
//   用户画像（"我只会一点 C++，这个项目我也学不来"）决定了每加一个依赖，
//   将来他换机器 / 换发行版就要多折腾一次。而这里真正需要的只是：
//   把 `proxies:` 下面那串 **结构固定** 的映射读成树，别的 YAML 一律不关心。
//   ⇒ 所以本文件只实现"够用"的子集，遇到不支持的语法时**如实报错**，
//     绝不猜测、绝不"尽力解析"出一个看似正常的错值。
//
// 【支持的子集】（覆盖 mihomo/clash 订阅里出现过的全部写法）
//   · 块映射        key: value          缩进决定层级
//   · 块序列        - item              `- key: value` 这种"序列项内联首个键"也支持
//   · 流式集合      [a, b]   {k: v}      可嵌套，可跨行（跨行时按行拼接后整体解析）
//   · 标量          纯量 / 单引号 / 双引号（含 \n \t \\ \" \uXXXX 转义）
//   · 注释          # 到行尾（引号内的 # 不算注释）
//   · 空值          `key:` / `~` / `null` → Null
//   · 文档分隔符    `---` / `...` 忽略
//
// 【明确不支持，且**必须**以错误暴露】
//   · 锚点与别名 &a / *a、合并键 <<
//   · 块标量 | 和 >（Clash 订阅里只可能出现在注释性字段，不影响节点）
//   · 标签 !!str 之类、多文档合并
//   遇到这些时返回值仍是 ok=false + 人话原因，调用方据此跳过整份而不是产出半个节点表。
//
// 【为什么不复用 QJsonDocument】
//   YAML 不是 JSON 的子集：YAML 的 key 不带引号、缩进决定结构、可以有裸标量。
//   拿 JSON 解析器读 YAML 只会得到"整份无法识别"，对用户毫无帮助。
//

#include <QString>
#include <QVector>

namespace YamlLite {

// 一棵最小 YAML 值树。
//
// 用"有序 map"而不是 QHash：Clash 订阅里 `name` 常常排在最前面，
// 保持顺序能让"解析结果与源文件同序"，排障时一眼对得上，也方便单测断言。
class Value
{
public:
    enum class Kind {
        Null,    // 空 / ~ / null / 只有 key 没有值且无子块
        Bool,    // true / false / yes / no / on / off
        Number,  // 整数或浮点（订阅里端口、alterId 都是整数）
        String,  // 一切标量文本（含被引号包裹的）
        Seq,     // 序列
        Map,     // 映射
    };

    Value() = default;

    Kind kind() const { return m_kind; }
    bool isNull() const { return m_kind == Kind::Null; }
    bool isMap() const { return m_kind == Kind::Map; }
    bool isSeq() const { return m_kind == Kind::Seq; }
    bool isString() const { return m_kind == Kind::String; }
    bool isBool() const { return m_kind == Kind::Bool; }
    bool isNumber() const { return m_kind == Kind::Number; }

    // 字符串视图：非字符串类型返回空（调用方用 asString() 拿"尽量可用"的文本）
    const QString &string() const { return m_string; }
    bool boolean() const { return m_bool; }
    double number() const { return m_number; }

    const QVector<Value> &items() const { return m_seq; }
    const QVector<QPair<QString, Value>> &entries() const { return m_map; }

    // 取键。**大小写敏感**：Clash 的键是小写约定（`serverName` 与 `servername`
    // 在 mihomo 里是两个键），做大小写不敏感会掩盖真实拼写错误。
    const Value *find(const QString &key) const;

    // 便捷读取：任何类型都尽量给出一段文本（Bool→"true"，Number→"443"）。
    // 存在性判断请用 find()，不要用 "asString().isEmpty()" —— 空串是合法值。
    QString asString() const;

    // 数值视图：字符串里是纯数字时也接受（Clash 里 port 偶有写成 "443" 的）。
    bool asInt(int *out) const;
    bool asBool(bool *out) const;

    // 空值 / 缺键都返回 true —— 用来表达"这个字段没写"。
    bool isEmptyLike() const { return m_kind == Kind::Null
                                      || (m_kind == Kind::String && m_string.isEmpty()); }

    // 构造（仅解析器与测试使用）
    static Value makeNull();
    static Value makeBool(bool v);
    static Value makeNumber(double v);
    static Value makeString(const QString &v);
    static Value makeSeq();
    static Value makeMap();

    void appendItem(const Value &v) { m_seq.append(v); }
    void insertEntry(const QString &key, const Value &v) { m_map.append({key, v}); }
    // 覆盖同键（YAML 里重复键以最后一个为准，与主流实现一致）
    void setEntry(const QString &key, const Value &v);

    // 这一项在源文件里的起始行号（1-based；流式/构造值为 0）。
    // UI 的"第 N 行有问题"要指回原文，所以必须逐项带上。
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
    Value root;             // ok==true 时有效（顶层是 Map）
    QString errorDetail;    // ok==false 时有效：人话原因（不含原文内容）
    int errorLine = 0;      // 出问题的行号（1-based；0 表示整份层面）
};

// 解析整份 YAML。失败时 ok=false，且 root 不可用。
// **不抛异常**：内部所有失败都走 Document。
Document parse(const QString &text);

// 只需判断"这份正文像不像 YAML 配置"（不做完整解析，用于格式嗅探）。
// 判据：存在一个顶格的 `proxies:` / `proxy-providers:` 键，或顶格 `port:`+`mode:` 组合。
bool looksLikeClashYaml(const QString &text);

} // namespace YamlLite
