// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#include "tst_data_cli.h"
#include <QtTest>
#include <QProcess>
#include <QTemporaryDir>
#include <QImage>
#include <QFile>
#include <quick/catalog/data/chartgeometry.h>

void ViewerDataTest::help()
{
    QProcess child;
    child.start(QStringLiteral(A2UI_VIEWER_EXE), {QStringLiteral("--help")});
    QVERIFY(child.waitForFinished(30000));
    const auto errors = child.readAllStandardError();
    QVERIFY2(child.exitCode() == 0, errors.constData());
    const auto output = child.readAllStandardOutput();
    QCOMPARE(output.contains("--graphs"), bool(A2UI_VIEWER_GRAPHS_AVAILABLE));
    QVERIFY(output.contains("--viewport"));
    QVERIFY(output.contains("--palette"));
}

void ViewerDataTest::surfacePalette()
{
    QTemporaryDir directory;
    QFile palette(directory.filePath(QStringLiteral("palette.json")));
    QVERIFY(palette.open(QIODevice::WriteOnly));
    palette.write(R"({"base":"#ede8df","window":"#ececec","dark":"#bdbdbd","text":"#1c1c1c"})");
    palette.close();
    const auto screenshot = directory.filePath(QStringLiteral("palette.png"));
    QProcess child;
    child.setProcessChannelMode(QProcess::MergedChannels);
    child.start(QStringLiteral(A2UI_VIEWER_EXE), {QStringLiteral("--examples"), QStringLiteral(A2UI_SOURCE_DIR "/examples/data"),
        QStringLiteral("--light"), QStringLiteral("--palette"), palette.fileName(), QStringLiteral("--size"), QStringLiteral("1280x1200"),
        QStringLiteral("--screenshot"), screenshot});
    QVERIFY(child.waitForFinished(30000));
    const auto output = child.readAll();
    QVERIFY2(child.exitCode() == 0, output.constData());
    const QImage image(screenshot);
    QVERIFY(!image.isNull());
    QCOMPARE(image.pixelColor(310 * image.width() / 1280, 300 * image.height() / 1200), QColor(QStringLiteral("#ede8df")));
}

void ViewerDataTest::firstExample_data()
{
    QTest::addColumn<bool>("graphs");
    QTest::addColumn<QString>("viewport");
    QTest::newRow("shapes-full") << false << QStringLiteral("Full");
    QTest::newRow("shapes-phone") << false << QStringLiteral("Phone");
#if A2UI_VIEWER_GRAPHS_AVAILABLE
    QTest::newRow("graphs-full") << true << QStringLiteral("Full");
    QTest::newRow("graphs-phone") << true << QStringLiteral("Phone");
#endif
}

void ViewerDataTest::firstExample()
{
    QFETCH(bool, graphs);
    QFETCH(QString, viewport);
    QTemporaryDir directory;
    const auto file = directory.filePath(QStringLiteral("first.png"));
    QStringList arguments{QStringLiteral("--examples"), QStringLiteral(A2UI_SOURCE_DIR "/examples/data"),
        QStringLiteral("--light"), QStringLiteral("--viewport"), viewport,
        QStringLiteral("--size"), QStringLiteral("1280x1200"), QStringLiteral("--screenshot"), file};
    if (graphs) arguments << QStringLiteral("--graphs");
    QProcess child;
    child.setProcessChannelMode(QProcess::MergedChannels);
    child.start(QStringLiteral(A2UI_VIEWER_EXE), arguments);
    QVERIFY(child.waitForFinished(30000));
    const auto output = child.readAll();
    QVERIFY2(child.exitCode() == 0, output.constData());
    QVERIFY2(output.contains("processed=1/1 errors=0 qmlWarnings=0"), output.constData());
    QVERIFY2(output.contains(graphs ? "graphsViews=1" : "graphsViews=0"), output.constData());
    QVERIFY2(output.contains(viewport == QLatin1String("Phone") ? "viewport=390" : "viewport=0"), output.constData());
    const QImage image(file);
    QVERIFY(!image.isNull());
    a2ui::quick::data::ChartGeometry colors;
    for (int series = 0; series < 4; ++series) {
        const auto color = colors.color(series, QColor(QStringLiteral("#f7f9fc")));
        int pixels = 0;
        for (int y = 0; y < image.height(); ++y)
            for (int x = 0; x < image.width(); ++x) {
                const auto pixel = image.pixelColor(x, y);
                if (qAbs(pixel.red() - color.red()) + qAbs(pixel.green() - color.green()) + qAbs(pixel.blue() - color.blue()) < 8) ++pixels;
            }
        QVERIFY2(pixels > 500, qPrintable(QStringLiteral("Slice %1 covers only %2 pixels").arg(series).arg(pixels)));
    }
}
QTEST_GUILESS_MAIN(ViewerDataTest)
