// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <core/validation/schema.h>
#include <cstdio>
#ifdef A2UI_CROSSCHECK
#include "jsoncons_schema.h"
using namespace a2ui::crosscheck;
#else
using namespace a2ui;
#endif
int main(int argc, char **argv)
{
    QCoreApplication app(argc, argv);
    QFile in, out;
    if (!in.open(stdin, QIODevice::ReadOnly) || !out.open(stdout, QIODevice::WriteOnly))
        return 2;
    while (!in.atEnd()) {
        auto line = in.readLine();
        if (line.trimmed().isEmpty())
            continue;
        auto q = QJsonDocument::fromJson(line).object();
        QJsonObject a;
        QString phase = "compile";
        quint64 visits = 0;
        QElapsedTimer t;
        t.start();
        try {
            SchemaLimits limits;
            limits.instanceDepth = q.value("depth").toInt(100);
            limits.work = quint64(q.value("work").toDouble(200000));
            SchemaValidator v(limits);
            SchemaRegistry registry;
            const auto docs = q.value("registry").toObject();
            for (auto it = docs.begin(); it != docs.end(); ++it)
                registry.add(QUrl(it.key()), it.value());
            auto p = v.compile(q.value("schema"), registry);
            a.insert("compileNs", double(t.nsecsElapsed()));
            phase = "validate";
            t.restart();
            bool valid = v.isValid(p, q.value("instance"), q.value("formats").toBool(), &visits);
            a.insert("valid", valid);
            a.insert("visits", double(visits));
            a.insert("validationNs", double(t.nsecsElapsed()));
            if (q.value("issues").toBool()) {
                QJsonArray issues;
                for (auto issue : v.validate(p, q.value("instance")))
                    issues.append(QJsonObject{{"instancePath", issue.instancePath},
                                              {"schemaPath", issue.schemaPath},
                                              {"keyword", issue.keyword}});
                a.insert("issues", issues);
            }
            int repeats = q.value("repeat").toInt();
            if (repeats > 0) {
                t.restart();
                for (int i = 0; i < repeats; ++i)
                    v.isValid(p, q.value("instance"));
                a.insert("repeatNs", double(t.nsecsElapsed()) / repeats);
            }
        } catch (const std::exception &e) {
            a.insert("refused", phase);
            a.insert("visits", double(visits));
            a.insert("error", QString::fromUtf8(e.what()));
            a.insert("elapsedNs", double(t.nsecsElapsed()));
        }
        out.write(QJsonDocument(a).toJson(QJsonDocument::Compact));
        out.write("\n");
        out.flush();
    }
}
