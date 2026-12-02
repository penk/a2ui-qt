// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#pragma once
#include <QObject>

class ViewerDataTest : public QObject
{
    Q_OBJECT
private slots:
    void help();
    void surfacePalette();
    void firstExample_data();
    void firstExample();
};
