// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#pragma once
#include <QObject>
class NavigationTest : public QObject {
    Q_OBJECT
private slots:
    void initTestCase();
    void init();
    void tabs();
    void tabsKeepSelectionOnPropsUpdate();
    void choiceKeepsControlsAndState();
    void modal();
    void popupFallbackAndAccessibility();
    void media();
};
