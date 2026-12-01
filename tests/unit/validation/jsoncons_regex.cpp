// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

// Schema regex bridge, based on an earlier experiment. This is separate from the
// function dialect parser: JSON Schema assets need Unicode property escapes.
#include <QRegularExpression>
#include <QStringDecoder>
#include <functional>
#include <stdexcept>
#include <string>
#include <vector>

namespace a2ui::crosscheck {
namespace {
using Range = std::pair<uint, uint>;
static std::vector<Range> classRanges(QChar c)
{
    std::vector<Range> ranges;
    switch (c.toLower().unicode()) {
    case 'd': ranges = {{48, 57}}; break;
    case 'w': ranges = {{48, 57}, {65, 90}, {95, 95}, {97, 122}}; break;
    case 's':
        ranges = {{9, 13}, {32, 32}, {160, 160}, {5760, 5760}, {8192, 8202},
                  {8232, 8233}, {8239, 8239}, {8287, 8287}, {12288, 12288}, {65279, 65279}};
        break;
    }
    if (!c.isUpper()) return ranges;
    std::vector<Range> inverse;
    uint start = 0;
    for (auto [lo, hi] : ranges) {
        if (start < lo) inverse.emplace_back(start, lo - 1);
        start = hi + 1;
    }
    if (start <= 0x10ffff) inverse.emplace_back(start, 0x10ffff);
    return inverse;
}
static QString encode(const std::vector<Range> &ranges)
{
    QString result;
    for (auto [lo, hi] : ranges) {
        result += QStringLiteral("\\x{%1}").arg(lo, 0, 16);
        if (lo != hi) result += QStringLiteral("-\\x{%1}").arg(hi, 0, 16);
    }
    return result;
}
static QString ecmaToPcre(QStringView pattern)
{
    QString result;
    bool inClass = false;
    for (qsizetype i = 0; i < pattern.size(); ++i) {
        const auto c = pattern[i];
        if (c == QLatin1Char('\\')) {
            if (++i == pattern.size()) throw std::runtime_error("Trailing schema regex escape");
            const auto escape = pattern[i];
            if (QStringLiteral("dDwWsS").contains(escape)) {
                const auto body = encode(classRanges(escape));
                result += inClass ? body : QLatin1Char('[') + body + QLatin1Char(']');
            } else if (escape == QLatin1Char('/')) {
                result += escape;
            } else if ((escape == QLatin1Char('b') || escape == QLatin1Char('B')) && !inClass) {
                const QString boundary = QStringLiteral("(?:(?<=[A-Za-z0-9_])(?![A-Za-z0-9_])|(?<![A-Za-z0-9_])(?=[A-Za-z0-9_]))");
                result += escape == QLatin1Char('b') ? boundary : QStringLiteral("(?!%1)").arg(boundary);
            } else if (escape == QLatin1Char('u')) {
                QString hex;
                if (i + 1 < pattern.size() && pattern[i + 1] == QLatin1Char('{')) {
                    i += 2;
                    while (i < pattern.size() && pattern[i] != QLatin1Char('}')) hex += pattern[i++];
                    if (i >= pattern.size()) throw std::runtime_error("Bad schema Unicode escape");
                } else {
                    hex = pattern.mid(i + 1, 4).toString();
                    if (hex.size() != 4) throw std::runtime_error("Short schema Unicode escape");
                    i += 4;
                }
                result += QStringLiteral("\\x{%1}").arg(hex);
            } else if (QStringLiteral("zAZKRX").contains(escape)) {
                throw std::runtime_error("PCRE-only escape in schema regex");
            } else if (escape == QLatin1Char('v')) {
                result += QStringLiteral("\\x{b}"); // ECMA vertical tab, not PCRE vertical whitespace
            } else {
                result += QLatin1Char('\\'); result += escape;
            }
        } else if (c == QLatin1Char('[')) {
            inClass = true; result += c;
        } else if (c == QLatin1Char(']')) {
            inClass = false; result += c;
        } else if (!inClass && c == QLatin1Char('$')) {
            result += QStringLiteral("\\z");
        } else if (!inClass && c == QLatin1Char('.')) {
            result += QStringLiteral("[^\\x{a}\\x{d}\\x{2028}\\x{2029}]");
        } else {
            if (!inClass && c == QLatin1Char('(') && i + 1 < pattern.size() && pattern[i + 1] == QLatin1Char('*'))
                throw std::runtime_error("PCRE verb in schema regex");
            result += c;
        }
    }
    return result;
}
static QString exactUtf8(const std::string &value)
{
    QStringDecoder decoder(QStringDecoder::Utf8, QStringConverter::Flag::ConvertInitialBom);
    QString result = decoder(QByteArrayView(value.data(), qsizetype(value.size())));
    if (decoder.hasError()) throw std::runtime_error("Invalid UTF-8 schema pattern/value");
    return result;
}
}
std::function<bool(const std::string &)> compileSchemaPattern(const std::string &pattern)
{
    QRegularExpression re(QStringLiteral("(*LIMIT_MATCH=100000)(*LIMIT_DEPTH=1000)") + ecmaToPcre(exactUtf8(pattern)),
                          QRegularExpression::UseUnicodePropertiesOption);
    if (!re.isValid()) throw std::runtime_error("Schema pattern: " + re.errorString().toStdString());
    return [re](const std::string &value) {
        const auto match = re.match(exactUtf8(value));
        if (!match.isValid()) throw std::runtime_error("Schema regex work limit exceeded");
        return match.hasMatch();
    };
}
}
