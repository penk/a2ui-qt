// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#include "jmespath.h"
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLocale>
#include <algorithm>
#include <cmath>
#include <optional>

namespace a2ui::mcp::detail {
namespace {
using Error = JmespathError;
[[noreturn]] void fail(Error::Code code, const char *reason)
{
    throw Error(code, QString::fromLatin1(reason));
}
void require(bool condition, Error::Code code, const char *reason)
{
    if (!condition)
        fail(code, reason);
}
enum TokenKind {
    End,
    Identifier,
    Quoted,
    Literal,
    Number,
    Dot,
    Comma,
    Colon,
    LBracket,
    RBracket,
    Flatten,
    Filter,
    LBrace,
    RBrace,
    LParen,
    RParen,
    Star,
    Current,
    Reference,
    Not,
    And,
    Or,
    Pipe,
    Eq,
    Ne,
    Lt,
    Le,
    Gt,
    Ge
};
struct Token {
    TokenKind kind = End;
    QString text;
    QJsonValue literal;
};
bool letter(QChar c)
{
    return (c >= QLatin1Char('a') && c <= QLatin1Char('z'))
        || (c >= QLatin1Char('A') && c <= QLatin1Char('Z')) || c == QLatin1Char('_');
}
bool digit(QChar c) { return c >= QLatin1Char('0') && c <= QLatin1Char('9'); }
constexpr qsizetype numericUnits = 256;
bool jsonNumberText(QStringView text)
{
    qsizetype i = 0;
    const auto take = [&](QChar c) {
        if (i < text.size() && text[i] == c) {
            ++i;
            return true;
        }
        return false;
    };
    take(QLatin1Char('-'));
    if (!take(QLatin1Char('0'))) {
        if (i == text.size() || !digit(text[i]) || text[i] == QLatin1Char('0'))
            return false;
        while (i < text.size() && digit(text[i]))
            ++i;
    }
    if (take(QLatin1Char('.'))) {
        const auto start = i;
        while (i < text.size() && digit(text[i]))
            ++i;
        if (i == start)
            return false;
    }
    if (take(QLatin1Char('e')) || take(QLatin1Char('E'))) {
        if (!take(QLatin1Char('+')))
            take(QLatin1Char('-'));
        const auto start = i;
        while (i < text.size() && digit(text[i]))
            ++i;
        if (i == start)
            return false;
    }
    return i == text.size();
}
QJsonValue jsonLiteral(const QString &text, qsizetype depthLimit)
{
    qsizetype depth = 0;
    qsizetype numberLength = 0;
    bool quoted = false, escaped = false;
    for (auto c : text) {
        if (!quoted
            && (digit(c) || c == QLatin1Char('.') || c == QLatin1Char('-') || c == QLatin1Char('+')
                || c == QLatin1Char('e') || c == QLatin1Char('E'))) {
            require(
                ++numberLength <= numericUnits, Error::Budget, "JMESPath numeric conversion budget exceeded");
        } else
            numberLength = 0;
        if (quoted) {
            if (escaped)
                escaped = false;
            else if (c == QLatin1Char('\\'))
                escaped = true;
            else if (c == QLatin1Char('"'))
                quoted = false;
        } else if (c == QLatin1Char('"'))
            quoted = true;
        else if (c == QLatin1Char('[') || c == QLatin1Char('{')) {
            if (++depth > depthLimit)
                fail(Error::Budget, "JMESPath literal depth budget exceeded");
        } else if (c == QLatin1Char(']') || c == QLatin1Char('}'))
            --depth;
    }
    QJsonParseError error;
    const auto doc = QJsonDocument::fromJson('[' + text.toUtf8() + ']', &error);
    require(error.error == QJsonParseError::NoError && doc.isArray() && doc.array().size() == 1,
        Error::Syntax, "Invalid JMESPath JSON literal");
    return doc.array().at(0);
}
QList<Token> lex(QStringView expression, const JmespathLimits &limits)
{
    require(expression.size() <= limits.expressionUnits, Error::Budget,
        "JMESPath expression length budget exceeded");
    QList<Token> tokens;
    qsizetype i = 0;
    while (i < expression.size()) {
        const auto c = expression[i];
        if (c == QLatin1Char(' ') || c == QLatin1Char('\t') || c == QLatin1Char('\n')
            || c == QLatin1Char('\r')) {
            ++i;
            continue;
        }
        if (letter(c)) {
            const auto start = i++;
            while (i < expression.size() && (letter(expression[i]) || digit(expression[i])))
                ++i;
            tokens.append({ Identifier, expression.mid(start, i - start).toString(), {} });
            continue;
        }
        if (digit(c) || c == QLatin1Char('-')) {
            const auto start = i++;
            if (c == QLatin1Char('-'))
                require(
                    i < expression.size() && digit(expression[i]), Error::Syntax, "Invalid JMESPath index");
            while (i < expression.size() && digit(expression[i]))
                ++i;
            tokens.append({ Number, expression.mid(start, i - start).toString(), {} });
            continue;
        }
        if (c == QLatin1Char('"') || c == QLatin1Char('\'') || c == QLatin1Char('`')) {
            const auto quote = c;
            QString text;
            ++i;
            bool closed = false;
            while (i < expression.size()) {
                const auto part = expression[i++];
                if (part == quote) {
                    closed = true;
                    break;
                }
                if (part == QLatin1Char('\\') && i < expression.size()) {
                    const auto next = expression[i++];
                    if ((quote == QLatin1Char('\'') && next == quote)
                        || (quote == QLatin1Char('`') && next == quote))
                        text += next;
                    else {
                        text += part;
                        text += next;
                    }
                } else
                    text += part;
            }
            require(closed, Error::Syntax, "Unterminated JMESPath string or literal");
            if (quote == QLatin1Char('"')) {
                const auto value = jsonLiteral(QLatin1Char('"') + text + QLatin1Char('"'), limits.valueDepth);
                tokens.append({ Quoted, value.toString(), {} });
            } else if (quote == QLatin1Char('\''))
                tokens.append({ Literal, {}, text });
            else
                tokens.append({ Literal, {}, jsonLiteral(text, limits.valueDepth) });
            continue;
        }
        const auto next = i + 1 < expression.size() ? expression[i + 1] : QChar();
        const auto two = [&](TokenKind kind) {
            tokens.append({ kind, {}, {} });
            i += 2;
        };
        if (c == QLatin1Char('[') && next == QLatin1Char(']')) {
            two(Flatten);
            continue;
        }
        if (c == QLatin1Char('[') && next == QLatin1Char('?')) {
            two(Filter);
            continue;
        }
        if (c == QLatin1Char('|') && next == c) {
            two(Or);
            continue;
        }
        if (c == QLatin1Char('&') && next == c) {
            two(And);
            continue;
        }
        if (next == QLatin1Char('=')) {
            if (c == QLatin1Char('=')) {
                two(Eq);
                continue;
            }
            if (c == QLatin1Char('!')) {
                two(Ne);
                continue;
            }
            if (c == QLatin1Char('<')) {
                two(Le);
                continue;
            }
            if (c == QLatin1Char('>')) {
                two(Ge);
                continue;
            }
        }
        TokenKind kind;
        switch (c.unicode()) {
        case '.':
            kind = Dot;
            break;
        case ',':
            kind = Comma;
            break;
        case ':':
            kind = Colon;
            break;
        case '[':
            kind = LBracket;
            break;
        case ']':
            kind = RBracket;
            break;
        case '{':
            kind = LBrace;
            break;
        case '}':
            kind = RBrace;
            break;
        case '(':
            kind = LParen;
            break;
        case ')':
            kind = RParen;
            break;
        case '*':
            kind = Star;
            break;
        case '@':
            kind = Current;
            break;
        case '&':
            kind = Reference;
            break;
        case '!':
            kind = Not;
            break;
        case '|':
            kind = Pipe;
            break;
        case '<':
            kind = Lt;
            break;
        case '>':
            kind = Gt;
            break;
        default:
            fail(Error::Syntax, "Invalid JMESPath token");
        }
        tokens.append({ kind, {}, {} });
        ++i;
    }
    tokens.append(Token {});
    return tokens;
}
enum Kind {
    Identity,
    Field,
    Constant,
    Sub,
    Index,
    Slice,
    Flat,
    Project,
    ObjectProject,
    FilterProject,
    MultiList,
    MultiHash,
    Function,
    Expref,
    Negate,
    Binary
};
struct Node {
    Kind kind = Identity;
    QList<int> children;
    QString text;
    QStringList keys;
    QJsonValue value;
    TokenKind op = End;
    std::optional<qint64> start, stop, step;
    qsizetype height = 1;
};
int power(TokenKind kind)
{
    switch (kind) {
    case Pipe:
        return 1;
    case Or:
        return 2;
    case And:
        return 3;
    case Eq:
    case Ne:
    case Lt:
    case Le:
    case Gt:
    case Ge:
        return 5;
    case Flatten:
        return 9;
    case Filter:
        return 21;
    case Dot:
        return 40;
    case LBracket:
        return 55;
    default:
        return 0;
    }
}
class Parser {
    const JmespathLimits &limits;
    QList<Token> tokens;
    qsizetype at = 0, depth = 0;
    Token take() { return tokens.at(at++); }
    bool accept(TokenKind kind)
    {
        if (tokens.at(at).kind != kind)
            return false;
        ++at;
        return true;
    }
    void expect(TokenKind kind) { require(accept(kind), Error::Syntax, "Unexpected JMESPath token"); }
    TokenKind peek() const { return tokens.at(at).kind; }
    int add(Node node)
    {
        require(nodes.size() < limits.astNodes, Error::Budget, "JMESPath AST node budget exceeded");
        for (auto child : node.children)
            node.height = std::max(node.height, nodes.at(child).height + 1);
        require(node.height <= limits.parserDepth, Error::Budget, "JMESPath AST depth budget exceeded");
        nodes.append(std::move(node));
        return int(nodes.size() - 1);
    }
    int make(Kind kind, QList<int> children = {})
    {
        Node node;
        node.kind = kind;
        node.children = std::move(children);
        return add(std::move(node));
    }
    qint64 integer()
    {
        require(peek() == Number, Error::Syntax, "Expected a JMESPath integer");
        const auto text = take().text;
        bool ok = false;
        const auto value = text.toLongLong(&ok);
        return ok ? value : text.startsWith(QLatin1Char('-')) ? -(qint64(1) << 62) : qint64(1) << 62;
    }
    int projection(Kind kind, int left, int predicate = -1)
    {
        const auto right = tail(make(Identity), 20);
        return make(kind, predicate < 0 ? QList<int> { left, right } : QList<int> { left, right, predicate });
    }
    int list()
    {
        Node node;
        node.kind = MultiList;
        do {
            node.children.append(expression());
        } while (accept(Comma));
        expect(RBracket);
        return add(std::move(node));
    }
    int bracket(int left)
    {
        if (peek() == Star && tokens.at(at + 1).kind == RBracket) {
            take();
            take();
            return projection(Project, left);
        }
        if (peek() == Number || peek() == Colon) {
            Node node;
            node.children = { left };
            if (peek() == Number)
                node.start = integer();
            if (!accept(Colon)) {
                node.kind = Index;
                expect(RBracket);
                return add(std::move(node));
            }
            node.kind = Slice;
            if (peek() == Number)
                node.stop = integer();
            if (accept(Colon) && peek() == Number)
                node.step = integer();
            expect(RBracket);
            return projection(Project, add(std::move(node)));
        }
        fail(Error::Syntax, "Invalid JMESPath bracket specifier");
    }
    int named(Token token)
    {
        Node node;
        node.kind = Field;
        node.text = token.text;
        if (token.kind == Identifier && accept(LParen)) {
            node.kind = Function;
            if (!accept(RParen)) {
                do {
                    if (accept(Reference))
                        node.children.append(make(Expref, { expression() }));
                    else
                        node.children.append(expression());
                } while (accept(Comma));
                expect(RParen);
            }
        }
        return add(std::move(node));
    }
    int hash()
    {
        Node node;
        node.kind = MultiHash;
        do {
            require(peek() == Identifier || peek() == Quoted, Error::Syntax, "Expected a JMESPath hash key");
            node.keys.append(take().text);
            expect(Colon);
            node.children.append(expression());
        } while (accept(Comma));
        expect(RBrace);
        return add(std::move(node));
    }
    int dot(int left)
    {
        if (accept(Star))
            return projection(ObjectProject, left);
        int right;
        if (accept(LBracket))
            right = list();
        else if (accept(LBrace))
            right = hash();
        else if (peek() == Identifier || peek() == Quoted)
            right = named(take());
        else
            fail(Error::Syntax, "Invalid JMESPath sub-expression");
        return make(Sub, { left, right });
    }
    int tail(int left, int minimum)
    {
        while (power(peek()) > minimum) {
            const auto op = take().kind;
            if (op == Dot)
                left = dot(left);
            else if (op == LBracket)
                left = bracket(left);
            else if (op == Flatten)
                left = projection(Project, make(Flat, { left }));
            else if (op == Filter) {
                const auto condition = expression();
                expect(RBracket);
                left = projection(FilterProject, left, condition);
            } else {
                Node node;
                node.kind = Binary;
                node.op = op;
                node.children = { left, expression(power(op)) };
                left = add(std::move(node));
            }
        }
        return left;
    }

public:
    QList<Node> nodes;
    Parser(QStringView text, const JmespathLimits &value)
        : limits(value)
        , tokens(lex(text, value))
    {
    }
    int expression(int minimum = 0)
    {
        require(++depth <= limits.parserDepth, Error::Budget, "JMESPath parser depth budget exceeded");
        const auto token = take();
        int left;
        switch (token.kind) {
        case Identifier:
        case Quoted:
            left = named(token);
            break;
        case Current:
            left = make(Identity);
            break;
        case Literal: {
            Node node;
            node.kind = Constant;
            node.value = token.literal;
            left = add(std::move(node));
            break;
        }
        case Star:
            left = projection(ObjectProject, make(Identity));
            break;
        case Flatten:
            left = projection(Project, make(Flat, { make(Identity) }));
            break;
        case Filter: {
            const auto condition = expression();
            expect(RBracket);
            left = projection(FilterProject, make(Identity), condition);
            break;
        }
        case LBracket:
            if (peek() == Number || peek() == Colon || (peek() == Star && tokens.at(at + 1).kind == RBracket))
                left = bracket(make(Identity));
            else
                left = list();
            break;
        case LBrace:
            left = hash();
            break;
        case LParen:
            left = expression();
            expect(RParen);
            break;
        case Not:
            left = make(Negate, { expression(45) });
            break;
        default:
            fail(Error::Syntax, "Expected a JMESPath expression");
        }
        left = tail(left, minimum);
        --depth;
        return left;
    }
    int parse()
    {
        const auto root = expression();
        expect(End);
        return root;
    }
};

struct Value {
    QJsonValue data;
    qsizetype nodes = 1, bytes = 4, depth = 1;
    int reference = -1;
};
class Evaluator {
    const QList<Node> &ast;
    const JmespathLimits &limits;
    JmespathStats &stats;
    void tick(qsizetype count = 1)
    {
        require(count >= 0 && count <= limits.fuel - stats.steps, Error::Budget,
            "JMESPath evaluation fuel exhausted");
        stats.steps += count;
    }
    void allocate(qsizetype nodes, qsizetype bytes)
    {
        require(nodes <= limits.allocatedNodes - stats.nodes, Error::Budget,
            "JMESPath intermediate node allocation budget exceeded");
        require(bytes <= limits.allocatedBytes - stats.bytes, Error::Budget,
            "JMESPath intermediate byte allocation budget exceeded");
        stats.nodes += nodes;
        stats.bytes += bytes;
    }
    void check(const Value &value)
    {
        require(value.nodes <= limits.valueNodes && value.bytes <= limits.valueBytes
                && value.depth <= limits.valueDepth,
            Error::Budget, "JMESPath value size or depth budget exceeded");
    }
    uint point(const QString &text, qsizetype &i)
    {
        tick();
        const auto c = text.at(i++);
        if (c.isHighSurrogate()) {
            require(i < text.size() && text.at(i).isLowSurrogate(), Error::InvalidValue,
                "Invalid JMESPath Unicode value");
            return QChar::surrogateToUcs4(c, text.at(i++));
        }
        require(!c.isLowSurrogate(), Error::InvalidValue, "Invalid JMESPath Unicode value");
        return c.unicode();
    }
    qsizetype stringBytes(const QString &text)
    {
        qsizetype size = 2;
        for (qsizetype i = 0; i < text.size();) {
            const auto c = point(text, i);
            size += c == '"' || c == '\\' ? 2
                : c < 0x20                ? 6
                : c < 0x80                ? 1
                : c < 0x800               ? 2
                : c < 0x10000             ? 3
                                          : 4;
            require(size <= limits.valueBytes, Error::Budget, "JMESPath string size budget exceeded");
        }
        return size;
    }
    Value measure(const QJsonValue &data, qsizetype level = 1)
    {
        tick();
        require(level <= limits.valueDepth, Error::Budget, "JMESPath input depth budget exceeded");
        Value value;
        value.data = data.isUndefined() ? QJsonValue(QJsonValue::Null) : data;
        if (data.isString())
            value.bytes = stringBytes(data.toString());
        else if (data.isDouble()) {
            require(std::isfinite(data.toDouble()), Error::InvalidValue, "Non-finite JMESPath number");
            value.bytes = 32; // Conservative bound for a finite JSON double.
        } else if (data.isBool())
            value.bytes = data.toBool() ? 4 : 5;
        else if (data.isArray() || data.isObject()) {
            value.bytes = 2;
            const auto add = [&](const QJsonValue &child, qsizetype keyBytes) {
                const auto part = measure(child, level + 1);
                value.nodes += part.nodes;
                value.bytes += part.bytes + keyBytes + 1;
                value.depth = std::max(value.depth, part.depth + 1);
                check(value);
            };
            if (data.isArray())
                for (const auto &child : data.toArray())
                    add(child, 0);
            else {
                const auto object = data.toObject();
                for (auto it = object.begin(); it != object.end(); ++it)
                    add(it.value(), stringBytes(it.key()) + 1);
            }
        }
        check(value);
        return value;
    }
    Value array()
    {
        allocate(1, 2);
        return { QJsonArray {}, 1, 2, 1, -1 };
    }
    Value object()
    {
        allocate(1, 2);
        return { QJsonObject {}, 1, 2, 1, -1 };
    }
    void append(Value &container, const Value &part, std::optional<QString> key = {})
    {
        require(part.reference < 0, Error::InvalidType, "JMESPath expression reference used as data");
        const auto size
            = container.data.isArray() ? container.data.toArray().size() : container.data.toObject().size();
        require(size < limits.collectionItems, Error::Budget, "JMESPath collection size budget exceeded");
        const auto bytes = part.bytes + 1 + (key ? stringBytes(*key) + 1 : 0);
        Value next;
        next.nodes = container.nodes + part.nodes;
        next.bytes = container.bytes + bytes;
        next.depth = std::max(container.depth, part.depth + 1);
        check(next);
        allocate(part.nodes, bytes);
        // Charge a conservative bound for key search and movement inside Qt's
        // sorted object storage, before invoking a non-interruptible mutation.
        // Array builders keep unique storage and grow at their bounded size.
        tick(key ? (size + 1) * (key->size() + 1) + size * 2 : 1);
        if (key) {
            auto result = container.data.toObject();
            container.data = {};
            result.insert(*key, part.data);
            next.data = result;
        } else {
            auto result = container.data.toArray();
            container.data = {};
            result.append(part.data);
            next.data = result;
        }
        container = std::move(next);
    }
    Value string(const QString &text)
    {
        Value result { text, 1, stringBytes(text), 1, -1 };
        check(result);
        allocate(1, result.bytes);
        return result;
    }
    bool truth(const Value &value)
    {
        const auto data = value.data;
        return !data.isNull() && !data.isUndefined() && !(data.isBool() && !data.toBool())
            && !(data.isString() && data.toString().isEmpty())
            && !(data.isArray() && data.toArray().isEmpty())
            && !(data.isObject() && data.toObject().isEmpty());
    }
    bool equal(const QJsonValue &a, const QJsonValue &b, qsizetype depth = 0)
    {
        tick();
        require(depth <= limits.valueDepth, Error::Budget, "JMESPath equality depth budget exceeded");
        if (a.type() != b.type())
            return false;
        if (a.isString())
            return compare(a, b) == 0;
        if (a.isArray()) {
            const auto x = a.toArray(), y = b.toArray();
            if (x.size() != y.size())
                return false;
            for (qsizetype i = 0; i < x.size(); ++i)
                if (!equal(x[i], y[i], depth + 1))
                    return false;
            return true;
        }
        if (a.isObject()) {
            const auto x = a.toObject(), y = b.toObject();
            if (x.size() != y.size())
                return false;
            for (auto it = x.begin(); it != x.end(); ++it) {
                tick((y.size() + 1) * (it.key().size() + 1) * 2);
                if (!y.contains(it.key()) || !equal(it.value(), y.value(it.key()), depth + 1))
                    return false;
            }
            return true;
        }
        return a == b;
    }
    int compare(const QJsonValue &a, const QJsonValue &b)
    {
        tick();
        if (a.isDouble())
            return a.toDouble() < b.toDouble() ? -1 : a.toDouble() > b.toDouble() ? 1 : 0;
        const auto x = a.toString(), y = b.toString();
        qsizetype i = 0, j = 0;
        while (i < x.size() && j < y.size()) {
            const auto p = point(x, i), q = point(y, j);
            if (p != q)
                return p < q ? -1 : 1;
        }
        return i == x.size() ? (j == y.size() ? 0 : -1) : 1;
    }
    QList<uint> points(const QString &text)
    {
        require(text.size() <= limits.collectionItems, Error::Budget,
            "JMESPath string intermediate size budget exceeded");
        allocate(text.size(), text.size() * qsizetype(sizeof(uint)));
        QList<uint> result;
        result.reserve(text.size());
        for (qsizetype i = 0; i < text.size();)
            result.append(point(text, i));
        return result;
    }
    bool contains(const QString &text, const QString &needle)
    {
        if (needle.isEmpty())
            return true;
        // KMP bounds substring search even for repeated prefixes.
        const auto pattern = points(needle);
        allocate(pattern.size(), pattern.size() * qsizetype(sizeof(qsizetype)));
        QList<qsizetype> prefix(pattern.size(), 0);
        for (qsizetype i = 1, j = 0; i < pattern.size(); ++i) {
            while (j > 0 && pattern[i] != pattern[j]) {
                tick();
                j = prefix[j - 1];
            }
            tick();
            if (pattern[i] == pattern[j])
                ++j;
            prefix[i] = j;
        }
        qsizetype matched = 0;
        for (qsizetype i = 0; i < text.size();) {
            const auto c = point(text, i);
            while (matched > 0 && c != pattern[matched]) {
                tick();
                matched = prefix[matched - 1];
            }
            tick();
            if (c == pattern[matched])
                ++matched;
            if (matched == pattern.size())
                return true;
        }
        return false;
    }
    Value number(double value)
    {
        require(std::isfinite(value), Error::InvalidValue, "JMESPath numeric result is non-finite");
        return { value, 1, 32, 1, -1 };
    }
    static QString type(const QJsonValue &value)
    {
        switch (value.type()) {
        case QJsonValue::Null:
        case QJsonValue::Undefined:
            return QStringLiteral("null");
        case QJsonValue::Bool:
            return QStringLiteral("boolean");
        case QJsonValue::Double:
            return QStringLiteral("number");
        case QJsonValue::String:
            return QStringLiteral("string");
        case QJsonValue::Array:
            return QStringLiteral("array");
        case QJsonValue::Object:
            return QStringLiteral("object");
        }
        return {};
    }
    Value function(const Node &node, const Value &current, qsizetype depth)
    {
        const auto &name = node.text;
        static const QStringList unary { QStringLiteral("abs"), QStringLiteral("avg"), QStringLiteral("ceil"),
            QStringLiteral("floor"), QStringLiteral("keys"), QStringLiteral("length"), QStringLiteral("max"),
            QStringLiteral("min"), QStringLiteral("reverse"), QStringLiteral("sort"), QStringLiteral("sum"),
            QStringLiteral("to_array"), QStringLiteral("to_string"), QStringLiteral("to_number"),
            QStringLiteral("type"), QStringLiteral("values") };
        static const QStringList binary { QStringLiteral("contains"), QStringLiteral("ends_with"),
            QStringLiteral("join"), QStringLiteral("map"), QStringLiteral("max_by"), QStringLiteral("min_by"),
            QStringLiteral("sort_by"), QStringLiteral("starts_with") };
        const bool variadic = name == QLatin1String("merge") || name == QLatin1String("not_null");
        require(variadic || unary.contains(name) || binary.contains(name), Error::UnknownFunction,
            "Unknown JMESPath function");
        require(variadic ? !node.children.isEmpty() : node.children.size() == (unary.contains(name) ? 1 : 2),
            Error::InvalidArity, "Invalid JMESPath function arity");
        allocate(node.children.size(), node.children.size() * qsizetype(sizeof(Value)));
        QList<Value> args;
        for (const auto child : node.children)
            args.append(eval(child, current, depth + 1));
        const auto typed = [&](qsizetype i, QJsonValue::Type expected) {
            require(args[i].reference < 0 && args[i].data.type() == expected, Error::InvalidType,
                "Invalid JMESPath function argument type");
        };
        const auto ordinary = [&](const Value &value) {
            require(value.reference < 0, Error::InvalidType, "Unexpected JMESPath expression reference");
        };
        const auto a = args[0].data;
        if (name == QLatin1String("map")) {
            require(
                args[0].reference >= 0, Error::InvalidType, "JMESPath map requires an expression reference");
            typed(1, QJsonValue::Array);
            auto result = array();
            for (const auto &item : args[1].data.toArray())
                append(result, eval(args[0].reference, measure(item), depth + 1));
            return result;
        }
        ordinary(args[0]);
        if (name == QLatin1String("not_null")) {
            for (const auto &arg : args)
                ordinary(arg);
            for (const auto &arg : args)
                if (!arg.data.isNull())
                    return arg;
            return {};
        }
        if (name == QLatin1String("merge")) {
            auto result = object();
            for (qsizetype i = 0; i < args.size(); ++i) {
                typed(i, QJsonValue::Object);
                const auto obj = args[i].data.toObject();
                for (auto it = obj.begin(); it != obj.end(); ++it)
                    append(result, measure(it.value()), it.key());
            }
            return result;
        }
        if (name == QLatin1String("type"))
            return string(type(a));
        if (name == QLatin1String("to_array")) {
            if (a.isArray())
                return args[0];
            auto result = array();
            append(result, args[0]);
            return result;
        }
        if (name == QLatin1String("to_string")) {
            if (a.isString())
                return args[0];
            // Metadata bounded this value before the Qt serializer can allocate.
            tick(args[0].bytes);
            allocate(args[0].nodes + 1, args[0].bytes * 2 + 4);
            const auto bytes = QJsonDocument(QJsonArray { a }).toJson(QJsonDocument::Compact);
            const auto text = bytes.mid(1, bytes.size() - 2);
            qsizetype size = 2;
            for (const auto raw : text) {
                tick();
                const auto c = static_cast<unsigned char>(raw);
                const qsizetype growth = c == '"' || c == '\\' ? 2 : c < 0x20 ? 6 : 1;
                require(growth <= limits.valueBytes - size, Error::Budget,
                    "JMESPath serialization string size budget exceeded");
                size += growth;
            }
            allocate(1, size);
            return { QString::fromUtf8(text), 1, size, 1, -1 };
        }
        if (name == QLatin1String("to_number")) {
            if (a.isDouble())
                return args[0];
            if (!a.isString())
                return {};
            const auto text = a.toString();
            tick(text.size());
            QStringView token(text);
            const auto whitespace = [](QChar c) {
                return c == QLatin1Char(' ') || c == QLatin1Char('\t') || c == QLatin1Char('\n')
                    || c == QLatin1Char('\r');
            };
            while (!token.isEmpty() && whitespace(token.front()))
                token = token.sliced(1);
            while (!token.isEmpty() && whitespace(token.back()))
                token = token.first(token.size() - 1);
            if (token.isEmpty() || (!digit(token.front()) && token.front() != QLatin1Char('-')))
                return {};
            require(
                token.size() <= numericUnits, Error::Budget, "JMESPath numeric conversion budget exceeded");
            if (!jsonNumberText(token))
                return {};
            tick(token.size() * token.size());
            try {
                const auto parsed = jsonLiteral(token.toString(), limits.valueDepth);
                return parsed.isDouble() ? number(parsed.toDouble()) : Value {};
            } catch (const Error &error) {
                if (error.code == Error::Budget)
                    throw;
                return {};
            }
        }
        if (name == QLatin1String("abs") || name == QLatin1String("ceil") || name == QLatin1String("floor")) {
            typed(0, QJsonValue::Double);
            const auto n = a.toDouble();
            return number(name == QLatin1String("abs") ? std::abs(n)
                    : name == QLatin1String("ceil")    ? std::ceil(n)
                                                       : std::floor(n));
        }
        if (name == QLatin1String("length")) {
            if (a.isArray())
                return number(a.toArray().size());
            if (a.isObject())
                return number(a.toObject().size());
            typed(0, QJsonValue::String);
            const auto text = a.toString();
            qsizetype count = 0;
            for (qsizetype i = 0; i < text.size();) {
                point(text, i);
                ++count;
            }
            return number(count);
        }
        if (name == QLatin1String("keys") || name == QLatin1String("values")) {
            typed(0, QJsonValue::Object);
            auto result = array();
            const auto obj = a.toObject();
            for (auto it = obj.begin(); it != obj.end(); ++it)
                append(result, name == QLatin1String("keys") ? string(it.key()) : measure(it.value()));
            return result;
        }
        if (name == QLatin1String("contains")) {
            ordinary(args[1]);
            if (a.isArray()) {
                for (const auto &item : a.toArray())
                    if (equal(item, args[1].data))
                        return { true, 1, 4, 1, -1 };
                return { false, 1, 5, 1, -1 };
            }
            typed(0, QJsonValue::String);
            typed(1, QJsonValue::String);
            return { contains(a.toString(), args[1].data.toString()), 1, 5, 1, -1 };
        }
        if (name == QLatin1String("starts_with") || name == QLatin1String("ends_with")) {
            typed(0, QJsonValue::String);
            typed(1, QJsonValue::String);
            const auto text = a.toString(), part = args[1].data.toString();
            tick(text.size() + part.size());
            return { name == QLatin1String("starts_with") ? text.startsWith(part) : text.endsWith(part), 1, 5,
                1, -1 };
        }
        if (name == QLatin1String("join")) {
            typed(0, QJsonValue::String);
            typed(1, QJsonValue::Array);
            QString result;
            qsizetype bytes = 2;
            bool first = true;
            for (const auto &item : args[1].data.toArray()) {
                require(item.isString(), Error::InvalidType, "JMESPath join requires strings");
                const auto part = item.toString();
                const auto growth = stringBytes(part) - 2 + (first ? 0 : args[0].bytes - 2);
                require(growth <= limits.valueBytes - bytes, Error::Budget,
                    "JMESPath join growth budget exceeded");
                allocate(0, growth);
                bytes += growth;
                if (!first)
                    result += a.toString();
                result += part;
                first = false;
            }
            return string(result);
        }
        if (name == QLatin1String("reverse")) {
            if (a.isArray()) {
                auto result = array();
                const auto arr = a.toArray();
                for (qsizetype i = arr.size(); i > 0; --i)
                    append(result, measure(arr[i - 1]));
                return result;
            }
            typed(0, QJsonValue::String);
            const auto chars = points(a.toString());
            QString result;
            allocate(0, args[0].bytes);
            for (qsizetype i = chars.size(); i > 0; --i) {
                tick();
                const char32_t c = chars[i - 1];
                result += QString::fromUcs4(&c, 1);
            }
            return string(result);
        }
        typed(0, QJsonValue::Array);
        const auto arr = a.toArray();
        if (name == QLatin1String("sum") || name == QLatin1String("avg")) {
            double sum = 0;
            for (const auto &item : arr) {
                tick();
                require(item.isDouble(), Error::InvalidType, "JMESPath sum/avg requires numbers");
                sum += item.toDouble();
            }
            return name == QLatin1String("avg") && arr.isEmpty()
                ? Value {}
                : number(name == QLatin1String("avg") ? sum / double(arr.size()) : sum);
        }
        const bool by = name.endsWith(QLatin1String("_by"));
        if (by)
            require(args[1].reference >= 0, Error::InvalidType,
                "JMESPath ordering requires an expression reference");
        require(arr.size() <= limits.collectionItems, Error::Budget,
            "JMESPath sort/selection collection budget exceeded");
        struct Entry {
            Value value, key;
        };
        allocate(arr.size() * 2, arr.size() * qsizetype(sizeof(Entry)) * 2);
        QList<Entry> entries;
        entries.reserve(arr.size());
        QJsonValue::Type keyType = QJsonValue::Undefined;
        for (const auto &item : arr) {
            auto value = measure(item);
            auto key = by ? eval(args[1].reference, value, depth + 1) : value;
            require(key.reference < 0 && (key.data.isString() || key.data.isDouble())
                    && (keyType == QJsonValue::Undefined || key.data.type() == keyType),
                Error::InvalidType, "JMESPath ordering requires homogeneous number or string keys");
            keyType = key.data.type();
            entries.append({ value, key });
        }
        if (name == QLatin1String("max") || name == QLatin1String("min") || name == QLatin1String("max_by")
            || name == QLatin1String("min_by")) {
            if (entries.isEmpty())
                return {};
            qsizetype best = 0;
            const bool maximum = name.startsWith(QLatin1String("max"));
            for (qsizetype i = 1; i < entries.size(); ++i) {
                const auto order = compare(entries[i].key.data, entries[best].key.data);
                if (maximum ? order > 0 : order < 0)
                    best = i;
            }
            return entries[best].value;
        }
        // Bottom-up stable merge sort: two explicitly charged, bounded buffers.
        QList<Entry> scratch(entries.size());
        for (qsizetype width = 1; width < entries.size(); width *= 2) {
            for (qsizetype start = 0; start < entries.size(); start += width * 2) {
                qsizetype left = start, right = std::min(start + width, entries.size());
                const auto leftEnd = right, rightEnd = std::min(start + width * 2, entries.size());
                for (qsizetype out = start; out < rightEnd; ++out) {
                    tick();
                    if (left < leftEnd
                        && (right == rightEnd
                            || compare(entries[left].key.data, entries[right].key.data) <= 0))
                        scratch[out] = entries[left++];
                    else
                        scratch[out] = entries[right++];
                }
            }
            entries.swap(scratch);
        }
        auto result = array();
        for (const auto &entry : entries)
            append(result, entry.value);
        return result;
    }

public:
    Evaluator(const QList<Node> &nodes, const JmespathLimits &bounds, JmespathStats &counters)
        : ast(nodes)
        , limits(bounds)
        , stats(counters)
    {
    }
    Value eval(int id, const Value &current, qsizetype depth = 0)
    {
        tick();
        require(depth <= limits.evaluationDepth, Error::Budget, "JMESPath evaluation depth budget exceeded");
        const auto &node = ast.at(id);
        const auto child
            = [&](qsizetype i, const Value &value) { return eval(node.children.at(i), value, depth + 1); };
        switch (node.kind) {
        case Identity:
            return current;
        case Constant:
            return measure(node.value);
        case Field:
            tick((current.data.toObject().size() + 1) * (node.text.size() + 1));
            return current.data.isObject() ? measure(current.data.toObject().value(node.text)) : Value {};
        case Sub: {
            const auto left = child(0, current);
            return left.data.isNull() ? Value {} : child(1, left);
        }
        case Expref: {
            Value value;
            value.reference = node.children.at(0);
            return value;
        }
        case Negate:
            return { !truth(child(0, current)), 1, 5, 1, -1 };
        case Binary: {
            const auto left = child(0, current);
            if (node.op == Pipe)
                return child(1, left);
            if (node.op == And)
                return truth(left) ? child(1, current) : left;
            if (node.op == Or)
                return truth(left) ? left : child(1, current);
            const auto right = child(1, current);
            if (node.op == Eq || node.op == Ne) {
                const bool same = equal(left.data, right.data);
                return { node.op == Eq ? same : !same, 1, 5, 1, -1 };
            }
            if (!left.data.isDouble() || !right.data.isDouble())
                return {};
            const auto order = compare(left.data, right.data);
            return { node.op == Lt  ? order < 0
                    : node.op == Le ? order <= 0
                    : node.op == Gt ? order > 0
                                    : order >= 0,
                1, 5, 1, -1 };
        }
        case Index: {
            const auto left = child(0, current);
            if (!left.data.isArray())
                return {};
            const auto arr = left.data.toArray();
            auto index = *node.start;
            if (index < 0)
                index += arr.size();
            return index >= 0 && index < arr.size() ? measure(arr[index]) : Value {};
        }
        case Slice: {
            const auto step = node.step.value_or(1);
            require(step != 0, Error::InvalidValue, "JMESPath slice step must not be zero");
            const auto left = child(0, current);
            if (!left.data.isArray())
                return {};
            const auto arr = left.data.toArray();
            const qint64 n = arr.size();
            const auto bound = [&](qint64 i) {
                if (i < 0)
                    i += n;
                return std::clamp(i, step > 0 ? qint64(0) : qint64(-1), step > 0 ? n : n - 1);
            };
            const auto start = node.start ? bound(*node.start) : step > 0 ? 0 : n - 1;
            const auto stop = node.stop ? bound(*node.stop) : step > 0 ? n : -1;
            auto result = array();
            for (qint64 i = start; step > 0 ? i < stop : i > stop;) {
                tick();
                append(result, measure(arr[i]));
                if (step > 0 ? step > n - i : step < -i - 1)
                    break;
                i += step;
            }
            return result;
        }
        case Flat: {
            const auto left = child(0, current);
            if (!left.data.isArray())
                return {};
            auto result = array();
            for (const auto &item : left.data.toArray()) {
                tick();
                if (item.isArray())
                    for (const auto &part : item.toArray())
                        append(result, measure(part));
                else
                    append(result, measure(item));
            }
            return result;
        }
        case Project:
        case ObjectProject:
        case FilterProject: {
            const auto left = child(0, current);
            if (node.kind == ObjectProject ? !left.data.isObject() : !left.data.isArray())
                return {};
            auto result = array();
            const auto one = [&](const QJsonValue &data) {
                const auto item = measure(data);
                if (node.kind == FilterProject && !truth(child(2, item)))
                    return;
                const auto value = child(1, item);
                if (!value.data.isNull())
                    append(result, value);
            };
            if (node.kind == ObjectProject) {
                const auto obj = left.data.toObject();
                for (auto it = obj.begin(); it != obj.end(); ++it)
                    one(it.value());
            } else
                for (const auto &item : left.data.toArray())
                    one(item);
            return result;
        }
        case MultiList:
        case MultiHash: {
            if (current.data.isNull())
                return {};
            auto result = node.kind == MultiList ? array() : object();
            for (qsizetype i = 0; i < node.children.size(); ++i)
                append(result, child(i, current),
                    node.kind == MultiHash ? std::optional<QString>(node.keys[i]) : std::nullopt);
            return result;
        }
        case Function:
            return function(node, current, depth);
        }
        fail(Error::Syntax, "Unknown JMESPath AST node");
    }
    QJsonValue search(int root, const QJsonValue &input) { return eval(root, measure(input)).data; }
};
}
QJsonValue searchJmespath(
    QStringView expression, const QJsonValue &input, const JmespathLimits &limits, JmespathStats *stats)
{
    JmespathStats counters;
    if (stats)
        *stats = counters;
    JmespathLimits maximum;
    maximum.fuel = 4000000; // Host-raised allowance; default remains one million.
    for (const auto member :
        { &JmespathLimits::expressionUnits, &JmespathLimits::parserDepth, &JmespathLimits::astNodes,
            &JmespathLimits::evaluationDepth, &JmespathLimits::fuel, &JmespathLimits::valueDepth,
            &JmespathLimits::valueNodes, &JmespathLimits::valueBytes, &JmespathLimits::collectionItems,
            &JmespathLimits::allocatedNodes, &JmespathLimits::allocatedBytes })
        require(limits.*member > 0 && limits.*member <= maximum.*member, Error::Budget,
            "Invalid JMESPath evaluation limits");
    Parser parser(expression, limits);
    const auto root = parser.parse();
    Evaluator evaluator(parser.nodes, limits, counters);
    try {
        auto result = evaluator.search(root, input);
        if (stats)
            *stats = counters;
        return result;
    } catch (...) {
        if (stats)
            *stats = counters;
        throw;
    }
}
}
