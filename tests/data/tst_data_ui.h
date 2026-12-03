// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#pragma once
#include <QObject>

class DataUiTest : public QObject
{
    Q_OBJECT
private slots:
    void initTestCase();
    void init();
    void charts_data();
    void charts();
    void barVariants();
    void dateTickLabels();
    void invalidChartAndAccessibility();
    void rightToLeft();
    void table();
    void surfaceFont();
    void applicationFont();
    void applicationEventFilter();
    void layouts();
    void wrappedLayout();
    void statusDisplays();
    void tableLarge();
    void tableReorder_data();
    void tableReorder();
    void chartLarge();
    void paletteContrast();
    void nativeForeground_data();
    void nativeForeground();
    void themedComponents();
    void customStyle();
    void imagePlaceholderFont();
    void basicFonts();
    void pieCoverage();
    void progressGeometry();
    void progressPolish();
    void chartHeadroom();
    void chartStartupUpdate();
    void systemPaletteContrast_data();
    void systemPaletteContrast();
    void plotAlignment_data();
    void plotAlignment();
    void lineAlignment();
    void tickSpacing();
    void pieRadius_data();
    void pieRadius();
    void exampleLayout_data();
    void exampleLayout();
#ifdef A2UI_TEST_GRAPHS
    void graphsWarnings_data();
    void graphsWarnings();
#endif
};
