#include "QrCode.h"

#include <QByteArray>
#include <QPainter>

#include <algorithm>
#include <cstdint>
#include <vector>

namespace {

constexpr int kEccPerBlock[QrCode::kMaxVersion + 1] = {
    0, 10, 16, 26, 18, 24, 16, 18, 22, 22, 26,
    30, 22, 22, 24, 24, 28, 28, 26, 26, 30,
};
constexpr int kEccBlocks[QrCode::kMaxVersion + 1] = {
    0, 1, 1, 1, 2, 2, 4, 4, 4, 5, 5,
    5, 8, 9, 9, 10, 10, 11, 13, 14, 16,
};

struct Spec {
    int version = 0;
    int size = 0;
    int totalCodewords = 0;
    int dataCodewords = 0;
    int eccPerBlock = 0;
    int blocks = 0;
};

int rawDataModules(int version)
{
    int result = (16 * version + 128) * version + 64;
    if (version >= 2) {
        const int numAlign = version / 7 + 2;
        result -= (25 * numAlign - 10) * numAlign - 55;
        if (version >= 7)
            result -= 36;
    }
    return result;
}

Spec specForVersion(int version)
{
    Spec spec;
    spec.version = version;
    spec.size = version * 4 + 17;
    spec.totalCodewords = rawDataModules(version) / 8;
    spec.eccPerBlock = kEccPerBlock[version];
    spec.blocks = kEccBlocks[version];
    spec.dataCodewords = spec.totalCodewords - spec.eccPerBlock * spec.blocks;
    return spec;
}

Spec chooseSpec(int byteLength)
{
    for (int version = 1; version <= QrCode::kMaxVersion; ++version) {
        const Spec spec = specForVersion(version);
        const int countBits = version <= 9 ? 8 : 16;
        const int needBits = 4 + countBits + byteLength * 8;
        if (needBits <= spec.dataCodewords * 8)
            return spec;
    }
    return Spec{};
}

void appendBits(std::vector<bool> *bits, uint32_t value, int length)
{
    for (int i = length - 1; i >= 0; --i)
        bits->push_back(((value >> i) & 1u) != 0);
}

struct Galois
{
    uint8_t exp[512]{};
    uint8_t log[256]{};

    Galois()
    {
        int x = 1;
        for (int i = 0; i < 255; ++i) {
            exp[i] = static_cast<uint8_t>(x);
            log[x] = static_cast<uint8_t>(i);
            x <<= 1;
            if (x & 0x100)
                x ^= 0x11D;
        }
        for (int i = 255; i < 512; ++i)
            exp[i] = exp[i - 255];
    }

    uint8_t multiply(uint8_t a, uint8_t b) const
    {
        if (a == 0 || b == 0)
            return 0;
        return exp[static_cast<int>(log[a]) + static_cast<int>(log[b])];
    }
};

const Galois &galois()
{
    static const Galois g;
    return g;
}

std::vector<uint8_t> reedSolomon(const std::vector<uint8_t> &data, int eccLength)
{
    const Galois &gf = galois();
    std::vector<uint8_t> generator{1};
    for (int i = 0; i < eccLength; ++i) {
        std::vector<uint8_t> next(generator.size() + 1, 0);
        const uint8_t factor = gf.exp[i];
        next[0] = generator[0];
        for (size_t j = 1; j < generator.size(); ++j)
            next[j] = static_cast<uint8_t>(generator[j] ^ gf.multiply(generator[j - 1], factor));
        next[generator.size()] = gf.multiply(generator.back(), factor);
        generator = std::move(next);
    }

    std::vector<uint8_t> remainder(eccLength, 0);
    for (uint8_t byte : data) {
        const uint8_t factor = static_cast<uint8_t>(byte ^ remainder.front());
        remainder.erase(remainder.begin());
        remainder.push_back(0);
        for (int i = 0; i < eccLength; ++i)
            remainder[i] = static_cast<uint8_t>(remainder[i] ^ gf.multiply(generator[i + 1], factor));
    }
    return remainder;
}

std::vector<uint8_t> buildCodewords(const QByteArray &payload, const Spec &spec)
{
    std::vector<bool> bits;
    bits.reserve(spec.dataCodewords * 8);
    appendBits(&bits, 0x4, 4);
    appendBits(&bits, static_cast<uint32_t>(payload.size()), spec.version <= 9 ? 8 : 16);
    for (char byte : payload)
        appendBits(&bits, static_cast<uint8_t>(byte), 8);

    const int capacityBits = spec.dataCodewords * 8;
    for (int i = 0; i < 4 && static_cast<int>(bits.size()) < capacityBits; ++i)
        bits.push_back(false);
    while (bits.size() % 8 != 0)
        bits.push_back(false);
    for (int pad = 0; static_cast<int>(bits.size()) < capacityBits; pad ^= 1)
        appendBits(&bits, pad == 0 ? 0xEC : 0x11, 8);

    std::vector<uint8_t> data;
    data.reserve(spec.dataCodewords);
    for (size_t i = 0; i < bits.size(); i += 8) {
        uint8_t value = 0;
        for (int j = 0; j < 8; ++j)
            value = static_cast<uint8_t>((value << 1) | (bits[i + j] ? 1 : 0));
        data.push_back(value);
    }

    const int shortLen = spec.dataCodewords / spec.blocks;
    const int numLong = spec.dataCodewords % spec.blocks;
    const int numShort = spec.blocks - numLong;

    std::vector<std::vector<uint8_t>> dataBlocks;
    std::vector<std::vector<uint8_t>> eccBlocks;
    dataBlocks.reserve(spec.blocks);
    eccBlocks.reserve(spec.blocks);
    int offset = 0;
    for (int i = 0; i < spec.blocks; ++i) {
        const int length = shortLen + (i >= numShort ? 1 : 0);
        std::vector<uint8_t> block(data.begin() + offset, data.begin() + offset + length);
        offset += length;
        eccBlocks.push_back(reedSolomon(block, spec.eccPerBlock));
        dataBlocks.push_back(std::move(block));
    }

    std::vector<uint8_t> result;
    result.reserve(spec.totalCodewords);
    const int maxLength = shortLen + (numLong > 0 ? 1 : 0);
    for (int i = 0; i < maxLength; ++i) {
        for (int b = 0; b < spec.blocks; ++b) {
            const int length = shortLen + (b >= numShort ? 1 : 0);
            if (i < length)
                result.push_back(dataBlocks[b][i]);
        }
    }
    for (int i = 0; i < spec.eccPerBlock; ++i) {
        for (int b = 0; b < spec.blocks; ++b)
            result.push_back(eccBlocks[b][i]);
    }
    return result;
}

class MatrixBuilder
{
public:
    explicit MatrixBuilder(const Spec &spec)
        : m_spec(spec)
        , m_modules(spec.size, std::vector<bool>(spec.size, false))
        , m_function(spec.size, std::vector<bool>(spec.size, false))
    {
    }

    void draw()
    {
        drawFinder(0, 0);
        drawFinder(m_spec.size - 7, 0);
        drawFinder(0, m_spec.size - 7);

        for (int i = 8; i < m_spec.size - 8; ++i) {
            setFunction(i, 6, i % 2 == 0);
            setFunction(6, i, i % 2 == 0);
        }

        const std::vector<int> align = alignmentPositions();
        for (int y : align) {
            for (int x : align) {
                const bool corner = (x == 6 && y == 6)
                                    || (x == 6 && y == m_spec.size - 7)
                                    || (x == m_spec.size - 7 && y == 6);
                if (!corner)
                    drawAlignment(x, y);
            }
        }

        drawFormatBits(formatBits());
        if (m_spec.version >= 7)
            drawVersionBits();
    }

    void drawData(const std::vector<uint8_t> &codewords)
    {
        std::vector<bool> bits;
        bits.reserve(codewords.size() * 8);
        for (uint8_t byte : codewords) {
            for (int i = 7; i >= 0; --i)
                bits.push_back(((byte >> i) & 1u) != 0);
        }

        size_t index = 0;
        for (int right = m_spec.size - 1; right >= 1; right -= 2) {
            if (right == 6)
                right = 5;
            for (int vertical = 0; vertical < m_spec.size; ++vertical) {
                for (int j = 0; j < 2; ++j) {
                    const int x = right - j;
                    const int y = ((right + 1) & 2) == 0 ? m_spec.size - 1 - vertical : vertical;
                    if (!m_function[y][x] && index < bits.size()) {
                        m_modules[y][x] = bits[index];
                        ++index;
                    }
                }
            }
        }

        for (int y = 0; y < m_spec.size; ++y) {
            for (int x = 0; x < m_spec.size; ++x) {
                if (!m_function[y][x] && (x + y) % 2 == 0)
                    m_modules[y][x] = !m_modules[y][x];
            }
        }
    }

    QVector<QVector<bool>> toVector() const
    {
        QVector<QVector<bool>> out;
        out.reserve(m_spec.size);
        for (int y = 0; y < m_spec.size; ++y) {
            QVector<bool> row;
            row.reserve(m_spec.size);
            for (int x = 0; x < m_spec.size; ++x)
                row.append(m_modules[y][x]);
            out.append(row);
        }
        return out;
    }

private:
    void setFunction(int x, int y, bool dark)
    {
        if (x < 0 || y < 0 || x >= m_spec.size || y >= m_spec.size)
            return;
        m_modules[y][x] = dark;
        m_function[y][x] = true;
    }

    void drawFinder(int left, int top)
    {
        for (int dy = -1; dy <= 7; ++dy) {
            for (int dx = -1; dx <= 7; ++dx) {
                const int distance = std::max(std::abs(dx - 3), std::abs(dy - 3));
                setFunction(left + dx, top + dy, distance != 2 && distance != 4);
            }
        }
    }

    void drawAlignment(int centerX, int centerY)
    {
        for (int dy = -2; dy <= 2; ++dy) {
            for (int dx = -2; dx <= 2; ++dx) {
                const int distance = std::max(std::abs(dx), std::abs(dy));
                setFunction(centerX + dx, centerY + dy, distance != 1);
            }
        }
    }

    std::vector<int> alignmentPositions() const
    {
        const int version = m_spec.version;
        if (version == 1)
            return {};
        const int numAlign = version / 7 + 2;
        const int step = (version == 32)
                             ? 26
                             : (version * 4 + numAlign * 2 + 1) / (numAlign * 2 - 2) * 2;
        std::vector<int> result;
        result.reserve(numAlign);
        result.push_back(6);
        for (int pos = m_spec.size - 7; static_cast<int>(result.size()) < numAlign; pos -= step)
            result.insert(result.begin() + 1, pos);
        return result;
    }

    void drawFormatBits(uint32_t bits)
    {
        for (int i = 0; i <= 5; ++i)
            setFunction(8, i, ((bits >> i) & 1u) != 0);
        setFunction(8, 7, ((bits >> 6) & 1u) != 0);
        setFunction(8, 8, ((bits >> 7) & 1u) != 0);
        setFunction(7, 8, ((bits >> 8) & 1u) != 0);
        for (int i = 9; i < 15; ++i)
            setFunction(14 - i, 8, ((bits >> i) & 1u) != 0);

        for (int i = 0; i < 8; ++i)
            setFunction(m_spec.size - 1 - i, 8, ((bits >> i) & 1u) != 0);
        for (int i = 8; i < 15; ++i)
            setFunction(8, m_spec.size - 15 + i, ((bits >> i) & 1u) != 0);
        setFunction(8, m_spec.size - 8, true);
    }

    uint32_t formatBits() const
    {
        const uint32_t data = 0;
        uint32_t remainder = data;
        for (int i = 0; i < 10; ++i)
            remainder = (remainder << 1) ^ ((remainder >> 9) * 0x537u);
        return ((data << 10) | remainder) ^ 0x5412u;
    }

    void drawVersionBits()
    {
        uint32_t remainder = static_cast<uint32_t>(m_spec.version);
        for (int i = 0; i < 12; ++i)
            remainder = (remainder << 1) ^ ((remainder >> 11) * 0x1F25u);
        const uint32_t bits = (static_cast<uint32_t>(m_spec.version) << 12) | remainder;
        for (int i = 0; i < 18; ++i) {
            const bool dark = ((bits >> i) & 1u) != 0;
            const int a = m_spec.size - 11 + i % 3;
            const int b = i / 3;
            setFunction(a, b, dark);
            setFunction(b, a, dark);
        }
    }

    Spec m_spec;
    std::vector<std::vector<bool>> m_modules;
    std::vector<std::vector<bool>> m_function;
};

} // namespace

namespace QrCode {

bool canEncode(const QString &text)
{
    if (text.isEmpty())
        return false;
    const QByteArray payload = text.toUtf8();
    return chooseSpec(payload.size()).version != 0;
}

QVector<QVector<bool>> matrix(const QString &text)
{
    if (text.isEmpty())
        return {};
    const QByteArray payload = text.toUtf8();
    const Spec spec = chooseSpec(payload.size());
    if (spec.version == 0)
        return {};

    MatrixBuilder builder(spec);
    builder.draw();
    builder.drawData(buildCodewords(payload, spec));
    return builder.toVector();
}

QImage encode(const QString &text, int scale, int quietZone, const QColor &foreground,
              const QColor &background)
{
    const QVector<QVector<bool>> modules = matrix(text);
    if (modules.isEmpty())
        return QImage();

    const int count = modules.size();
    const int scaleValue = qMax(1, scale);
    const int zone = qMax(0, quietZone);
    const int pixels = (count + zone * 2) * scaleValue;

    QImage image(pixels, pixels, QImage::Format_ARGB32_Premultiplied);
    image.fill(background);
    QPainter painter(&image);
    painter.setPen(Qt::NoPen);
    painter.setBrush(foreground);
    for (int y = 0; y < count; ++y) {
        for (int x = 0; x < count; ++x) {
            if (!modules[y][x])
                continue;
            painter.drawRect((x + zone) * scaleValue, (y + zone) * scaleValue, scaleValue,
                             scaleValue);
        }
    }
    painter.end();
    return image;
}

} // namespace QrCode
