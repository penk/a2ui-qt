# Host appearance

Choose the appearance in your application. A2UI v1.0 carries no theme.
Basic and Data components follow the host's Qt Quick palette, font and Controls
style. Select the Controls style before loading QML.

Set `palette` and `font` on an ancestor Control, or on `A2uiSurface` itself.
Colors propagate through intervening Items. A surface inherits its font from
the nearest ancestor with a font, or from the application default. Set individual
font attributes on the surface to override them; the rest continue to inherit.
Changes update the surface's components, including popups, dialogs and pickers,
without changing the appearance of ancestors or siblings.

Cards and media players keep their own rounded frame. To change its shape,
replace the component through the catalog.

This example switches between dark and light brand palettes:

```qml
import QtQuick
import QtQuick.Controls
import A2UI

Control {
    id: brand
    property bool dark: true
    LayoutMirroring.enabled: Qt.application.layoutDirection === Qt.RightToLeft
    LayoutMirroring.childrenInherit: true
    font.family: "Sans Serif"
    font.pixelSize: 16
    palette.window: dark ? "#191f2b" : "#ffffff"
    palette.base: dark ? "#141a24" : "#f7f9fc"
    palette.alternateBase: dark ? "#263246" : "#edf1f8"
    palette.text: dark ? "#e7edf7" : "#202d42"
    palette.windowText: palette.text
    palette.button: palette.alternateBase
    palette.buttonText: palette.text
    palette.brightText: palette.text
    palette.dark: dark ? "#1e293b" : "#d9e1ef"
    palette.highlight: dark ? "#9bbcff" : "#315ee7"
    palette.highlightedText: dark ? "#11151d" : "#ffffff"
    palette.placeholderText: dark ? "#94a3bb" : "#586980"
    palette.toolTipBase: palette.window
    palette.toolTipText: palette.text
    palette.mid: dark ? "#546078" : "#8794a8"
    A2uiSurface {
        anchors.fill: parent
        surface: surfaceModel
        font.bold: true
    }
}
```

To choose control shapes and spacing, supply a custom Controls style. Call
`QQuickStyle::setStyle("Brand")` before loading QML and put `Brand/Button.qml`
on the QML import path:

```qml
import QtQuick
import QtQuick.Templates as T

T.Button {
    id: control
    implicitWidth: Math.max(100, implicitContentWidth + 24)
    implicitHeight: implicitContentHeight + 16
    contentItem: Text {
        text: control.text
        textFormat: Text.PlainText
        font: control.font
        color: control.palette.buttonText
        horizontalAlignment: Text.AlignHCenter
        verticalAlignment: Text.AlignVCenter
    }
    background: Rectangle {
        color: control.down ? control.palette.mid : control.palette.button
        radius: 4
    }
}
```

Supply the other controls or choose a fallback style in `qtquickcontrols2.conf`.
Buttons, chips and tabs take their text color from the palette role the style
uses for their state. If that color is too close to the control's background,
they pick another palette color, or darken or lighten it until it reads, so
text stays readable with any palette. Disabled controls keep their normal
color.

See [Qt Quick Controls styles](https://doc.qt.io/qt-6.8/qtquickcontrols-styles.html).
Some native styles don't let you change every palette color; use a style that
does if you need exact brand colors.

The viewer's Appearance selector and `--light` / `--dark` options use two
example palettes. Your application can give each surface its own appearance.
