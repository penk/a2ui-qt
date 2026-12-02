// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0

#include "tst_data_ui.h"
#include "../quick/pipeline.h"
#include <QPalette>
#include <QQmlProperty>
#include <QScopeGuard>
#include <cmath>

using namespace quicktest;

static QPalette viewerPalette(bool dark)
{
    QPalette p = QGuiApplication::palette();
    p.setColor(QPalette::Window, QColor(dark ? "#191f2b" : "#ffffff"));
    p.setColor(QPalette::Base, QColor(dark ? "#141a24" : "#f7f9fc"));
    p.setColor(QPalette::AlternateBase, p.color(QPalette::Base));
    p.setColor(QPalette::Mid, QColor(dark ? "#2b3546" : "#dfe5ee"));
    p.setColor(QPalette::Text, QColor(dark ? "#e7edf7" : "#202d42"));
    p.setColor(QPalette::WindowText, p.color(QPalette::Text));
    p.setColor(QPalette::Button, QColor(dark ? "#263246" : "#edf1f8"));
    p.setColor(QPalette::ButtonText, p.color(QPalette::Text));
    p.setColor(QPalette::BrightText, p.color(QPalette::Text));
    p.setColor(QPalette::Dark, QColor(dark ? "#1e293b" : "#d9e1ef"));
    p.setColor(QPalette::Highlight, QColor(dark ? "#9bbcff" : "#315ee7"));
    p.setColor(QPalette::HighlightedText, QColor(dark ? "#11151d" : "#ffffff"));
    p.setColor(QPalette::PlaceholderText, QColor(dark ? "#94a3bb" : "#586980"));
    p.setColor(QPalette::ToolTipBase, p.color(QPalette::Window));
    p.setColor(QPalette::ToolTipText, p.color(QPalette::Text));
    return p;
}

static QPalette macPalette(bool dark)
{
    QPalette p(QColor(dark ? "#353535" : "#efefef"));
    p.setColor(QPalette::Window, QColor(dark ? "#252525" : "#ececec"));
    p.setColor(QPalette::Base, QColor(dark ? "#191919" : "#ffffff"));
    p.setColor(QPalette::Button, QColor(dark ? "#3a3a3a" : "#f5f5f5"));
    p.setColor(QPalette::Text, QColor(dark ? "#eeeeee" : "#1c1c1c"));
    p.setColor(QPalette::WindowText, p.color(QPalette::Text));
    p.setColor(QPalette::ButtonText, p.color(QPalette::Text));
    p.setColor(QPalette::Dark, QColor(dark ? "#161616" : "#bdbdbd"));
    p.setColor(QPalette::BrightText, p.color(QPalette::Text));
    p.setColor(QPalette::Highlight, QColor(dark ? "#0a84ff" : "#007aff"));
    p.setColor(QPalette::HighlightedText, QColor(QStringLiteral("#ffffff")));
    p.setColor(QPalette::Shadow, QColor(Qt::black));
    return p;
}

static void paletteRows()
{
    QTest::addColumn<QString>("name");
    QTest::addColumn<QPalette>("colors");
    QTest::addColumn<bool>("clearIcon");
    const auto custom = [] {
        auto p = viewerPalette(true);
        p.setColor(QPalette::BrightText, QColor(QStringLiteral("#fff0c2")));
        p.setColor(QPalette::WindowText, QColor(QStringLiteral("#fff0c2")));
        return p;
    }();
    const QList<QPair<QString, QPalette>> palettes{
        {QStringLiteral("qt-default"), QGuiApplication::palette()},
        {QStringLiteral("qt-light"), QPalette(QColor(QStringLiteral("#efefef")))},
        {QStringLiteral("qt-dark"), QPalette(QColor(QStringLiteral("#353535")))},
        {QStringLiteral("viewer-light"), viewerPalette(false)},
        {QStringLiteral("viewer-dark"), viewerPalette(true)},
        {QStringLiteral("mac-light"), macPalette(false)},
        {QStringLiteral("mac-dark"), macPalette(true)},
        {QStringLiteral("custom-foreground"), custom}};
    for (const auto &entry : palettes) for (bool clear : {false, true})
        QTest::newRow(qPrintable(entry.first + (clear ? QStringLiteral("-transparent-icon") : QStringLiteral("-style-icon"))))
            << entry.first << entry.second << clear;
}

static void setPalette(A2uiSurface *surface, const QPalette &colors)
{
    auto *palette = surface->property("palette").value<QObject *>();
    QVERIFY(palette);
    const QList<QPair<QPalette::ColorRole, const char *>> roles{
        {QPalette::Window, "window"}, {QPalette::Base, "base"}, {QPalette::AlternateBase, "alternateBase"},
        {QPalette::Text, "text"}, {QPalette::WindowText, "windowText"}, {QPalette::Button, "button"},
        {QPalette::ButtonText, "buttonText"}, {QPalette::Dark, "dark"}, {QPalette::BrightText, "brightText"},
        {QPalette::Highlight, "highlight"}, {QPalette::HighlightedText, "highlightedText"},
        {QPalette::Shadow, "shadow"}, {QPalette::Mid, "mid"}, {QPalette::PlaceholderText, "placeholderText"},
        {QPalette::ToolTipBase, "toolTipBase"}, {QPalette::ToolTipText, "toolTipText"}};
    for (const auto &role : roles) QVERIFY(palette->setProperty(role.second, colors.color(role.first)));
    settle();
}

static double contrast(const QColor &a, const QColor &b)
{
    const auto luminance = [](const QColor &color) {
        const auto linear = [](double x) { return x <= .04045 ? x / 12.92 : std::pow((x + .055) / 1.055, 2.4); };
        return .2126 * linear(color.redF()) + .7152 * linear(color.greenF()) + .0722 * linear(color.blueF());
    };
    const double al = luminance(a), bl = luminance(b);
    return (qMax(al, bl) + .05) / (qMin(al, bl) + .05);
}

static void checkControl(QObject *control, QObject *text)
{
    QVERIFY(control && text);
    QVERIFY(control->property("enabled").toBool());
    const auto background = QQmlProperty(control, QStringLiteral("background.color")).read().value<QColor>();
    const auto foreground = text->property("color").value<QColor>();
    QVERIFY(background.isValid());
    QVERIFY(foreground.isValid());
    QCOMPARE(foreground.alpha(), 255);
    const double ratio = contrast(foreground, background);
    QVERIFY2(ratio >= 4.5, qPrintable(QStringLiteral("%1 on %2: %3:1")
        .arg(foreground.name(), background.name()).arg(ratio)));
}

static void checkPalette(Pipeline &p, const QPalette &colors, bool clearIcon, bool viewer)
{
    setPalette(p.surface, colors);
    auto *button = p.item(QStringLiteral("button"))->property("control").value<QObject *>();
    auto *label = p.item(QStringLiteral("label"))->property("contentItem").value<QObject *>();
    QVERIFY(button && label);
    QVERIFY(button->property("highlighted").toBool());
    QList<QPair<QObject *, QObject *>> controls{{button, label}};
    QList<QQuickItem *> pending{p.item(QStringLiteral("choice")), p.item(QStringLiteral("tabs"))};
    int chips = 0, tabs = 0;
    while (!pending.isEmpty()) {
        auto *item = pending.takeLast();
        pending += item->childItems();
        if (item->property("optionValue").toString() == QLatin1String("one")) {
            QVERIFY(item->property("checked").toBool());
            QVERIFY(item->property("highlighted").toBool());
            ++chips;
        } else if (item->property("checkable").toBool()
                   && (item->property("text") == QLatin1String("Overview") || item->property("text") == QLatin1String("Details"))) {
            ++tabs;
        } else continue;
        controls << qMakePair<QObject *, QObject *>(item, item->property("contentItem").value<QObject *>());
    }
    QCOMPARE(chips, 1);
    QCOMPARE(tabs, 2);
    for (const auto &entry : controls) if (clearIcon)
        QVERIFY(QQmlProperty(entry.first, QStringLiteral("icon.color")).write(QColor(Qt::transparent)));
    for (int selected : {0, 1, 0}) {
        p.item(QStringLiteral("tabs"))->setProperty("selectedIndex", selected);
        settle();
        for (const auto &entry : controls) {
            for (bool down : {false, true, false}) {
                QVERIFY(entry.first->setProperty("down", down));
                settle();
                checkControl(entry.first, entry.second);
            }
            if (viewer && entry.first->property("text").toString() == (selected == 0 ? QLatin1String("Overview") : QLatin1String("Details")))
                QCOMPARE(QQmlProperty(entry.first, QStringLiteral("background.color")).read().value<QColor>(), colors.color(QPalette::Window));
        }
    }
    const auto image = p.window.grabWindow();
    QVERIFY(!image.isNull());
    const auto directory = qEnvironmentVariable("A2UI_TEST_CAPTURE");
    if (!directory.isEmpty())
        QVERIFY(image.save(QDir(directory).filePath(QString::fromLatin1(QTest::currentTestFunction()) + QLatin1Char('-') + QString::fromLatin1(QTest::currentDataTag()) + QStringLiteral(".png"))));
    QVERIFY(p.errors.isEmpty());
    QVERIFY(p.actions.isEmpty());
}

static void mountControls(Pipeline &p)
{
    p.process(create(components(R"([{"id":"root","component":"Column","children":["button","choice","tabs"]},{"id":"button","component":"Button","variant":"primary","child":"label","action":{"event":{"name":"go"}}},{"id":"label","component":"Text","text":"Run"},{"id":"choice","component":"ChoicePicker","displayStyle":"chips","options":[{"label":"Chosen","value":"one"}],"value":["one"]},{"id":"tabs","component":"Tabs","tabs":[{"title":"Overview","child":"first"},{"title":"Details","child":"second"}]},{"id":"first","component":"Text","text":"First"},{"id":"second","component":"Text","text":"Second"}])")));
    QVERIFY(p.errors.isEmpty());
}

void DataUiTest::systemPaletteContrast_data() { paletteRows(); }
void DataUiTest::nativeForeground_data() { paletteRows(); }

void DataUiTest::systemPaletteContrast()
{
    QFETCH(QString, name);
    QFETCH(QPalette, colors);
    QFETCH(bool, clearIcon);
    Q_UNUSED(name);
    const auto original = QGuiApplication::palette();
    const auto restore = qScopeGuard([&] { QGuiApplication::setPalette(original); settle(); });
    QGuiApplication::setPalette(colors);
    Pipeline p;
    mountControls(p);
    checkPalette(p, colors, clearIcon, false);
}

void DataUiTest::nativeForeground()
{
    QFETCH(QString, name);
    QFETCH(QPalette, colors);
    QFETCH(bool, clearIcon);
    Pipeline p;
    mountControls(p);
    auto *button = p.item(QStringLiteral("button"))->property("control").value<QObject *>();
    checkPalette(p, colors, clearIcon, name.startsWith(QLatin1String("viewer-")));
    checkPalette(p, viewerPalette(name != QLatin1String("viewer-dark")), clearIcon, true);
    checkPalette(p, colors, clearIcon, name.startsWith(QLatin1String("viewer-")));
    QCOMPARE(p.item(QStringLiteral("button"))->property("control").value<QObject *>(), button);
}
