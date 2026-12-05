// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#include "regex.h"
#include <core/common/errors.h>
#include <QRegularExpression>
#include <algorithm>
#include <memory>
#include <vector>

namespace a2ui {
namespace {
using Range = std::pair<char32_t, char32_t>;
using Ranges = std::vector<Range>;
[[noreturn]] void reject(const char *token) { throw A2uiExpressionError(QString::fromLatin1(token)); }
static Ranges normalize(Ranges ranges)
{
    // Every operation is bounded by the 256-code-point input; no backtracking parser.
    std::sort(ranges.begin(), ranges.end());
    Ranges result;
    for (const auto &[lo, hi] : ranges) {
        if (!result.empty() && lo <= result.back().second + 1) result.back().second = std::max(hi, result.back().second);
        else result.emplace_back(lo, hi);
    }
    return result;
}
static Ranges unite(Ranges a, const Ranges &b) { a.insert(a.end(), b.begin(), b.end()); return normalize(std::move(a)); }
static Ranges complement(const Ranges &r)
{
    char32_t next = 0;
    Ranges result;
    for (const auto &[lo, hi] : normalize(r)) {
        if (lo > next) result.emplace_back(next, lo - 1);
        next = hi + 1;
    }
    if (next <= 0x10ffff) result.emplace_back(next, 0x10ffff);
    return result;
}
static bool overlap(const Ranges &a, const Ranges &b)
{
    size_t i = 0, j = 0;
    while (i < a.size() && j < b.size()) {
        if (a[i].first <= b[j].second && b[j].first <= a[i].second) return true;
        if (a[i].second < b[j].second) ++i; else ++j;
    }
    return false;
}
static Ranges characterClass(char32_t c)
{
    Ranges r;
    switch (c | 32) {
    case 'd': r = {{'0', '9'}}; break;
    case 'w': r = {{'0', '9'}, {'A', 'Z'}, {'_', '_'}, {'a', 'z'}}; break;
    case 's': r = {{9,13}, {32,32}, {160,160}, {5760,5760}, {8192,8202},
                  {8232,8233}, {8239,8239}, {8287,8287}, {12288,12288}, {65279,65279}}; break;
    default: reject("UNSUPPORTED_SYNTAX");
    }
    return c < 'a' ? complement(r) : r;
}
struct Node {
    enum Kind { Set, Sequence, Alternative, Group, Assertion, Repeat } kind;
    std::vector<std::unique_ptr<Node>> children;
    Ranges first, chars;
    QString emitted;
    bool nullable = false, hasUnbounded = false, hasRepeat = false;
    int minimum = 1, maximum = 1; // -1 = unbounded
    explicit Node(Kind k) : kind(k) {}
};
using Tree = std::unique_ptr<Node>;
static const Node &unwrap(const Node &node)
{
    const Node *p = &node;
    while ((p->kind == Node::Group || p->kind == Node::Sequence) && p->children.size() == 1) p = p->children[0].get();
    return *p;
}
static void summarize(Node &n)
{
    if (n.kind == Node::Set || n.kind == Node::Assertion) return;
    n.nullable = n.kind != Node::Alternative;
    bool prefixNullable = true;
    for (const auto &child : n.children) {
        n.chars = unite(std::move(n.chars), child->chars);
        n.hasUnbounded |= child->hasUnbounded;
        n.hasRepeat |= child->hasRepeat;
        if (prefixNullable || n.kind == Node::Alternative) n.first = unite(std::move(n.first), child->first);
        prefixNullable &= child->nullable;
        if (n.kind == Node::Alternative) n.nullable |= child->nullable;
        else n.nullable &= child->nullable;
    }
    if (n.kind == Node::Repeat) {
        n.hasRepeat = true;
        n.nullable = n.minimum == 0 || n.children[0]->nullable;
        n.hasUnbounded |= n.maximum < 0;
        if (n.maximum == 0) { n.first.clear(); n.chars.clear(); }
    }
}
class Parser {
    QList<char32_t> m_input;
    qsizetype m_pos = 0;
    char32_t peek() const { return m_pos < m_input.size() ? m_input[m_pos] : 0x110000; }
    char32_t take() { if (m_pos == m_input.size()) reject("UNSUPPORTED_SYNTAX"); return m_input[m_pos++]; }
    bool accept(char32_t c) { if (peek() != c) return false; ++m_pos; return true; }
    static bool digit(char32_t c) { return c >= '0' && c <= '9'; }
    char32_t hex(int count)
    {
        char32_t v = 0;
        for (int i = 0; i < count; ++i) {
            auto c = take();
            int x = c >= '0' && c <= '9' ? int(c - '0')
                  : c >= 'A' && c <= 'F' ? int(c - 'A' + 10)
                  : c >= 'a' && c <= 'f' ? int(c - 'a' + 10) : -1;
            if (x < 0) reject("UNSUPPORTED_SYNTAX");
            v = v * 16 + x;
        }
        return v;
    }
    Ranges escaped(bool inClass)
    {
        auto c = take();
        if (c == 'd' || c == 'D' || c == 'w' || c == 'W' || c == 's' || c == 'S') return characterClass(c);
        switch (c) {
        case 't': c = 9; break;
        case 'n': c = 10; break;
        case 'v': c = 11; break;
        case 'f': c = 12; break;
        case 'r': c = 13; break;
        case 'b': if (!inClass) reject("UNSUPPORTED_SYNTAX"); c = 8; break;
        case '0': if (digit(peek())) reject("UNSUPPORTED_SYNTAX"); c = 0; break;
        case 'x': c = hex(2); break;
        case 'u':
            if (accept('{')) {
                c = 0; int digits = 0;
                while (peek() != '}') {
                    if (++digits > 6) reject("UNSUPPORTED_SYNTAX");
                    c = c * 16 + hex(1);
                }
                if (!digits) reject("UNSUPPORTED_SYNTAX");
                take();
            } else {
                c = hex(4);
                if (c >= 0xd800 && c <= 0xdbff) {
                    if (!accept('\\') || !accept('u')) reject("UNSUPPORTED_SYNTAX");
                    auto low = hex(4);
                    if (low < 0xdc00 || low > 0xdfff) reject("UNSUPPORTED_SYNTAX");
                    c = 0x10000 + ((c - 0xd800) << 10) + low - 0xdc00;
                }
            }
            if (c > 0x10ffff || (c >= 0xd800 && c <= 0xdfff)) reject("UNSUPPORTED_SYNTAX");
            break;
        default:
            if (!QStringLiteral("^$\\.*+?()[]{}|/").contains(QChar(ushort(c))) && !(inClass && c == '-'))
                reject("UNSUPPORTED_SYNTAX");
        }
        return {{c, c}};
    }
    Tree set(Ranges r) {
        auto n = std::make_unique<Node>(Node::Set);
        n->first = n->chars = normalize(std::move(r));
        return n;
    }
    Ranges classAtom()
    {
        auto c = take();
        return c == '\\' ? escaped(true) : Ranges{{c,c}};
    }
    Tree atom()
    {
        auto c = take();
        if (c == '(') {
            auto n = std::make_unique<Node>(Node::Group);
            n->emitted = QStringLiteral("(");
            if (accept('?')) {
                auto extension = take();
                if (extension == ':') n->emitted = QStringLiteral("(?:");
                else if (extension == '=' || extension == '!') {
                    n->kind = Node::Assertion;
                    n->emitted = extension == '=' ? QStringLiteral("(?=") : QStringLiteral("(?!");
                } else reject("UNSUPPORTED_SYNTAX");
            }
            n->children.push_back(alternation());
            if (!accept(')')) reject("UNSUPPORTED_SYNTAX");
            if (n->kind == Node::Assertion) {
                n->nullable = true;
                n->hasUnbounded = n->children[0]->hasUnbounded;
                n->hasRepeat = n->children[0]->hasRepeat;
            } else summarize(*n);
            return n;
        }
        if (c == '[') {
            bool negated = accept('^');
            Ranges ranges;
            while (peek() != ']') {
                auto a = classAtom();
                if (peek() == '-' && m_pos + 1 < m_input.size() && m_input[m_pos + 1] != ']') {
                    take(); auto b = classAtom();
                    if (a.size() != 1 || b.size() != 1 || a[0].first != a[0].second
                        || b[0].first != b[0].second || a[0].first > b[0].first) reject("UNSUPPORTED_SYNTAX");
                    ranges.emplace_back(a[0].first, b[0].first);
                } else ranges.insert(ranges.end(), a.begin(), a.end());
            }
            take(); ranges = normalize(std::move(ranges));
            return set(negated ? complement(ranges) : ranges);
        }
        if (c == '.') return set(complement({{10,10},{13,13},{0x2028,0x2029}}));
        if (c == '^' || c == '$' || (c == '\\' && (peek() == 'b' || peek() == 'B'))) {
            auto n = std::make_unique<Node>(Node::Assertion); n->nullable = true;
            if (c == '^') n->emitted = QStringLiteral("\\A");
            else if (c == '$') n->emitted = QStringLiteral("\\z");
            else {
                const bool positive = take() == 'b';
                const QString boundary = QStringLiteral("(?:(?<=[A-Za-z0-9_])(?![A-Za-z0-9_])|(?<![A-Za-z0-9_])(?=[A-Za-z0-9_]))");
                n->emitted = positive ? boundary : QStringLiteral("(?!%1)").arg(boundary);
            }
            return n;
        }
        if (c == '\\') return set(escaped(false));
        if (c == ')' || c == '*' || c == '+' || c == '?' || c == '{' || c == '}' || c == ']') reject("UNSUPPORTED_SYNTAX");
        return set({{c,c}});
    }
    int bound()
    {
        if (!digit(peek())) reject("UNSUPPORTED_SYNTAX");
        int n = 0;
        while (digit(peek())) {
            n = n * 10 + int(take() - '0');
            if (n > 65535) reject("UNSUPPORTED_SYNTAX"); // PCRE2's counted-repeat limit
        }
        return n;
    }
    Tree quantified()
    {
        auto n = atom();
        auto c = peek();
        if (c != '*' && c != '+' && c != '?' && c != '{') return n;
        if (n->kind == Node::Assertion) reject("UNSUPPORTED_SYNTAX");
        auto r = std::make_unique<Node>(Node::Repeat);
        take();
        if (c == '*') { r->minimum = 0; r->maximum = -1; r->emitted = QStringLiteral("*"); }
        else if (c == '+') { r->minimum = 1; r->maximum = -1; r->emitted = QStringLiteral("+"); }
        else if (c == '?') { r->minimum = 0; r->maximum = 1; r->emitted = QStringLiteral("?"); }
        else {
            r->minimum = r->maximum = bound();
            if (accept(',')) r->maximum = peek() == '}' ? -1 : bound();
            if (!accept('}') || (r->maximum >= 0 && r->minimum > r->maximum)) reject("UNSUPPORTED_SYNTAX");
            r->emitted = r->maximum == r->minimum ? QStringLiteral("{%1}").arg(r->minimum)
                : r->maximum < 0 ? QStringLiteral("{%1,}").arg(r->minimum)
                : QStringLiteral("{%1,%2}").arg(r->minimum).arg(r->maximum);
        }
        if (accept('?')) r->emitted += QLatin1Char('?');
        r->children.push_back(std::move(n)); summarize(*r);
        return r;
    }
    Tree sequence()
    {
        auto n = std::make_unique<Node>(Node::Sequence);
        while (m_pos < m_input.size() && peek() != ')' && peek() != '|') n->children.push_back(quantified());
        summarize(*n); return n;
    }
    Tree alternation()
    {
        auto n = sequence();
        if (!accept('|')) return n;
        auto alt = std::make_unique<Node>(Node::Alternative);
        alt->children.push_back(std::move(n));
        do { alt->children.push_back(sequence()); } while (accept('|'));
        summarize(*alt); return alt;
    }
public:
    explicit Parser(QStringView pattern) {
        for (qsizetype i = 0; i < pattern.size(); ++i) {
            char32_t c = pattern[i].unicode();
            if (QChar::isHighSurrogate(c)) {
                if (++i == pattern.size() || !pattern[i].isLowSurrogate()) reject("UNSUPPORTED_SYNTAX");
                c = QChar::surrogateToUcs4(QChar(ushort(c)), pattern[i]);
            } else if (QChar::isLowSurrogate(c)) reject("UNSUPPORTED_SYNTAX");
            m_input.append(c);
            if (m_input.size() > 256) reject("PATTERN_TOO_LONG");
        }
    }
    Tree parse() { auto n = alternation(); if (m_pos != m_input.size()) reject("UNSUPPORTED_SYNTAX"); return n; }
};
// A conservative bound on competing finite paths. Saturation keeps analysis
// independent of repeat counts, while retaining small bounded expressions.
static constexpr qsizetype maxRepeatPaths = 1024;
static qsizetype addPaths(qsizetype a, qsizetype b)
{
    return a > maxRepeatPaths || b > maxRepeatPaths || a > maxRepeatPaths-b
        ? maxRepeatPaths+1 : a+b;
}
static qsizetype multiplyPaths(qsizetype a, qsizetype b)
{
    return a > maxRepeatPaths/b ? maxRepeatPaths+1 : a*b;
}
static qsizetype powerPaths(qsizetype base, int exponent)
{
    qsizetype result = 1;
    while (exponent) {
        if (exponent & 1) result = multiplyPaths(result,base);
        if (result > maxRepeatPaths) return result;
        exponent >>= 1;
        if (exponent) base = multiplyPaths(base,base);
    }
    return result;
}
static bool overlappingBranches(const Node &node)
{
    Ranges previous;
    bool nullable = false;
    for (const auto &branch : node.children) {
        if (overlap(previous,branch->first) || nullable || branch->nullable) return true;
        previous = unite(std::move(previous),branch->first);
        nullable |= branch->nullable;
    }
    return false;
}
// Simple repeated fields with a required, disjoint delimiter have one parse
// per input. In particular, optional spaces followed by a non-space atom do
// not create ambiguity when that unit repeats.
static bool delimitedSequence(const Node &node)
{
    if (node.kind != Node::Sequence) return false;
    Ranges varying;
    bool hasVariable = false;
    for (const auto &child : node.children) {
        const auto &atom = unwrap(*child);
        if (atom.kind == Node::Assertion) continue;
        if (atom.kind == Node::Set) {
            if (!overlap(varying,atom.chars)) varying.clear();
        } else if (atom.kind == Node::Repeat && unwrap(*atom.children[0]).kind == Node::Set) {
            if (!atom.maximum) continue;
            const bool variable = atom.maximum < 0 || atom.minimum != atom.maximum;
            if (variable && overlap(varying,atom.chars)) return false;
            if (atom.minimum > 0 && !overlap(varying,atom.chars)) varying.clear();
            if (variable) { varying = unite(std::move(varying),atom.chars); hasVariable = true; }
        } else return false;
    }
    return hasVariable && varying.empty();
}
static qsizetype finitePaths(const Node &node)
{
    if (node.kind == Node::Set || node.kind == Node::Assertion || delimitedSequence(node)) return 1;
    if (node.kind == Node::Repeat) {
        if (!node.maximum) return 1;
        const auto body = finitePaths(*node.children[0]);
        if (node.maximum < 0) return body > 1 ? maxRepeatPaths+1 : 1;
        if (body == 1) return std::min(qsizetype(node.maximum-node.minimum)+1,maxRepeatPaths+1);
        auto term = powerPaths(body,node.minimum);
        qsizetype total = 0;
        // With body >= 2, saturation ends this sum after at most 11 terms.
        for (int count = node.minimum; count <= node.maximum; ++count) {
            total = addPaths(total,term);
            if (total > maxRepeatPaths) return total;
            term = multiplyPaths(term,body);
        }
        return total;
    }
    const bool alternative = node.kind == Node::Alternative;
    const bool ambiguous = alternative && overlappingBranches(node);
    qsizetype paths = alternative ? 0 : 1;
    for (const auto &child : node.children) {
        const auto cost = finitePaths(*child);
        paths = !alternative ? multiplyPaths(paths,cost)
            : ambiguous ? addPaths(paths,cost) : std::max(paths,cost);
    }
    return std::max(qsizetype(1),paths);
}
static void analyze(const Node &n, bool &nested, bool &alternation, bool &adjacent)
{
    for (const auto &child : n.children) analyze(*child, nested, alternation, adjacent);
    if (n.kind == Node::Repeat) {
        const bool multiple = n.maximum < 0 || n.maximum > 1;
        if (multiple && n.children[0]->hasUnbounded) nested = true;
        if (multiple && finitePaths(*n.children[0]) > 1 && finitePaths(n) > maxRepeatPaths) {
            if (n.children[0]->hasRepeat) nested = true;
            else alternation = true;
        }
    }
    if (n.kind == Node::Sequence) {
        Ranges previous;
        qsizetype paths = 1;
        bool unbounded = false, varying = false;
        for (const auto &child : n.children) {
            const auto &atom = unwrap(*child);
            if (child->chars.empty()) continue;
            const bool infinite = atom.kind == Node::Repeat && atom.maximum < 0;
            const auto cost = infinite ? maxRepeatPaths+1 : finitePaths(*child);
            const bool varies = infinite || cost > 1;
            const bool intersects = overlap(previous,child->first);
            if (unbounded && infinite && overlap(previous,child->chars)) adjacent = true;
            if (intersects && varying && varies
                && multiplyPaths(paths,cost) > maxRepeatPaths) adjacent = true;
            if (!child->nullable && !intersects) {
                previous.clear(); paths = 1; unbounded = varying = false;
            }
            previous = unite(std::move(previous),child->chars);
            paths = multiplyPaths(paths,cost);
            unbounded |= infinite;
            varying |= varies;
        }
    }
}
// A caller can additionally cap counted-repeat expansion before the host
// compiler sees it. Zero disables this additional expansion cap.
static qsizetype expandedSize(const Node &node, qsizetype limit)
{
    qsizetype size = 1;
    for (const auto &child : node.children) {
        const auto cost = expandedSize(*child,limit);
        if (cost > limit-size) reject("REGEX_COMPILE_LIMIT");
        size += cost;
    }
    if (node.kind == Node::Repeat) {
        const auto count = std::max(1,node.maximum < 0 ? node.minimum : node.maximum);
        if (size > limit/count) reject("REGEX_COMPILE_LIMIT");
        size *= count;
    }
    return size;
}
static QString translate(const Node &n)
{
    if (n.kind == Node::Set) {
        if (n.chars.empty()) return QStringLiteral("(?!)");
        QString out = QStringLiteral("[");
        // Surrogates cannot appear in a UTF pattern, even in the complement of a class.
        for (auto [lo, hi] : n.chars) {
            auto emitRange = [&](char32_t a, char32_t b) {
                if (a > b) return;
                out += QStringLiteral("\\x{%1}").arg(uint(a), 0, 16);
                if (a != b) out += QStringLiteral("-\\x{%1}").arg(uint(b), 0, 16);
            };
            if (lo < 0xd800) emitRange(lo, std::min(hi, char32_t(0xd7ff)));
            if (hi > 0xdfff) emitRange(std::max(lo, char32_t(0xe000)), hi);
        }
        return out + QLatin1Char(']');
    }
    if (n.kind == Node::Assertion && n.children.empty()) return n.emitted;
    if (n.kind == Node::Repeat) return QStringLiteral("(?:") + translate(*n.children[0]) + QLatin1Char(')') + n.emitted;
    if (n.kind == Node::Group || n.kind == Node::Assertion) return n.emitted + translate(*n.children[0]) + QLatin1Char(')');
    QString out;
    bool first = true;
    for (const auto &child : n.children) {
        if (n.kind == Node::Alternative && !first) out += QLatin1Char('|');
        out += translate(*child);
        first = false;
    }
    return n.kind == Node::Alternative ? QStringLiteral("(?:") + out + QLatin1Char(')') : out;
}
}
QString safeRegexPattern(QStringView pattern, qsizetype maxExpansion)
{
    auto ast = Parser(pattern).parse();
    bool nested = false, alternation = false, adjacent = false;
    analyze(*ast, nested, alternation, adjacent);
    if (nested) reject("NESTED_QUANTIFIER");
    if (alternation) reject("OVERLAPPING_ALTERNATION");
    if (adjacent) reject("ADJACENT_OVERLAP");
    if (maxExpansion > 0) expandedSize(*ast,maxExpansion);
    return translate(*ast);
}
bool regexMatches(QStringView pattern, QStringView value)
{
    qsizetype count = 0;
    for (qsizetype i = 0; i < value.size(); ++i) {
        if (value[i].isHighSurrogate() && i + 1 < value.size() && value[i + 1].isLowSurrogate()) ++i;
        if (++count > 4096) return false;
    }
    const QRegularExpression re(QStringLiteral("(*LIMIT_MATCH=100000)(*LIMIT_DEPTH=20000)") + safeRegexPattern(pattern));
    if (!re.isValid()) reject("UNSUPPORTED_SYNTAX");
    const auto match = re.match(value.toString());
    if (!match.isValid()) throw A2uiExpressionError(QStringLiteral("Regex match work limit exceeded"));
    return match.hasMatch();
}
}
