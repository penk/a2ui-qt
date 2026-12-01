// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

// Same process, identical immutable Qt inputs, separate backend namespaces.
#include "jsoncons_schema.h"
#include <QCoreApplication>
#include <QElapsedTimer>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <algorithm>
#include <core/validation/schema.h>
#include <cstdio>

namespace qt = a2ui;
namespace jc = a2ui::crosscheck;
namespace {
QJsonObject load()
{
    QFile file(QStringLiteral(A2UI_BENCH_INPUTS));
    if (!file.open(QIODevice::ReadOnly))
        throw std::runtime_error("missing agreement inputs");
    return QJsonDocument::fromJson(file.readAll()).object();
}
template <class Registry> Registry registry(const QJsonObject &documents, QJsonValue catalog)
{
    Registry result;
    for (auto it = documents.begin(); it != documents.end(); ++it) {
        if (it.key().contains(QLatin1Char('/')))
            continue;
        const auto value = it.key() == QLatin1String("catalog.json") ? catalog : it.value();
        result.add(QUrl(it.key()), value);
        for (const auto &base : {QStringLiteral("https://a2ui.org/specification/v1_0/"),
                                 QStringLiteral("https://a2ui.org/specification/v1_0/json/"),
                                 QStringLiteral("https://a2ui.org/specification/v1_0/catalogs/basic/"),
                                 QStringLiteral("https://spike.invalid/")})
            result.add(QUrl(base + it.key()), value);
    }
    return result;
}
struct Pair {
    qt::CompiledSchema qt;
    jc::CompiledSchema jsoncons;
    QJsonValue value;
    QString group;
};
template <class F> double time(F function, int repeats)
{
    QElapsedTimer timer;
    timer.start();
    for (int i = 0; i < repeats; ++i)
        function();
    return double(timer.nsecsElapsed()) / repeats;
}
QJsonObject samples(QString name, const std::function<void()> &qt, const std::function<void()> &jsoncons,
                    int repeats, int messages = 1)
{
    qt();
    jsoncons();
    QList<double> q, j;
    QJsonArray raw;
    for (int run = 0; run < 5; ++run) {
        // Alternate order to reduce systematic thermal/order bias.
        double a, b;
        if (run % 2) {
            b = time(jsoncons, repeats);
            a = time(qt, repeats);
        } else {
            a = time(qt, repeats);
            b = time(jsoncons, repeats);
        }
        q.append(a / messages);
        j.append(b / messages);
        raw.append(QJsonObject{{QStringLiteral("qtNs"), a / messages},
                               {QStringLiteral("jsonconsNs"), b / messages}});
    }
    std::sort(q.begin(), q.end());
    std::sort(j.begin(), j.end());
    return {{QStringLiteral("name"), name},       {QStringLiteral("messages"), messages},
            {QStringLiteral("repeats"), repeats}, {QStringLiteral("qtNs"), q[2]},
            {QStringLiteral("jsonconsNs"), j[2]}, {QStringLiteral("runs"), raw}};
}
} // namespace
int main(int argc, char **argv)
{
    QCoreApplication app(argc, argv);
    try {
        const auto input = load();
        const auto documents = input.value(QStringLiteral("documents")).toObject();
        const auto catalogs = input.value(QStringLiteral("catalogs")).toObject();
        qt::SchemaLimits qlimits;
        jc::SchemaLimits jlimits;
        qlimits.instanceDepth = jlimits.instanceDepth = 100;
        qt::SchemaValidator qv(qlimits);
        jc::SchemaValidator jv(jlimits);
        QMap<QString, qt::CompiledSchema> qp;
        QMap<QString, jc::CompiledSchema> jp;
        QList<Pair> pairs;
        QJsonArray result;
        volatile bool sink = false;
        for (const auto &row : input.value(QStringLiteral("queries")).toArray()) {
            const auto query = row.toObject();
            const auto key = query.value(QStringLiteral("catalog")).toString();
            if (!qp.contains(key)) {
                qp.insert(key, qv.compile(documents.value(QStringLiteral("agent_to_renderer.json")),
                                          registry<qt::SchemaRegistry>(documents, catalogs.value(key))));
                jp.insert(key, jv.compile(documents.value(QStringLiteral("agent_to_renderer.json")),
                                          registry<jc::SchemaRegistry>(documents, catalogs.value(key))));
            }
            Pair pair{qp.value(key), jp.value(key), query.value(QStringLiteral("instance")),
                      query.value(QStringLiteral("group")).toString()};
            if (qv.isValid(pair.qt, pair.value) != jv.isValid(pair.jsoncons, pair.value))
                throw std::runtime_error("benchmark backends disagree on corpus");
            pairs.append(std::move(pair));
        }
        for (const auto &group : {QStringLiteral("example"), QStringLiteral("validator")}) {
            QList<Pair> selected;
            for (const auto &pair : pairs)
                if (pair.group == group)
                    selected.append(pair);
            if (selected.size() != (group == QLatin1String("example") ? 126 : 121))
                throw std::runtime_error("unexpected benchmark corpus size");
            result.append(samples(
                group,
                [&] {
                    for (const auto &p : selected)
                        sink = qv.isValid(p.qt, p.value);
                },
                [&] {
                    for (const auto &p : selected)
                        sink = jv.isValid(p.jsoncons, p.value);
                },
                50, int(selected.size())));
        }
        const auto qregistry =
            registry<qt::SchemaRegistry>(documents, documents.value(QStringLiteral("catalog.json")));
        const auto jregistry =
            registry<jc::SchemaRegistry>(documents, documents.value(QStringLiteral("catalog.json")));
        const auto component =
            QJsonObject{{QStringLiteral("type"), QStringLiteral("object")},
                        {QStringLiteral("allOf"),
                         QJsonArray{QJsonObject{{QStringLiteral("$ref"),
                                                 QStringLiteral("common_types.json#/$defs/ComponentCommon")}},
                                    QJsonObject{{QStringLiteral("$ref"),
                                                 QStringLiteral("catalog.json#/components/Text")}}}},
                        {QStringLiteral("unevaluatedProperties"), false}};
        const auto value = QJsonObject{{QStringLiteral("id"), QStringLiteral("root")},
                                       {QStringLiteral("component"), QStringLiteral("Text")},
                                       {QStringLiteral("text"), QStringLiteral("Hello")}};
        // First use is captured before warming this component's programs.
        qt::CompiledSchema qc;
        jc::CompiledSchema jc;
        const auto qtCompile = time([&] { qc = qv.compile(component, qregistry); }, 1);
        const auto jcCompile = time([&] { jc = jv.compile(component, jregistry); }, 1);
        const auto qtFirst = time([&] { sink = qv.isValid(qc, value); }, 1);
        const auto jcFirst = time([&] { sink = jv.isValid(jc, value); }, 1);
        if (!qv.isValid(qc, value) || !jv.isValid(jc, value))
            throw std::runtime_error("invalid benchmark component");
        result.append(
            QJsonObject{{QStringLiteral("name"), QStringLiteral("component-first-compile-plus-validation")},
                        {QStringLiteral("qtNs"), qtCompile + qtFirst},
                        {QStringLiteral("jsonconsNs"), jcCompile + jcFirst},
                        {QStringLiteral("qtCompileNs"), qtCompile},
                        {QStringLiteral("jsonconsCompileNs"), jcCompile},
                        {QStringLiteral("qtFirstNs"), qtFirst},
                        {QStringLiteral("jsonconsFirstNs"), jcFirst}});
        result.append(samples(
            QStringLiteral("component"), [&] { sink = qv.isValid(qc, value); },
            [&] { sink = jv.isValid(jc, value); }, 5000));
        const auto wire = QJsonObject{{QStringLiteral("version"), QStringLiteral("1.0")},
                                      {QStringLiteral("updateComponents"),
                                       QJsonObject{{QStringLiteral("surfaceId"), QStringLiteral("s")},
                                                   {QStringLiteral("components"), QJsonArray{value}}}}};
        const auto qw = qv.compile(documents.value(QStringLiteral("agent_to_renderer.json")), qregistry);
        const auto jw = jv.compile(documents.value(QStringLiteral("agent_to_renderer.json")), jregistry);
        if (!qv.isValid(qw, wire) || !jv.isValid(jw, wire))
            throw std::runtime_error("invalid benchmark wire message");
        if (app.arguments().contains(QStringLiteral("--profile-qt")) ||
            app.arguments().contains(QStringLiteral("--profile-jsoncons"))) {
            const bool useQt = app.arguments().contains(QStringLiteral("--profile-qt"));
            fprintf(stderr, "PROFILE READY\n");
            fflush(stderr);
            QElapsedTimer profile;
            profile.start();
            while (profile.elapsed() < 5000)
                sink = useQt ? qv.isValid(qw, wire) : jv.isValid(jw, wire);
        }
        result.append(samples(
            QStringLiteral("wire"), [&] { sink = qv.isValid(qw, wire); },
            [&] { sink = jv.isValid(jw, wire); }, 5000));
        Q_UNUSED(sink);
        const auto bytes = QJsonDocument(result).toJson();
        fwrite(bytes.constData(), 1, size_t(bytes.size()), stdout);
        return 0;
    } catch (const std::exception &error) {
        fprintf(stderr, "%s\n", error.what());
        return 1;
    }
}
