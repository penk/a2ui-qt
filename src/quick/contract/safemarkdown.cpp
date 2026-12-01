// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#include "safemarkdown.h"
#include <QTextBlock>
#include <QTextDocument>
#include <QTextFragment>
#include <QTextList>

namespace a2ui::quick::contract {
namespace {
class InertDocument : public QTextDocument
{
protected:
    QVariant loadResource(int, const QUrl &) override { return {}; }
};
// Escape EVERY ASCII punctuation character. The parser can never reinterpret
// decoded entities, image alt text or fragment boundaries as new syntax. New
// blocks/formatting tokens below are generated here, never copied from input.
QString literal(QStringView text)
{
    QString out;
    out.reserve(text.size() * 2);
    for (auto c : text) {
        const auto u = c.unicode();
        if (c == QLatin1Char('\n') || c == QLatin1Char('\r') || c == QChar::LineSeparator || c == QChar::ParagraphSeparator)
            out += QLatin1Char(' ');
        else if (u == 0 || (u < 32 && u != 9) || (u >= 0x202a && u <= 0x202e) || (u >= 0x2066 && u <= 0x2069))
            out += QChar::ReplacementCharacter;
        else {
            if ((u >= 33 && u <= 47) || (u >= 58 && u <= 64) || (u >= 91 && u <= 96) || (u >= 123 && u <= 126))
                out += QLatin1Char('\\');
            if (c != QChar::ObjectReplacementCharacter)
                out += c;
        }
    }
    return out;
}
QString code(QString text)
{
    // Keep HTML/link syntax escaped even if adjacent code runs would coalesce
    // delimiters when reparsed. Simple code retains its native monospace style.
    for (auto c : text) {
        if (QStringView(u"[<:@").contains(c))
            return literal(text);
    }
    text.replace(QChar::ObjectReplacementCharacter, QChar::ReplacementCharacter);
    text.replace(QChar(0), QChar::ReplacementCharacter);
    text.replace(QLatin1Char('\n'), QLatin1Char(' '));
    int longest = 0, run = 0;
    for (auto c : text) {
        run = c == QLatin1Char('`') ? run + 1 : 0;
        longest = qMax(longest, run);
    }
    const QString fence(longest + 1, QLatin1Char('`'));
    return fence + QLatin1Char(' ') + text + QLatin1Char(' ') + fence;
}
}
QString SafeMarkdown::prepare(const QString &input)
{
    if (input.size() > MaximumInput)
        return QStringLiteral("Content exceeds Markdown limit\\.");
    InertDocument document;
    document.setMarkdown(input, QTextDocument::MarkdownFeatures(QTextDocument::MarkdownDialectGitHub) | QTextDocument::MarkdownNoHTML);
    QString output;
    for (auto block = document.begin(); block.isValid(); block = block.next()) {
        if (!output.isEmpty())
            output += QStringLiteral("\n\n");
        const auto blockFormat = block.blockFormat();
        const auto heading = qBound(0, blockFormat.headingLevel(), 6);
        if (heading)
            output += QString(heading, QLatin1Char('#')) + QLatin1Char(' ');
        else if (auto *list = block.textList()) {
            const auto style = list->format().style();
            if (style == QTextListFormat::ListDecimal)
                output += QStringLiteral("1. ");
            else
                output += QStringLiteral("- ");
        }
        const bool blockCode = blockFormat.hasProperty(QTextFormat::BlockCodeFence)
            || blockFormat.hasProperty(QTextFormat::BlockCodeLanguage);
        for (auto it = block.begin(); !it.atEnd(); ++it) {
            const auto fragment = it.fragment();
            if (!fragment.isValid())
                continue;
            const auto format = fragment.charFormat();
            if (format.isImageFormat()) {
                output += literal(format.property(QTextFormat::ImageAltText).toString());
                continue;
            }
            const auto text = fragment.text();
            if (text.isEmpty())
                continue;
            if (format.fontFixedPitch() || blockCode) {
                output += code(text);
            } else {
                const bool bold = !heading && format.fontWeight() >= QFont::Bold;
                const bool italic = format.fontItalic();
                if (bold) output += QStringLiteral("**");
                if (italic) output += QLatin1Char('*');
                output += literal(text);
                if (italic) output += QLatin1Char('*');
                if (bold) output += QStringLiteral("**");
            }
        }
    }
    return output;
}
}
