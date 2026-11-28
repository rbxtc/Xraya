//
// Base64.cpp —— 宽容解码的唯一实现（CONTRACT.md §4.3）
//
// 实现顺序刻意与契约里的 ①→⑥ 一一对应，方便对照 review。
//

#include "Base64.h"

#include <QStringDecoder>

namespace {

// 允许出现在（归一化之后的）标准 base64 字母表里的字符。
// 说明：'=' 已在进入本函数前被剥掉，所以这里不接受它。
bool isBase64Alphabet(QChar c)
{
    const ushort u = c.unicode();
    return (u >= 'A' && u <= 'Z')
        || (u >= 'a' && u <= 'z')
        || (u >= '0' && u <= '9')
        || u == '+' || u == '/';
}

// 解出的字节是否可以当作"人可读文本"：
//   ① 严格 UTF-8（不合法就是二进制垃圾，订阅里不可能出现）；
//   ② 不含 NUL（含 NUL 说明解到了二进制 blob，如 zip/png）。
bool isHumanReadable(const QByteArray &raw)
{
    if (raw.contains('\0')) {
        return false;
    }
    // Qt 6.12 的 QStringDecoder 没有 "StrictConverter" 这个标志位；
    // 它在遇到非法 UTF-8 序列时会把 invalidChars 累加，hasError() 即由此派生。
    // 所以：默认 Flag + decode 后查 hasError() 就是严格的 UTF-8 校验。
    QStringDecoder decoder(QStringDecoder::Utf8);
    const QString decoded = decoder.decode(raw);
    return !decoder.hasError() && !decoded.isEmpty();
}

} // namespace

namespace Base64 {

bool decode(const QString &in, QByteArray *out)
{
    if (out != nullptr) {
        out->clear();
    }
    if (in.isEmpty()) {
        return false;
    }

    // ① + ②：字母表归一化 & 去空白。一次遍历完成，顺带做 ④ 的字符集校验。
    QString normalized;
    normalized.reserve(in.size());
    bool sawIllegalChar = false;
    for (const QChar c : in) {
        if (c.isSpace()) {
            continue; // 折行、制表符、全角空格都在这儿丢掉
        }
        if (c == u'=') {
            continue; // padding 一会儿按长度自己补，原有的先剥掉
        }
        const QChar effective = (c == u'-') ? QChar(u'+')
                              : (c == u'_') ? QChar(u'/')
                                            : c;
        if (!isBase64Alphabet(effective)) {
            sawIllegalChar = true;
        }
        normalized.append(effective);
    }

    // ④ 含非字母表字符 → 显式拒绝。
    //    这一步不能省：Qt 的默认解码器会**静默丢字符**继续解，
    //    结果就是"坏订阅解出看似成功的垃圾"（契约 §4.3 第 ⑤ 行的实测依据）。
    if (sawIllegalChar) {
        return false;
    }

    // ③ 补 padding：len%4 只能是 0/2/3；==1 在 base64 里数学上不可能合法。
    const int remainder = static_cast<int>(normalized.size() % 4);
    if (remainder == 1) {
        return false;
    }
    if (remainder == 2) {
        normalized.append(QStringLiteral("=="));
    } else if (remainder == 3) {
        normalized.append(QLatin1Char('='));
    }
    if (normalized.isEmpty()) {
        return false;
    }

    // ⑤ 真正解码。用 Base64Encoding 明确"允许 = 填充"。
    const QByteArray raw = QByteArray::fromBase64(normalized.toLatin1(),
                                                 QByteArray::Base64Encoding);
    if (raw.isEmpty()) {
        return false;
    }

    // ⑥ 解出来的必须是人可读文本。
    if (!isHumanReadable(raw)) {
        return false;
    }

    if (out != nullptr) {
        *out = raw;
    }
    return true;
}

QString encodeUrlSafe(const QByteArray &in)
{
    // Base64UrlEncoding：+ → -、/ → _；OmitTrailingEquals：不带 padding。
    return QString::fromLatin1(in.toBase64(QByteArray::Base64UrlEncoding
                                          | QByteArray::OmitTrailingEquals));
}

bool looksLikeBase64(const QString &s)
{
    QByteArray ignored;
    return decode(s, &ignored);
}

} // namespace Base64
