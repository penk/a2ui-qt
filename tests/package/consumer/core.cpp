// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#include <core/processing/messageprocessor.h>
#include <QCoreApplication>
int main(int argc, char **argv)
{
    QCoreApplication app(argc, argv);
    a2ui::MessageProcessor processor({a2ui::Catalog::basic()});
    processor.processBytes(R"({"version":"1.0","createSurface":{"surfaceId":"s","catalogId":"https://a2ui.org/specification/v1_0/catalogs/basic/catalog.json","components":[{"id":"root","component":"Text","text":"Hello"}],"dataModel":{"answer":42}}})");
    auto *surface = processor.model().surface(u"s");
    return surface && surface->dataModel().get(a2ui::JsonPointer::parse(u"/answer")).toInt() == 42 ? 0 : 1;
}
