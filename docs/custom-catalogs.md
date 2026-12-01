# Custom catalogs

A catalog tells the agent which components and functions it can use. You can
register your own QML controls next to the Basic Catalog.

The example in [samples/catalog](../samples/catalog) wraps two controls,
`ClimateSetpoint.qml` and `EnergyTile.qml`. Both are ordinary Qt Quick controls that
could be used in any app.

## Adapter

An adapter maps the control's properties to the ones the agent uses:

```qml
import A2UI.Contract

ClimateSetpoint {
    required property Node node
    value: node.props.setpoint ?? 21.5
    onValueEdited: value => node.write("setpoint", value)
    onConfirmed: node.invokeAction("confirm")
}
```

Write back from signals that only fire for user edits. `onValueChanged` also runs
when the agent changes the value. Call `invokeAction()` directly in the handler of
the user's gesture, without timers or `Qt.callLater()`.

The root has to be an `Item`. Give it an `implicitWidth` and `implicitHeight`.

## Schema

Each component has a JSON Schema for its properties:

```json
{
  "type": "object",
  "properties": {
    "setpoint": {"$ref": "common_types.json#/$defs/DynamicNumber"},
    "label": {"$ref": "common_types.json#/$defs/DynamicString"},
    "confirm": {"$ref": "common_types.json#/$defs/Action"}
  },
  "required": ["setpoint"],
  "additionalProperties": false
}
```

The `Dynamic*` types can be bound to the data model. Plain JSON Schema types work
too. Leave out `$id`, and use local references for your own `$defs`.

## Registration

```cpp
a2ui::quick::A2uiCatalog catalog;
catalog.setCatalogId(QStringLiteral("urn:example:controls:1"));
catalog.addComponent(QStringLiteral("Climate"), schema,
                     QUrl(QStringLiteral("qrc:/controls/ClimateAdapter.qml")));

if (!catalog.install(processor, a2ui::quick::ImplementationRegistry::forEngine(&engine)))
    qWarning() << catalog.lastError();
```

Install catalogs before processing messages. `install()` checks everything first and
changes nothing if it fails. The QML file has to be a local `qrc` or `file` URL.

Agents pick your catalog with `@catalogId`. `samples/cockpit/offline.json` mixes it
with the Basic Catalog on one surface.

`generatedDocument()` returns the catalog in A2UI format. To print the sample's:

```sh
./build/tools/a2ui-viewer/a2ui-viewer --dump-catalog
```

## Functions

```cpp
catalog.addFunction(QStringLiteral("panelTitle"), functionSchema,
    [](const QJsonObject &args, a2ui::FunctionInvocationContext &) -> a2ui::FunctionResult {
        return QJsonValue(QStringLiteral("Front display"));
    });
```

The schema describes `args`, `returnType` and, if needed, `allowedCallers` and
`requiresUserActivation`. Without an implementation the function is one the agent
provides; see [function calls](rpc.md).

## Replacing Basic components

Register your own view for a Basic component with the same schema:

```cpp
auto &registry = a2ui::quick::ImplementationRegistry::forEngine(&engine);
registry.registerComponent(catalogId, {api, url, {}}, true);
```

Existing entries are kept when `A2uiBasicCatalog::createCatalog()` runs, so the order
doesn't matter.

## Accessibility

Names and descriptions are set on the root item. If the editable part is a child,
expose it as a property and name it when registering:

```qml
Item {
    property Item editor: field
    TextField { id: field }
}
```

```cpp
catalog.addComponent(QStringLiteral("Search"), schema, url, QStringLiteral("editor"));
```

## Text

Text from an agent can contain anything. Use `Text.PlainText`, including for
placeholders, tooltips and popup delegates. Controls often create their label
themselves; `PlainControlText` replaces it and keeps the rest of the control:

```qml
Controls.CheckBox {
    id: check
    text: node.props.label ?? ""
    contentItem: PlainControlText { control: check; reserveIndicator: true }
}
```

If you want Markdown, use `SafeMarkdown.prepare()` with `Text.MarkdownText`.

## Fallbacks

Set `A2uiSurface.pendingFallback` and `errorFallback` to show something for missing
or failed components. The component needs an `Item` root with
`required property var info`. `info.error.type` is `unknown-type`, `cyclic`,
`unresolved-reference` or `creation-failed`.

If a surface can't be shown at all, `mountFailed(message)` is emitted.
