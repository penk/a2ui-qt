// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTextStream>
#include <algorithm>
#include <mcp/jmespath.h>
using namespace a2ui::mcp::detail;
int main(int argc, char **argv)
{
    QCoreApplication app(argc, argv);
    QFile file(QStringLiteral(A2UI_MCP_BENCH_PAYLOAD));
    if (!file.open(QIODevice::ReadOnly))
        return 2;
    const auto messages = QJsonDocument::fromJson(file.readAll()).array();
    const auto expressions = messages.at(1)
                                 .toObject()
                                 .value(QStringLiteral("updateDataModel"))
                                 .toObject()
                                 .value(QStringLiteral("value"))
                                 .toObject()
                                 .value(QStringLiteral("expr"))
                                 .toObject();
    QJsonArray rows, searchRows, readRows;
    for (int i = 0; i < 100; ++i) {
        rows.append(QJsonArray {
            QStringLiteral("FILE"), QStringLiteral("notes-%1.md").arg(i), QStringLiteral("12 KB") });
        searchRows.append(QJsonArray { QStringLiteral("/sandbox/notes-%1.md").arg(i) });
        readRows.append(QJsonArray { QStringLiteral("Line %1 of the selected file").arg(i) });
    }
    QList<QPair<QString, QString>> queries;
    for (const auto &name : { QStringLiteral("list"), QStringLiteral("search"), QStringLiteral("read") })
        queries.append({ name, expressions.value(name).toString() });
    QJsonObject timings;
    qsizetype checksum = 0;
    for (const auto &[name, query] : queries) {
        const QJsonObject input { { QStringLiteral("dir"),
                                      name == QLatin1String("read") ? QStringLiteral("/sandbox/notes-0.md")
                                                                    : QStringLiteral("/sandbox") },
            { QStringLiteral("rows"),
                name == QLatin1String("list")         ? rows
                    : name == QLatin1String("search") ? searchRows
                                                      : readRows },
            { QStringLiteral("pattern"), QStringLiteral("**/*.md") } };
        QList<double> samples;
        JmespathStats stats;
        for (int pass = 0; pass < 7; ++pass) {
            QElapsedTimer clock;
            clock.start();
            for (int i = 0; i < 100; ++i)
                checksum += searchJmespath(query, input, {}, &stats).toObject().size();
            samples.append(double(clock.nsecsElapsed()) / 100000.0);
        }
        std::sort(samples.begin(), samples.end());
        timings.insert(name,
            QJsonObject { { QStringLiteral("medianUs"), samples[3] },
                { QStringLiteral("minUs"), samples.first() }, { QStringLiteral("maxUs"), samples.last() },
                { QStringLiteral("steps"), stats.steps }, { QStringLiteral("allocatedNodes"), stats.nodes },
                { QStringLiteral("allocatedBytes"), stats.bytes } });
    }
    QTextStream(stdout) << QJsonDocument(
        QJsonObject { { QStringLiteral("rows"), 100 }, { QStringLiteral("samples"), 7 },
            { QStringLiteral("inputShapes"), QStringLiteral("list captures, search paths, read lines") },
            { QStringLiteral("evaluationsPerSample"), 100 }, { QStringLiteral("includesParsing"), true },
            { QStringLiteral("queries"), timings },
            { QStringLiteral("checksum"),
                checksum } }).toJson(QJsonDocument::Compact)
                        << Qt::endl;
}
