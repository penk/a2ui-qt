// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#pragma once
#include <QObject>
class RenderingTest : public QObject {
    Q_OBJECT
private slots:
    void surfaceQmlAndCustomFallbacks();
    void hostNetworkAndDisabledServices();
    void metadataAndInheritedAccessibility();
    void scaffolds_data();
    void scaffolds();
    void inputActionAndActivation();
    void identityAndFallbacks();
    void hostileGraphAndScale();
    void rapidLifecycleAndReentrantDelete();
    void engineDestroyedFirstAndSwap();
    void activationGuardMutationRegression();
    void duplicateSurfaceMutationRegression();
};
