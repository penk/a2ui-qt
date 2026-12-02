// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#include <quick/registry/a2uidatagraphs.h>
#include <QGuiApplication>
#include <QQmlEngine>
#include <exception>

int main(int argc, char **argv)
{
    QGuiApplication app(argc, argv);
    QQmlEngine engine;
    try { a2ui::quick::registerDataGraphs(&engine); }
    catch (const std::exception &) { return 1; }
    return 0;
}
