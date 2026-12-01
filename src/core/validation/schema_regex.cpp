// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

// Schema regex bridge. This is separate from the function dialect parser:
// JSON Schema assets also need Unicode property escapes.
#include "schema_internal.h"
#include <QRegularExpression>
#include <functional>
#include <optional>
#include <stdexcept>
#include <vector>

namespace a2ui {
namespace {
using Range = std::pair<uint, uint>;
static std::vector<Range> classRanges(QChar c)
{
    std::vector<Range> ranges;
    switch (c.toLower().unicode()) {
    case 'd':
        ranges = {{48, 57}};
        break;
    case 'w':
        ranges = {{48, 57}, {65, 90}, {95, 95}, {97, 122}};
        break;
    case 's':
        ranges = {{9, 13},      {32, 32},     {160, 160},   {5760, 5760},   {8192, 8202},
                  {8232, 8233}, {8239, 8239}, {8287, 8287}, {12288, 12288}, {65279, 65279}};
        break;
    }
    if (!c.isUpper())
        return ranges;
    std::vector<Range> inverse;
    uint start = 0;
    for (auto [lo, hi] : ranges) {
        if (start < lo)
            inverse.emplace_back(start, lo - 1);
        start = hi + 1;
    }
    if (start <= 0x10ffff)
        inverse.emplace_back(start, 0x10ffff);
    return inverse;
}
static QString encode(const std::vector<Range> &ranges)
{
    QString result;
    for (auto [lo, hi] : ranges) {
        result += QStringLiteral("\\x{%1}").arg(lo, 0, 16);
        if (lo != hi)
            result += QStringLiteral("-\\x{%1}").arg(hi, 0, 16);
    }
    return result;
}
// Closed ECMA subset. Validate authored syntax before emitting any PCRE
// constructs; generated escapes/groups never pass back through this parser.
class RegexTranslator {
public:
    explicit RegexTranslator(QStringView pattern) : m_pattern(pattern) {}
    QString translate()
    {
        auto result = expression(0);
        if (m_position != m_pattern.size())
            fail("Unexpected schema regex closing group");
        return result;
    }
private:
    struct Atom {
        QString text;
        std::optional<uint> scalar;
        bool quantifiable = true;
    };
    QStringView m_pattern;
    qsizetype m_position = 0;
    static constexpr qsizetype MaxTranslatedCharacters = 4 * 1024 * 1024;
    static constexpr int MaxGroupDepth = 100;
    [[noreturn]] static void fail(const char *message) { throw std::runtime_error(message); }
    bool end() const { return m_position == m_pattern.size(); }
    QChar peek(qsizetype offset = 0) const {
        const auto position = m_position + offset;
        return position < m_pattern.size() ? m_pattern[position] : QChar();
    }
    bool take(char c) {
        if (peek() != QLatin1Char(c))
            return false;
        ++m_position;
        return true;
    }
    static void append(QString &output, const QString &part) {
        if (part.size() > MaxTranslatedCharacters - output.size())
            fail("Schema regex translation size limit exceeded");
        output += part;
    }
    static bool digit(QChar c) { return c >= QLatin1Char('0') && c <= QLatin1Char('9'); }
    static int hexDigit(QChar c) {
        const auto u = c.unicode();
        if (u >= '0' && u <= '9') return u - '0';
        if (u >= 'a' && u <= 'f') return u - 'a' + 10;
        if (u >= 'A' && u <= 'F') return u - 'A' + 10;
        return -1;
    }
    uint fixedHex(qsizetype count) {
        uint value = 0;
        for (qsizetype i = 0; i < count; ++i) {
            const int next = hexDigit(peek());
            if (end() || next < 0) fail("Non-hexadecimal schema Unicode/hex escape");
            value = value * 16 + uint(next);
            ++m_position;
        }
        return value;
    }
    uint unicode() {
        uint value = 0;
        if (take('{')) {
            qsizetype digits = 0;
            while (!end() && peek() != QLatin1Char('}')) {
                const int next = hexDigit(peek());
                if (next < 0) fail("Non-hexadecimal schema Unicode escape");
                if (value > (0x10ffffu - uint(next)) / 16)
                    fail("Schema Unicode escape exceeds Unicode range");
                value = value * 16 + uint(next);
                ++m_position;
                ++digits;
            }
            if (!digits || !take('}')) fail("Bad schema Unicode escape");
        } else {
            value = fixedHex(4);
            if (QChar::isHighSurrogate(value)) {
                if (!take('\\') || !take('u') || peek() == QLatin1Char('{'))
                    fail("Unsupported lone schema surrogate escape");
                const uint low = fixedHex(4);
                if (!QChar::isLowSurrogate(low)) fail("Bad schema surrogate pair");
                value = QChar::surrogateToUcs4(ushort(value), ushort(low));
            }
        }
        if (value >= 0xd800 && value <= 0xdfff) fail("Unsupported lone schema surrogate escape");
        return value;
    }
    static Atom scalar(uint value) {
        return {QStringLiteral("\\x{%1}").arg(value, 0, 16), value, true};
    }
    QString property() {
        if (!take('{')) fail("Schema Unicode properties require braces");
        const auto start = m_position;
        while (!end() && peek() != QLatin1Char('}')) ++m_position;
        const auto name = m_pattern.mid(start, m_position - start).toString();
        if (!take('}')) fail("Unclosed schema Unicode property");
        // Exact names only. 'digit' is the established schema-suite alias for
        // Decimal_Number, normalized here rather than delegated to PCRE.
        static const QMap<QString, QString> properties{
            {QStringLiteral("Letter"), QStringLiteral("L")}, {QStringLiteral("L"), QStringLiteral("L")},
            {QStringLiteral("Uppercase_Letter"), QStringLiteral("Lu")}, {QStringLiteral("Lu"), QStringLiteral("Lu")},
            {QStringLiteral("Lowercase_Letter"), QStringLiteral("Ll")}, {QStringLiteral("Ll"), QStringLiteral("Ll")},
            {QStringLiteral("Titlecase_Letter"), QStringLiteral("Lt")}, {QStringLiteral("Lt"), QStringLiteral("Lt")},
            {QStringLiteral("Modifier_Letter"), QStringLiteral("Lm")}, {QStringLiteral("Lm"), QStringLiteral("Lm")},
            {QStringLiteral("Other_Letter"), QStringLiteral("Lo")}, {QStringLiteral("Lo"), QStringLiteral("Lo")},
            {QStringLiteral("Mark"), QStringLiteral("M")}, {QStringLiteral("M"), QStringLiteral("M")},
            {QStringLiteral("Nonspacing_Mark"), QStringLiteral("Mn")}, {QStringLiteral("Mn"), QStringLiteral("Mn")},
            {QStringLiteral("Spacing_Mark"), QStringLiteral("Mc")}, {QStringLiteral("Mc"), QStringLiteral("Mc")},
            {QStringLiteral("Enclosing_Mark"), QStringLiteral("Me")}, {QStringLiteral("Me"), QStringLiteral("Me")},
            {QStringLiteral("Number"), QStringLiteral("N")}, {QStringLiteral("N"), QStringLiteral("N")},
            {QStringLiteral("Decimal_Number"), QStringLiteral("Nd")}, {QStringLiteral("Nd"), QStringLiteral("Nd")},
            {QStringLiteral("digit"), QStringLiteral("Nd")},
            {QStringLiteral("Letter_Number"), QStringLiteral("Nl")}, {QStringLiteral("Nl"), QStringLiteral("Nl")},
            {QStringLiteral("Other_Number"), QStringLiteral("No")}, {QStringLiteral("No"), QStringLiteral("No")},
            {QStringLiteral("Punctuation"), QStringLiteral("P")}, {QStringLiteral("P"), QStringLiteral("P")},
            {QStringLiteral("Symbol"), QStringLiteral("S")}, {QStringLiteral("S"), QStringLiteral("S")},
            {QStringLiteral("Separator"), QStringLiteral("Z")}, {QStringLiteral("Z"), QStringLiteral("Z")},
            {QStringLiteral("Other"), QStringLiteral("C")}, {QStringLiteral("C"), QStringLiteral("C")},
            {QStringLiteral("XID_Start"), QStringLiteral("XID_Start")},
            {QStringLiteral("XID_Continue"), QStringLiteral("XID_Continue")}
        };
        const auto found = properties.constFind(name);
        if (found == properties.cend()) fail("Unsupported schema Unicode property");
        return found.value();
    }
    Atom escaped(bool inClass) {
        if (end()) fail("Trailing schema regex escape");
        const auto c = m_pattern[m_position++];
        if (QStringLiteral("dDwWsS").contains(c)) {
            const auto body = encode(classRanges(c));
            return {inClass ? body : QLatin1Char('[') + body + QLatin1Char(']'), {}, true};
        }
        if (c == QLatin1Char('u')) return scalar(unicode());
        if (c == QLatin1Char('x')) return scalar(fixedHex(2));
        if (c == QLatin1Char('p') || c == QLatin1Char('P'))
            return {QLatin1Char('\\') + QString(c) + QLatin1Char('{') + property() + QLatin1Char('}'), {}, true};
        if (c == QLatin1Char('c')) {
            auto letter = peek();
            if (!((letter >= QLatin1Char('a') && letter <= QLatin1Char('z'))
                  || (letter >= QLatin1Char('A') && letter <= QLatin1Char('Z'))))
                fail("Bad schema control escape");
            ++m_position;
            return scalar(letter.unicode() & 31);
        }
        if (c == QLatin1Char('0')) {
            if (digit(peek())) fail("Octal schema regex escapes are unsupported");
            return scalar(0);
        }
        if (c == QLatin1Char('b') && inClass) return scalar(8);
        if ((c == QLatin1Char('b') || c == QLatin1Char('B')) && !inClass) {
            const auto boundary = QStringLiteral("(?:(?<=[A-Za-z0-9_])(?![A-Za-z0-9_])|(?<![A-Za-z0-9_])(?=[A-Za-z0-9_]))");
            return {c == QLatin1Char('b') ? boundary : QStringLiteral("(?!%1)").arg(boundary), {}, false};
        }
        if (c == QLatin1Char('f')) return scalar(12);
        if (c == QLatin1Char('n')) return scalar(10);
        if (c == QLatin1Char('r')) return scalar(13);
        if (c == QLatin1Char('t')) return scalar(9);
        if (c == QLatin1Char('v')) return scalar(11);
        if (QStringLiteral("^$\\.*+?()[]{}|/").contains(c) || (inClass && c == QLatin1Char('-')))
            return scalar(c.unicode());
        fail("Unsupported or PCRE-only schema regex escape");
    }
    Atom literal() {
        if (end()) fail("Missing schema regex atom");
        const auto c = m_pattern[m_position++];
        if (c.isHighSurrogate()) {
            if (!peek().isLowSurrogate()) fail("Bad schema Unicode literal");
            return scalar(QChar::surrogateToUcs4(c, m_pattern[m_position++]));
        }
        if (c.isLowSurrogate()) fail("Bad schema Unicode literal");
        return scalar(c.unicode());
    }
    Atom classAtom() {
        if (take('\\')) return escaped(true);
        return literal();
    }
    Atom characterClass() {
        const bool negative = take('^');
        if (take(']'))
            fail("Empty schema regex classes are outside the closed profile");
        QString body;
        while (!end() && peek() != QLatin1Char(']')) {
            auto first = classAtom();
            if (peek() == QLatin1Char('-') && peek(1) != QLatin1Char(']')) {
                ++m_position;
                if (end()) fail("Unclosed schema character class");
                const auto last = classAtom();
                if (!first.scalar || !last.scalar || *first.scalar > *last.scalar)
                    fail("Invalid schema character class range");
                append(body, first.text + QLatin1Char('-') + last.text);
            } else append(body, first.text);
        }
        if (!take(']')) fail("Unclosed schema character class");
        return {QStringLiteral("[") + (negative ? QStringLiteral("^") : QString{}) + body + QLatin1Char(']'), {}, true};
    }
    Atom atom(int depth) {
        if (take('\\')) return escaped(false);
        if (take('[')) return characterClass();
        if (take('^')) return {QStringLiteral("^"), {}, false};
        if (take('$')) return {QStringLiteral("\\z"), {}, false};
        if (take('.')) return {QStringLiteral("[^\\x{a}\\x{d}\\x{2028}\\x{2029}]"), {}, true};
        if (take('(')) {
            bool assertion = false;
            QString prefix = QStringLiteral("(");
            if (take('?')) {
                if (take(':')) prefix += QStringLiteral("?:");
                else if (take('=')) { prefix += QStringLiteral("?="); assertion = true; }
                else if (take('!')) { prefix += QStringLiteral("?!"); assertion = true; }
                else if (take('<')) {
                    if (take('=')) prefix += QStringLiteral("?<=");
                    else if (take('!')) prefix += QStringLiteral("?<!");
                    else fail("Named schema regex groups are outside the closed profile");
                    assertion = true;
                } else fail("Unsupported or PCRE-only schema regex group");
            }
            const auto contents = expression(depth + 1);
            if (!take(')')) fail("Unclosed schema regex group");
            return {prefix + contents + QLatin1Char(')'), {}, !assertion};
        }
        if (QStringLiteral("*+?{}]").contains(peek())) fail("Unexpected schema regex quantifier or delimiter");
        return literal();
    }
    QString integer() {
        const auto start = m_position;
        while (digit(peek())) ++m_position;
        if (m_position == start) fail("Malformed schema regex quantifier");
        return m_pattern.mid(start, m_position - start).toString();
    }
    QString quantifier() {
        QString result;
        if (take('{')) {
            result = QLatin1Char('{') + integer();
            if (take(',')) {
                result += QLatin1Char(',');
                if (digit(peek())) result += integer();
            }
            if (!take('}')) fail("Malformed schema regex quantifier");
            result += QLatin1Char('}');
        } else result += m_pattern[m_position++];
        if (peek() == QLatin1Char('+')) fail("Possessive schema regex quantifiers are unsupported");
        if (take('?')) result += QLatin1Char('?');
        return result;
    }
    QString expression(int depth) {
        if (depth > MaxGroupDepth)
            fail("Schema regex group depth limit exceeded");
        QString result;
        while (!end() && peek() != QLatin1Char(')')) {
            if (take('|')) {
                append(result, QStringLiteral("|"));
                continue;
            }
            const auto term = atom(depth);
            append(result, term.text);
            if (QStringLiteral("*+?{").contains(peek())) {
                if (!term.quantifiable) fail("Quantified schema regex assertion is unsupported");
                append(result, quantifier());
            }
        }
        return result;
    }
};
static QString ecmaToPcre(QStringView pattern)
{
    return RegexTranslator(pattern).translate();
}
} // namespace
schema::Pattern schema::compilePattern(QStringView pattern)
{
    QRegularExpression re(QStringLiteral("(*LIMIT_MATCH=100000)(*LIMIT_DEPTH=1000)") + ecmaToPcre(pattern),
                          QRegularExpression::UseUnicodePropertiesOption);
    if (!re.isValid())
        throw std::runtime_error("Schema pattern: " + re.errorString().toStdString());
    re.optimize();
    return [re](QStringView value) {
        const auto match = re.matchView(value);
        if (!match.isValid())
            throw std::runtime_error("Schema regex work limit exceeded");
        return match.hasMatch();
    };
}
} // namespace a2ui
