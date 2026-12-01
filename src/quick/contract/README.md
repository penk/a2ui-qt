# Component author contract

Import `QtQuick`, the Qt controls you use (prefer a qualified import), and
`A2UI.Contract` versionless or `1.0`. Contract 1.x is the component-facing API;
protocol negotiation has its own version. Register a replacement through the
host catalog builder. `A2UI.Basic` and its resource URLs are implementation
resources, not an author-facing module to import or subclass.

Every registered component creates an Item root with `required property Node
node`. The adapter owns the root and its facade; never destroy, reparent or
retain them beyond the mount. All access and callbacks run on the GUI thread.
Read `node.props` as resolved plain values, child Nodes/models, and action
availability booleans. Read `node.metadata` independently. `node.componentId`
and `node.type` identify the definition and declared type. No message parsing,
binding evaluation, routing or access decisions belong in a component.

Call `node.write("value", value)` only from user edits; never from model-driven
value changes. Call `node.invokeAction("confirm")` synchronously in the native
gesture handler, without a timer or queued connection. Both contain exceptions
and return false for stale/absent endpoints. Property paths use a simple name
or a slash-separated nested path, for example `/entry/value`; Core resolves the
path. Dispatch may reenter host code and destroy the entire mount. Do not access
items after a dispatch without checking their lifetime. An accepted operation
is distinct from eventual RPC or device-effect completion.

`node.children` and child-list props are read-only models with `node` and
`instanceId` roles. Use `ChildRepeater { model: node.children; delegate:
ChildView { } }`; its node role fills ChildView's required input. IDs identify
stable slots, including distinct template instances; componentId alone may
repeat. Insert/remove/move preserve view identity. Pending/error nodes render
nothing unless the host supplies a fallback. `ChildView.renders` distinguishes
an empty slot; `FlexLayout` excludes empty slots from size, gap and weight.
Use ChildView for nested references too, with `node: root.node.props.child`.

Publish natural size with `implicitWidth`/`implicitHeight`; the dispatcher sets
actual size. Text and fields must adapt to that size. Optional real
`contractMargin` defaults to zero logical pixels; a notify signal updates
container layout. Optional `contractMinimumWidth` defaults to zero; rows wrap
before shrinking a child below this width when space permits. Publish its
notify signal for dynamic text. Do not assume a Basic leaf's 8-pixel margin. Keep model-driven
editor synchronization separate from native edit signals to preserve selection,
cursor and input-method composition. `EditObserver` and `ActivationObserver`
help forward actual input without synthesizing gestures.

The catalog's optional accessibility target names an Item-valued root property,
then a descendant objectName, with the root as fallback. The adapter observes
that property's notify signal and applies explicit/inferred accessibility once
on the selected native control. Components do not consume reserved accessibility
fields. After component completion the adapter overwrites the root objectName
with `a2ui.<surfaceId>.<componentId>` and sets `a2uiComponentId`, `a2uiType`,
`a2uiDataPath`, `a2uiInstanceId` and `a2uiNodeId`. Those introspection values are
not available in Component.onCompleted; objectName can repeat for template
rows, so use instance/node IDs when inspecting individual instances.

Treat agent strings as text: set `Text.PlainText` on labels, placeholders,
tooltips and popup delegates. `PlainControlText` supplies a plain control label.
For Markdown, use only `SafeMarkdown.prepare()` with `Text.MarkdownText`.
`SafeImage` accepts bounded raster sources under engine host policy; it refuses
local file/qrc and unapproved remote sources. `SafeSvg.prepare()` accepts only
bounded SVG path data, never an XML document. The public author helpers are
ChildView, ChildRepeater, FlexLayout, PlainControlText, SafeImage, SafeMarkdown,
SafeSvg, EditObserver, ActivationObserver and Node. `ViewContext.popupArea` and
`contextItem` support popup placement and visual ancestry; factory wiring is
C++ adapter glue. Other helpers are internal. See
[custom catalogs](../../../docs/custom-catalogs.md) for registration, functions,
fallback info, host ownership and local errors, and
[host control](../../../docs/host-control.md) for withdrawal and authorization.
