// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#pragma once
#include <QObject>
class CockpitAcceptanceTest : public QObject {
    Q_OBJECT
private slots:
    void initTestCase();
    void malformedOfflineAndLongTraffic();
    void liveJourney();
    void hostWithdrawalOrderAndActions();
};
