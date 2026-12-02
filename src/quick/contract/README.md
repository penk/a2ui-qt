# Writing a component

A component is a QML file that draws one A2UI component type. It talks to the
rest of a2ui-qt only through `A2UI.Contract`. See
[custom catalogs](../../../docs/custom-catalogs.md) for how to register one and
[host control](../../../docs/host-control.md) for removing agent UI and checking
actions.

## Imports

Import `QtQuick`, the controls you use (a qualified import is safer) and
`A2UI.Contract`, without a version or as `1.0`. The contract has its own version
number, separate from the A2UI protocol version.

Don't import or subclass `A2UI.Basic`. To replace a Basic component, register
your own file for the same type.

## The root item

The root is an `Item` with `required property Node node`. The adapter creates
it, sizes it and destroys it. Don't destroy or reparent it, and don't keep
references to it after the surface goes away. Everything runs on the GUI
thread.

`node.props` holds the component's properties with bindings already resolved:
plain values, child nodes and models, and a boolean per action that tells you
whether it can run. `node.metadata` changes separately from the props.
`node.componentId` and `node.type` name the definition and its type.

Parsing messages, evaluating bindings and deciding access happen elsewhere.
A component only draws and reports user input.

## Writing back and actions

Call `node.write("value", value)` when the user edits something. Don't call it
when the value changed because the agent changed it. A property path is a name
or a nested path such as `/entry/value`.

Call `node.invokeAction("confirm")` inside the handler of the user's click or
key press, without a timer or `Qt.callLater()`. Otherwise it doesn't count as a
user gesture.

Both return false if the node is gone, and neither throws. An action can run
host code that removes the whole surface, so check that your items still exist
before you touch them afterwards. `true` means the action was accepted. A
function call or device effect it starts may still fail later.

## Children

`node.children`, and props that hold a child list, are read-only models with
`node` and `instanceId` roles:

```qml
ChildRepeater {
    model: root.node.children
    delegate: ChildView { }
}
```

For a single child reference, use `ChildView { node: root.node.props.child }`.

`instanceId` stays the same for a slot while the list changes, and every row
of a template gets its own. Several rows can share a `componentId`. Inserting,
removing and moving rows keeps the existing views.

A child that is still loading or failed shows nothing, unless the host set a
fallback. `ChildView.renders` is false for such an empty slot, and `FlexLayout`
leaves empty slots out of size, gaps and weights.

## Size

Set `implicitWidth` and `implicitHeight` to the size the component wants. The
parent sets the real size, and text and fields have to fit it.

Two optional properties help containers lay you out. `contractMargin` is a
`real`, 0 by default, with a notify signal. `contractMinimumWidth` is also 0 by
default; rows wrap before they shrink a child below it. Give it a notify signal
if it depends on text. Don't count on the 8-pixel margin that Basic components
use.

Keep updates from the model apart from the control's edit signals. Mixing them
loses the selection, the cursor position and input method text.
`EditObserver` and `ActivationObserver` forward real user input; neither can
fake a gesture.

## Accessibility

The adapter applies `@accessibility` and the inferred name once, to one control.
By default that is the root. A catalog entry can name a root property that holds
the control, or the `objectName` of a child. The adapter follows the property's
notify signal. Don't read the accessibility fields yourself.

When the component has finished loading, the adapter sets the root's
`objectName` to `a2ui.<surfaceId>.<componentId>` and adds `a2uiComponentId`,
`a2uiType`, `a2uiDataPath`, `a2uiInstanceId` and `a2uiNodeId`. They aren't set
yet in `Component.onCompleted`. Template rows share an `objectName`, so use
`a2uiInstanceId` or `a2uiNodeId` to tell rows apart.

## Text, images and SVG

Text from the agent can contain anything. Use `Text.PlainText` for labels,
placeholders, tooltips and popup delegates. `PlainControlText` replaces a
control's own label with a plain one. For Markdown, pass the text through
`SafeMarkdown.prepare()` and use `Text.MarkdownText`.

`SafeImage` loads raster images within size limits and the host's URL policy.
It refuses `file` and `qrc` URLs and remote URLs the host hasn't allowed.
`SafeSvg.prepare()` takes SVG path data only, not an SVG document.

## Public helpers

`Node`, `ChildView`, `ChildRepeater`, `FlexLayout`, `PlainControlText`,
`SafeImage`, `SafeMarkdown`, `SafeSvg`, `EditObserver` and `ActivationObserver`.
`ViewContext.popupArea` and `ViewContext.contextItem` help place popups. The
rest is internal.
