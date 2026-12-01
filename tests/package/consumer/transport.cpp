// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#include <transport/jsonltransport.h>
#include <QBuffer>
#include <QCoreApplication>
#include <QJsonDocument>
int main(int argc, char **argv)
{
    QCoreApplication app(argc, argv);
    QByteArray data("{\"hello\":42}\n"), sent;
    QBuffer input(&data), output(&sent);
    if (!input.open(QIODevice::ReadOnly) || !output.open(QIODevice::WriteOnly)) return 1;
    a2ui::transport::JsonlTransport transport(&input, &output);
    int received = 0;
    QObject::connect(&transport, &a2ui::transport::Transport::received, &app,
        [&](QJsonObject message) { if (message.value(QStringLiteral("hello")).toInt() == 42) ++received; });
    transport.start();
    if (!transport.send({{QStringLiteral("reply"), true}})) return 2;
    QCoreApplication::processEvents();
    transport.finishInput();
    return received == 1 && QJsonDocument::fromJson(sent).object().value(QStringLiteral("reply")).toBool() ? 0 : 3;
}
