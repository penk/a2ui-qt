// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#pragma once
#include <QObject>
class ViewerMcpTest : public QObject {
    Q_OBJECT
private slots:
    void initTestCase();
    void init();
    void flags_data();
    void flags();
    void endpoint_data();
    void endpoint();
    void grants_data();
    void grants();
    void configuration();
    void stdioConfiguration();
    void bootstrapArguments();
    void noDefaultGrant();
    void commandLineStartup();
    void sample();
    void viewerStates();
    void cancellationAndClose();
    void resetWhilePending();
    void windowCloseWaitsForStdio();
    void denialAndSafeLog();
    void htmlNotice();
    void publishedOptions();
    void directoryTextLimits();
    void publishedNotice_data();
    void publishedNotice();
    void publishedOuterHasNoSidecarGrants();
    void sidecarKeepsOuterProcessor();
};
