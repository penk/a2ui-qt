// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

// Product-level counterpart. Run this same executable with each Core dylib.
#include <QCoreApplication>
#include <QElapsedTimer>
#include <QJsonDocument>
#include <core/catalog/catalog.h>
#include <cstdio>
using namespace a2ui;
int main(int argc, char **argv)
{
    QCoreApplication app(argc, argv);
    QElapsedTimer timer;
    timer.start();
    auto catalog = Catalog::basic();
    const auto load = timer.nsecsElapsed();
    PayloadValidator validator(catalog);
    const QJsonObject component{{QStringLiteral("id"), QStringLiteral("root")},
                                {QStringLiteral("component"), QStringLiteral("Text")},
                                {QStringLiteral("text"), QStringLiteral("hello")}};
    timer.restart();
    validator.validateComponent(component);
    const auto first = timer.nsecsElapsed();
    timer.restart();
    for (int i = 0; i < 5000; ++i)
        validator.validateComponent(component);
    const auto warm = double(timer.nsecsElapsed()) / 5000;
    const auto result = QJsonDocument(QJsonObject{{QStringLiteral("loadNs"), double(load)},
                                                  {QStringLiteral("firstNs"), double(first)},
                                                  {QStringLiteral("warmNs"), warm}})
                            .toJson();
    fwrite(result.constData(), 1, size_t(result.size()), stdout);
    if (app.arguments().contains(QStringLiteral("--profile-load"))) {
        fprintf(stderr, "PROFILE READY\n");
        fflush(stderr);
        QElapsedTimer profile;
        profile.start();
        const auto document = catalog.api().document();
        while (profile.elapsed() < 5000) {
            const auto repeated = CatalogApi::fromJson(document);
            if (repeated.components().isEmpty()) return 2;
        }
    }
}
