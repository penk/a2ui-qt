// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#include "expression.h"
#include <core/common/limits.h>
#include <core/common/identifier.h>
#include <QtCore/QLocale>
#include <cmath>
#include <algorithm>
namespace a2ui {
namespace {
class Parser {
    QStringView m_text;
    qsizetype m_pos = 0;
    qsizetype m_parts = 0;
    [[noreturn]] static void fail(const QString &message) { throw A2uiExpressionError(message); }
    QChar peek(qsizetype offset = 0) const { return m_pos + offset < m_text.size() ? m_text[m_pos + offset] : QChar(); }
    bool marker() const { return peek() == QLatin1Char('$') && peek(1) == QLatin1Char('{'); }
    bool take(char c) { if (peek() != QLatin1Char(c)) return false; ++m_pos; return true; }
    void space() { while (m_pos < m_text.size() && peek().isSpace()) ++m_pos; }
    static bool digit(QChar c) { return c >= QLatin1Char('0') && c <= QLatin1Char('9'); }
    char32_t point() const {
        if (peek().isHighSurrogate() && peek(1).isLowSurrogate()) return QChar::surrogateToUcs4(peek(), peek(1));
        return peek().unicode();
    }
    void advancePoint() { m_pos += peek().isHighSurrogate() && peek(1).isLowSurrogate() ? 2 : 1; }
    static bool xid(char32_t c) {
        if (c < 128) return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_';
        return isXidContinue(c);
    }
    QString token(bool path) {
        const auto start = m_pos;
        while (m_pos < m_text.size()) {
            const auto c = point();
            if (!xid(c) && !(path && (c == '/' || c == '.' || c == '-' || c == '~'))) break;
            advancePoint();
        }
        return m_text.mid(start, m_pos - start).toString();
    }
    Expr interpolation(int depth) {
        if (depth > limits::ExpressionDepth) fail(QStringLiteral("Max recursion depth exceeded"));
        m_pos += 2; space();
        auto result = peek() == QLatin1Char('}') ? Expr{LiteralExpr{QString{}}} : expression(depth);
        space();
        if (m_pos == m_text.size()) fail(QStringLiteral("Unclosed interpolation"));
        if (!take('}')) fail(QStringLiteral("Unexpected characters in expression"));
        return result;
    }
    Expr number() {
        const auto start = m_pos;
        if (peek() == QLatin1Char('+') || peek() == QLatin1Char('-')) ++m_pos;
        while (digit(peek()) || peek() == QLatin1Char('.')) ++m_pos;
        if (peek() == QLatin1Char('e') || peek() == QLatin1Char('E')) {
            ++m_pos; if (peek() == QLatin1Char('+') || peek() == QLatin1Char('-')) ++m_pos;
            while (digit(peek())) ++m_pos;
        }
        const auto text = m_text.mid(start, m_pos - start);
        // Validate the numeric token with a second forward-only cursor. An
        // optional-dot regex with adjacent digit repeats can backtrack
        // quadratically on long malformed mantissas such as 9999...9.. .
        qsizetype cursor = 0;
        const auto at = [&] { return cursor < text.size() ? text[cursor] : QChar(); };
        if (at() == QLatin1Char('+') || at() == QLatin1Char('-')) ++cursor;
        const auto before = cursor;
        while (digit(at())) ++cursor;
        qsizetype mantissaDigits = cursor - before;
        if (at() == QLatin1Char('.')) {
            ++cursor;
            const auto fractional = cursor;
            while (digit(at())) ++cursor;
            mantissaDigits += cursor - fractional;
        }
        bool valid = mantissaDigits > 0;
        if (at() == QLatin1Char('e') || at() == QLatin1Char('E')) {
            ++cursor;
            if (at() == QLatin1Char('+') || at() == QLatin1Char('-')) ++cursor;
            const auto exponent = cursor;
            while (digit(at())) ++cursor;
            valid = valid && cursor > exponent;
        }
        if (!valid || cursor != text.size()) fail(QStringLiteral("Invalid number literal"));
        bool ok = false;
        const double value = QLocale::c().toDouble(text, &ok);
        // Qt returns ok=false on underflow but preserves zero. Grammar already
        // establishes syntax; overflow returns infinity and is rejected.
        if (!std::isfinite(value) || (!ok && value != 0)) fail(QStringLiteral("Number literal out of range"));
        return Expr{LiteralExpr{jsonNumber(value)}};
    }
    Expr string() {
        const auto quote = peek(); ++m_pos;
        QString result;
        while (m_pos < m_text.size()) {
            auto c = peek(); ++m_pos;
            if (c == quote) return Expr{LiteralExpr{result}};
            if (c == QLatin1Char('\\')) {
                if (m_pos == m_text.size()) break;
                c = peek(); ++m_pos;
                if (c == QLatin1Char('n')) c = QLatin1Char('\n');
                else if (c == QLatin1Char('t')) c = QLatin1Char('\t');
                else if (c == QLatin1Char('r')) c = QLatin1Char('\r');
            }
            result += c;
        }
        fail(QStringLiteral("Unclosed string literal"));
    }
    Expr expression(int depth) {
        if (depth > limits::ExpressionDepth) fail(QStringLiteral("Max recursion depth exceeded"));
        space();
        if (marker()) return interpolation(depth + 1);
        if (peek() == QLatin1Char('\'') || peek() == QLatin1Char('"')) return string();
        const qsizetype sign = peek() == QLatin1Char('+') || peek() == QLatin1Char('-') ? 1 : 0;
        if (digit(peek(sign)) || (peek(sign) == QLatin1Char('.') && digit(peek(sign + 1)))) return number();
        QString name;
        if (take('@')) {
            const auto c = peek();
            if (!((c >= QLatin1Char('a') && c <= QLatin1Char('z')) || (c >= QLatin1Char('A') && c <= QLatin1Char('Z')) || c == QLatin1Char('_')))
                fail(QStringLiteral("Invalid identifier starting with '@'"));
            name = QStringLiteral("@");
            while (peek().unicode() < 128 && xid(peek().unicode())) { name += peek(); ++m_pos; }
        } else name = token(true);
        if (name.isEmpty()) fail(QStringLiteral("Unexpected characters in expression"));
        if (name == QLatin1String("true")) return Expr{LiteralExpr{true}};
        if (name == QLatin1String("false")) return Expr{LiteralExpr{false}};
        if (name == QLatin1String("null")) return Expr{LiteralExpr{QString{}}};
        space();
        if (!take('(')) {
            if (name.startsWith(QLatin1Char('@'))) fail(QStringLiteral("Expected '(' after function name"));
            return Expr{PathExpr{name}};
        }
        if (!name.startsWith(QLatin1Char('@')) && !isIdentifier(name))
            fail(QStringLiteral("Invalid function name: ") + name);
        auto call = std::make_shared<CallExpr>(); call->name = name;
        space();
        QHash<QString, qsizetype> positions;
        while (peek() != QLatin1Char(')')) {
            if (m_pos == m_text.size() || peek() == QLatin1Char('}')) fail(QStringLiteral("Expected ')' after function arguments"));
            const auto arg = token(false); space();
            if (arg.isEmpty() && peek() == QLatin1Char(':'))
                fail(QStringLiteral("Expected argument name before ':'"));
            if (!isIdentifier(arg) || !take(':')) fail(QStringLiteral("Expected ':' after argument name"));
            auto value = expression(depth + 1);
            // Duplicate named arguments replace the earlier value, retaining
            // its declared position, as the upstream map representation does.
            const auto found = positions.constFind(arg);
            if (found == positions.cend()) { positions.insert(arg, call->args.size()); call->args.append({arg, std::move(value)}); }
            else call->args[found.value()].second = std::move(value);
            space();
            if (!take(',')) break;
            space();
        }
        if (!take(')')) fail(QStringLiteral("Expected ')' after function arguments"));
        return Expr{std::shared_ptr<const CallExpr>(std::move(call))};
    }
public:
    explicit Parser(QStringView text) : m_text(text) {}
    ExpressionTemplate parse() {
        // Count Unicode scalar values, not UTF-16 code units; reject isolated
        // surrogates. Scan once before parsing, including plain literal input.
        qsizetype length = 0;
        for (qsizetype i = 0; i < m_text.size(); ++i) {
            if (m_text[i].isHighSurrogate()) {
                if (i + 1 >= m_text.size() || !m_text[i + 1].isLowSurrogate()) fail(QStringLiteral("Invalid Unicode surrogate"));
                ++i;
            } else if (m_text[i].isLowSurrogate()) fail(QStringLiteral("Invalid Unicode surrogate"));
            if (++length > 10000) fail(QStringLiteral("Expression template length exceeds maximum limit 10000"));
        }
        ExpressionTemplate result;
        QString literal;
        const auto flush = [&] { if (!literal.isEmpty()) { result.parts.append(literal); literal.clear(); } };
        while (m_pos < m_text.size()) {
            if (peek() == QLatin1Char('\\') && peek(1) == QLatin1Char('$') && peek(2) == QLatin1Char('{')) {
                literal += QStringLiteral("${"); m_pos += 3;
            } else if (marker()) {
                if (++m_parts > 1000) fail(QStringLiteral("Expression parts count exceeds maximum limit 1000"));
                auto expr = interpolation(1);
                const auto *value = std::get_if<LiteralExpr>(&expr.ast);
                if (value && value->value.isString()) literal += value->value.toString();
                else { flush(); result.parts.append(std::move(expr)); }
            } else { literal += peek(); ++m_pos; }
            if (result.parts.size() + (!literal.isEmpty() ? 1 : 0) > 1000) fail(QStringLiteral("Expression parts count exceeds maximum limit 1000"));
        }
        flush(); return result;
    }
};
}
ExpressionTemplate parseExpressionTemplate(QStringView text) { return Parser(text).parse(); }
}
