// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#pragma once
#include <quick/contract/safemarkdown.h>
#include <QGuiApplication>
#include <QQuickWindow>
#include <QQuickTextDocument>
#include <QTextBlock>
#include <QTextDocument>
#include <QTextFormat>
#include <QTextFragment>
#include <QSet>

// Walk QObject ownership plus visual ancestry, including popup overlays and
// secondary windows. Never rely on the basic component's implementation shape.
inline QStringList auditAgentText(const QString &payload, const QString &marker, int *matched = nullptr)
{
    QStringList failures;
    QList<QObject *> pending;
    for (auto *window : QGuiApplication::allWindows()) pending.append(window);
    QSet<QObject *> seen;
    const auto prepared = a2ui::quick::contract::SafeMarkdown::prepare(payload);
    while (!pending.isEmpty()) {
        auto *object = pending.takeLast();
        if (!object || seen.contains(object)) continue;
        seen.insert(object);
        pending.append(object->children());
        if (auto *window = qobject_cast<QQuickWindow *>(object)) pending.append(window->contentItem());
        if (auto *item = qobject_cast<QQuickItem *>(object))
            for (auto *child : item->childItems()) pending.append(child);
        const auto text = object->property("text").toString();
        if (text.contains(marker) && object->metaObject()->indexOfProperty("textFormat") >= 0) {
            if (matched) ++*matched;
            const int format = object->property("textFormat").toInt();
            const bool sanitizedMarkdown = format == int(Qt::MarkdownText) && text == prepared;
            if (format != 0 && !sanitizedMarkdown)
                failures.append(QStringLiteral("%1 %2 uses textFormat %3: %4")
                    .arg(QString::fromLatin1(object->metaObject()->className()), object->objectName()).arg(format).arg(text));
        }
        if (auto *document = object->property("textDocument").value<QQuickTextDocument *>(); document && document->textDocument()) {
            for (auto block = document->textDocument()->begin(); block.isValid(); block = block.next()) {
                for (auto fragment = block.begin(); !fragment.atEnd(); ++fragment) {
                    if (fragment.fragment().isValid() && fragment.fragment().charFormat().isImageFormat())
                        failures.append(QStringLiteral("Inline image in %1").arg(object->objectName()));
                }
            }
        }
        const auto source = object->property("source").toUrl();
        if ((source.isLocalFile() && source.toString().contains(marker)) || source.host() == QLatin1String("agent.invalid"))
            failures.append(QStringLiteral("Agent image/resource source: %1").arg(source.toString()));
    }
    return failures;
}
