# Public API reference

a2ui-qt implements the A2UI v1.0 protocol. The installed CMake targets are
`A2ui::Core`, `A2ui::Quick`, `A2ui::Contract`, `A2ui::Basic` and
`A2ui::Transport`, with optional `A2ui::Data`, `A2ui::DataGraphs`,
`A2ui::A2a`, `A2ui::Mcp` and `A2ui::McpQuick`. Request their corresponding components with
`find_package(A2ui REQUIRED COMPONENTS Quick Transport)`. Includes use paths
such as `<core/processing/messageprocessor.h>`, `<quick/surface/a2uisurface.h>`
and `<transport/transportsession.h>`. Core uses namespace `a2ui`, Quick uses
`a2ui::quick`, the component contract uses `a2ui::quick::contract`, and transport
uses `a2ui::transport`. MCP uses `a2ui::mcp`. QML imports are `A2UI` and
`A2UI.Contract`. `A2UI.Basic` contains the bundled implementations. The optional `A2UI.Mcp`
module contains the fixed McpApp notice; `quick/registry/mcpappnotice.h`
provides `a2ui::quick::mcpAppNoticeUrl()` for registration. C++20 and Qt 6.8 or later are required.

Processors, models, resolvers and their subscriptions belong to one owner
thread. Quick objects belong to the GUI thread. Transport objects, devices and
their processor share one Qt event-loop thread. Calls and direct callbacks can
reenter host code and destroy their owners. Use `QPointer` when keeping a
QObject pointer across callbacks or event turns. A processor owns its surface
group, which owns its surfaces. An engine owns its implementation registry.
A mounted surface owns its resolver and views but not its model or engine.

Core setup, processing, data writes and binding operations can throw
`A2uiError` subclasses. Allocation failures can also escape these APIs.
`processBytes()` reports parse failures as `A2uiParseError` and other input
failures as the corresponding Core error. `processMessages()` and
`processBytes()` report input errors through the outbound listener and throw.
Earlier messages remain applied. `tryProcessBytes()` is `noexcept` and returns
an optional error. The contract's `Node::write()` and `Node::invokeAction()`
are `noexcept` and return `false` on refusal. The nonthrowing catalog builder
operations return `bool` and use `lastError` and `registrationFailed`.
`A2uiSurface` setters are `noexcept`. Local mount failures use `mountFailed`.
Transport methods document nonthrowing behavior through return values and
`diagnostic`, although most lack a C++ `noexcept` specifier. Slots connected
to transport signals must never throw.

## Host walkthrough

### Basic catalog and a QML surface

This follows `examples/hello`. Link the application to `A2ui::Quick`, which
brings the Core, Contract and Basic dependencies. Package `Main.qml` in the
application's `HelloModule` QML module.

```cmake
cmake_minimum_required(VERSION 3.24)
project(Hello LANGUAGES CXX)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
find_package(Qt6 6.8 REQUIRED COMPONENTS Quick)
find_package(A2ui REQUIRED COMPONENTS Quick)
qt_standard_project_setup(REQUIRES 6.8)
qt_add_executable(hello main.cpp)
qt_add_qml_module(hello URI HelloModule
    IMPORT_PATH "${A2UI_QML_DIR}" QML_FILES Main.qml)
target_link_libraries(hello PRIVATE A2ui::Quick)
```

`main.cpp` creates the engine before registering the basic catalog. The
returned catalog supplies the processor's schemas and functions. Registration
also supplies that engine's QML implementations.

```cpp
#include <core/processing/messageprocessor.h>
#include <quick/registry/a2uibasiccatalog.h>
#include <QDebug>
#include <QGuiApplication>
#include <QQmlApplicationEngine>
#include <QVariant>

int main(int argc, char *argv[])
{
    QGuiApplication app(argc, argv);
    QQmlApplicationEngine engine;
    a2ui::MessageProcessor processor({
        a2ui::quick::A2uiBasicCatalog::createCatalog(&engine)
    });
    processor.setOutboundListener([](QJsonObject message) {
        qInfo() << message; // Forward this envelope to the agent.
    });
    const auto error = processor.tryProcessBytes(QByteArray(R"([
      {"version":"1.0","createSurface":{
        "surfaceId":"hello",
        "catalogId":"https://a2ui.org/specification/v1_0/catalogs/basic/catalog.json",
        "components":[
          {"id":"root","component":"Column","children":["title","button"]},
          {"id":"title","component":"Text","text":"## Hello from an agent"},
          {"id":"button","component":"Button","child":"label",
           "action":{"event":{"name":"hello"}}},
          {"id":"label","component":"Text","text":"Say hello back"}
        ]}}
    ])"));
    if (error) {
        qWarning() << error->message;
        return 1;
    }
    engine.setInitialProperties({
        {QStringLiteral("surface"),
         QVariant::fromValue(processor.model().surface(u"hello"))}
    });
    engine.loadFromModule("HelloModule", "Main");
    if (engine.rootObjects().isEmpty())
        return 1;
    return app.exec();
}
```

`Main.qml` uses the host's model without owning it. A native button gesture
dispatches the action through the processor's outbound listener.

```qml
import QtQuick
import A2UI

Window {
    id: window
    required property var surface
    width: 360
    height: 200
    visible: true

    A2uiSurface {
        anchors.fill: parent
        anchors.margins: 20
        surface: window.surface
    }
}
```

For streamed surface creation, observe `SurfaceGroupModel::surfaceAdded` and
select the desired model. Withdraw a view with
`A2uiSurface::setSurface(nullptr)`. Withdrawal releases the mount's
subscriptions and write endpoints while preserving the processor's data.
Authorize effects in the host action, function and URL handlers.

### Custom component and function

Package this host-authored `Tile.qml` at `qrc:/controls/Tile.qml`. Its root
accepts the contract's `Node`. It displays resolved data and dispatches its
action synchronously in the native gesture handler.

```qml
import QtQuick
import QtQuick.Controls as Controls
import A2UI.Contract

Controls.Button {
    id: tile
    required property Node node
    text: node.props.label ?? ""
    contentItem: PlainControlText { control: tile; centered: true }
    onClicked: node.invokeAction("confirm")
}
```

Call this setup function after constructing the engine and processor, before
feeding messages or mounting a view. The builder owns copies of schemas and
callbacks. The combined `install()` checks both registration destinations
before changing either.

```cpp
#include <core/processing/messageprocessor.h>
#include <quick/registry/a2uicatalog.h>
#include <QDebug>
#include <QJsonDocument>

bool installCustomCatalog(a2ui::MessageProcessor &processor, QQmlEngine &engine)
{
    a2ui::quick::A2uiCatalog catalog;
    catalog.setCatalogId(QStringLiteral("urn:example:controls:1"));
    const auto propsSchema = QJsonDocument::fromJson(R"({
      "type":"object",
      "properties":{
        "label":{"$ref":"common_types.json#/$defs/DynamicString"},
        "confirm":{"$ref":"common_types.json#/$defs/Action"}
      },
      "required":["label","confirm"],
      "additionalProperties":false
    })").object();
    if (!catalog.addComponent(QStringLiteral("Tile"), propsSchema,
            QUrl(QStringLiteral("qrc:/controls/Tile.qml")))) {
        qWarning() << catalog.lastError();
        return false;
    }
    const auto functionSchema = QJsonDocument::fromJson(R"({
      "type":"object",
      "properties":{"args":{"type":"object","additionalProperties":false}},
      "required":["args"],
      "returnType":"string"
    })").object();
    if (!catalog.addFunction(QStringLiteral("caption"), functionSchema,
            [](const QJsonObject &, a2ui::FunctionInvocationContext &)
                -> a2ui::FunctionResult {
                return QJsonValue(QStringLiteral("From the host"));
            })) {
        qWarning() << catalog.lastError();
        return false;
    }
    if (!catalog.install(processor,
            a2ui::quick::ImplementationRegistry::forEngine(&engine))) {
        qWarning() << catalog.lastError();
        return false;
    }
    return true;
}
```

The agent can then send this bare envelope to the same processor:

```json
{"version":"1.0","createSurface":{"surfaceId":"tile","catalogId":"urn:example:controls:1","components":[{"id":"root","component":"Tile","label":{"@call":"caption","args":{}},"confirm":{"event":{"name":"confirmed"}}}]}}
```

On a mixed surface, use `@catalogId` to select the custom component's catalog.
Function calls use their own `catalogId` or the surface default. A function's
invocation context is valid until the callback returns. Copy values for
deferred work. Return a shared `StateSource<QJsonValue>` for a live result.

### Transport session

Link to `A2ui::Transport`. This separate headless example uses the Core basic
catalog and the demo JSONL binding over Unix standard input/output. A Quick
host can use the same session with its registered catalogs. Give a session a
processor with no outbound listener. Observe the session's signals for logging.

```cpp
#include <core/processing/messageprocessor.h>
#include <transport/jsonltransport.h>
#include <transport/stdiodevice.h>
#include <transport/transportsession.h>
#include <QCoreApplication>
#include <QDebug>

int main(int argc, char *argv[])
{
    QCoreApplication app(argc, argv);
    a2ui::MessageProcessor processor({a2ui::Catalog::basic()});
    a2ui::transport::StdioDevice device;
    if (!device.start())
        return 1;
    a2ui::transport::JsonlTransport transport(&device, &device);
    a2ui::transport::TransportSession session(processor, transport);
    QObject::connect(&session, &a2ui::transport::TransportSession::diagnostic,
                     &app, [](const QString &message) { qWarning() << message; });
    QObject::connect(&transport, &a2ui::transport::Transport::disconnected,
                     &app, [] { QCoreApplication::quit(); });
    if (!transport.start())
        return 1;
    return app.exec();
}
```

The peer first sends an `a2ui-qt/1` hello, then binding frames containing A2UI
envelopes. `TransportSession` handles negotiation, wrapping and data-model
metadata. See [transport framing](transport.md) for wire details. Destroy the
session before its processor and transport. Send logs to standard error.

## Core

Core links only QtCore. For application hosts, include
`core/processing/messageprocessor.h`, `core/processing/surface.h` and
`core/catalog/catalog.h`. Data, schema and resolution headers support headless
consumers, custom adapters and tests.

### MessageProcessor and options

Header: `core/processing/messageprocessor.h` (typical application).
`MessageProcessor` applies A2UI envelopes and owns the surface group and RPC
handler. It is neither copyable nor movable.

| Member | Description |
| --- | --- |
| `explicit MessageProcessor(QList<Catalog> = {}, ProcessorOptions = {})` | Copies catalogs and configures processing; invalid limits throw `A2uiStateError`. |
| `model()` | Returns the owned `SurfaceGroupModel` by mutable or const reference. |
| `addCatalog(Catalog)` | Adds a catalog for future surfaces; duplicate IDs throw `A2uiCatalogError`, disposal throws `A2uiStateError`. |
| `void processMessages(QJsonValue, ExecutionContext = {})` | Processes one envelope, arrays or a `messages` wrapper synchronously. |
| `void processBytes(QByteArrayView, ExecutionContext = {})` | Borrows complete UTF-8 JSON for synchronous processing. |
| `std::optional<A2uiErrorInfo> tryProcessBytes(QByteArray, ExecutionContext = {}) noexcept` | Owns input and returns `nullopt` on success or the caught failure. |
| `QJsonObject getRendererCapabilities(bool includeInlineCatalogs = false) const` | Advertises catalog IDs under protocol key `1.0`, optionally with documents. |
| `std::optional<QJsonObject> getRendererDataModel(QStringView version = u"1.0") const` | Returns snapshots for surfaces with `sendDataModel`; returns empty for other versions or no selected surfaces. |
| `setOutboundListener(std::function<void(QJsonObject)>)` | Installs one owned callback for outbound A2UI envelopes; replacement cancels old-peer calls. |
| `hasOutboundListener()` | Reports whether that callback is installed. |
| `rpc()` | Borrows the owned `RpcHandler`, with mutable and const overloads. |
| `callAgentFunction(QString surfaceId, QJsonObject call, RpcCompletion completion, CallOptions options = {})` | Returns an owning `RpcHandle` for an outbound call. |
| `cancelAgentCalls()` | Cancels pending calls and revokes queued old-peer messages and cached answers. |
| `dispose() noexcept` | Releases surfaces, pending RPC and outbound callbacks. |
| `diagnostics()` | Returns a `MessageProcessorDiagnostics` snapshot containing `inspectionPathBytes`. |

There are no QObject signals on the processor. Observe the group and surface
objects, or install the outbound listener. Calls run on the owner thread.
Outbound callbacks and RPC completions may run inline, reenter processing or
destroy the processor. A batch can apply earlier messages before a later
failure. Catalog additions leave existing surfaces' catalog sets unchanged.

`ProcessorOptions`, `ProcessorLimits` and `ExecutionContext` are value types.

| Member | Description and default |
| --- | --- |
| `ProcessorOptions::validationConfig` | `std::optional<ValidationConfig>` initialized to `ValidationConfig{}`. |
| `ProcessorOptions::limits` | A `ProcessorLimits` value. |
| `ProcessorOptions::host` | A `HostFunctions` value. |
| `ProcessorOptions::rpcScheduler` | An optional injected `RpcScheduler`. |
| `ProcessorOptions::defaultRpcTimeout` | `std::chrono::milliseconds`, initialized to `std::chrono::seconds(30)`. |
| `ProcessorLimits::maxSurfaces` | `32`. |
| `ProcessorLimits::maxDataModelBytes` | `limits::SurfaceDataBytes`, 16 MiB. |
| `ProcessorLimits::maxEvaluatedTextBytes` | `limits::SurfaceTextBytes`, 16 MiB. |
| `ProcessorLimits::maxBytes` | `4 * 1024 * 1024`. |
| `ProcessorLimits::maxMessages` | `1000`. |
| `ProcessorLimits::maxComponents` | `10000`. |
| `ProcessorLimits::maxNodes` | `200000`. |
| `ExecutionContext::validationConfig` | Empty optional; a present value overrides validation for that call. |

An empty `ProcessorOptions::validationConfig` skips catalog schema,
composition and topology validation. Routing and input safety limits still
apply. The parser drops v1.0 `theme` in this mode or when all four relaxation
flags are enabled. `ValidationConfig` is declared in `surface.h`.

| Member | Description and default |
| --- | --- |
| `allowOrphanComponents` | Allows unreachable definitions; `false`. |
| `allowDanglingReferences` | Allows missing referenced definitions; `false`. |
| `allowMissingRoot` | Allows the root to be absent. Without a root, components are not checked for reachability; cycles, depth and dangling references still are. `false`. |
| `allowUnknownElements` | Relaxes unknown component/function checks; `false`. |
| `allowedMessages` | Optional `QStringList` limiting allowed message kinds; empty optional. |

The same header exposes parsing helpers. `parseAll(QJsonValue)`
returns `QList<AgentToRendererMessage>`. This variant contains
`CreateSurfaceMessage`, `UpdateComponentsMessage`, `UpdateDataModelMessage`,
`DeleteSurfaceMessage`, `CallRendererFunctionMessage` and
`AgentFunctionResponseMessage`. Each has an explicit `QJsonObject` constructor
and `QJsonObject json() const`. Use the processor to apply wire input.

| Type or function | Important members |
| --- | --- |
| `CreateSurfaceMessage` | `surfaceId`, optional `catalogId`, `sendDataModel = false`, optional `components`, `dataModel`, `metadata` initialized to Undefined. |
| `UpdateComponentsMessage` | `surfaceId` and `components`. |
| `UpdateDataModelMessage` | `surfaceId`, optional `path` and `value`. |
| `DeleteSurfaceMessage` | `surfaceId`. |
| `CallRendererFunctionMessage` | Optional `surfaceId`, `functionCallId`, `name`, `catalogId` and `args`. |
| `AgentFunctionResponseMessage` | `functionCallId`, optional `value` and optional `error`. |
| `serializeError(const A2uiErrorInfo &)` | Produces a renderer error envelope. |
| `validateOutbound(QJsonObject)` | Checks a renderer envelope; invalid output throws `A2uiStateError`. |

### SurfaceModel and SurfaceGroupModel

Header: `core/processing/surface.h` (for observing surfaces or changing stores
directly). `SurfaceModel` holds a surface's catalog set, data and component
definitions. `SurfaceGroupModel` owns surfaces as `std::unique_ptr<SurfaceModel>`.

| SurfaceModel member | Description |
| --- | --- |
| `id()`, `sendDataModel()`, `isDisposed()` | Read identity, synchronization choice and disposal state. |
| `dataModel()`, `componentsModel()` | Borrow owned stores through mutable or const references. |
| `resolveCatalog(std::optional<QString> = {}) const` | Resolves an explicit catalog or the surface default. Throws `A2uiCatalogError` if there is none, or `A2uiStateError` after disposal. |
| `availableCatalogs()`, `defaultCatalogId()` | Return the catalog map and optional default ID. |
| `metadata()`, `metadataSource()` | Read metadata or borrow its read/subscribe state source. |
| `setMetadata(QVariant)`, `setExtension(QString, QJsonValue)`, `removeExtension(QStringView)` | Update validated metadata. |
| `actions()`, `errors()`, `warnings()` | Borrow subscribe-only event sources. |
| `report(A2uiErrorInfo)` | Reports an error through the surface. |
| `dispatchAction(QJsonObject, QString sourceComponentId, ActionDispatchOptions = {}, QString scope = QStringLiteral("/"), std::optional<qsizetype> index = {}, ActivationIntent intent = ActivationIntent::Passive)` | Dispatches in a data scope with explicit trusted activation intent; returns `false` when refused, `true` once accepted. |
| `resolvedComponents(bool coerceProperties = true)` | Returns headless resolved component snapshots. |
| `subscriptionStats()` | Returns the surface's subscription accounting. |
| `hostFunctions()` | Borrows mutable host callbacks and settings. |
| `diagnostics()` | Returns `SurfaceModelDiagnostics`: `evaluatedTextBytes`, `peakEvaluatedTextBytes`, `retainedActionBytes`. |
| `dispose() noexcept` | Releases payloads and revokes writes, actions and subscriptions. |
| `aboutToDispose()`, `disposed()` | Lifecycle signals surrounding teardown. |

Direct construction accepts an ID, a map of shared const catalogs, an optional
default catalog (`{}`), `sendDataModel` (`false`), `HostFunctions` (`{}`), and
data and text limits (`limits::SurfaceDataBytes`, `limits::SurfaceTextBytes`).
Obtain application models from the processor. Metadata setters can
throw `A2uiValidationError`. `dispatchAction()` returns `false` after disposal
and for invalid actions, metadata or scope, which are reported as surface
errors. Host callbacks can reenter and destroy the surface.

Disposal releases storage synchronously. Until deferred deletion runs, you can
use the pointer to read the surface's ID, disposal state and empty stores.
Check that the surface still exists before using it in a later event turn.
Views can mount the same live model independently.

| SurfaceGroupModel member | Description |
| --- | --- |
| `surface(QStringView)` | Returns a nullable borrowed pointer, with mutable and const overloads. |
| `surfaceIds()` | Returns current IDs. |
| `addSurface(std::unique_ptr<SurfaceModel>)` | Transfers ownership; refuses duplicates or a disposed group. |
| `deleteSurface(QStringView)` | Disposes and removes the selected surface. |
| `dispose() noexcept` | Tears down the group. |
| `surfaceAdded(SurfaceModel *)` | Announces an added surface. |
| `surfaceAboutToBeRemoved(QString)` | Announces impending removal by ID. |
| `surfaceRemoved(QString)` | Announces completed removal by ID. |

The group and surfaces use the owner thread. After removal, a surface pointer
no longer refers to a live surface. Signal handlers may reenter or destroy owners.

`ComponentModel` is a value snapshot with `id`, `type`, shared const `catalog`,
`properties`, `metadata`, equality and `json()`. `ComponentChange` carries
`kind` (`Created`, `Updated`, `Removed`, `Metadata`) and `id`.
`ComponentReference` carries `id`, `path` and `collection = false`.
`SurfaceComponentsModel` stores component definitions in a flat map.

| SurfaceComponentsModel member | Description |
| --- | --- |
| `get(QStringView)`, `snapshot()`, `size()` | Return an optional component, a copied map, or the component count. |
| `validateComponentsUpdate(const QList<ComponentModel> &, const ValidationConfig &) const` | Checks a prospective update before mutation. |
| `validateTopology(const ValidationConfig &) const` | Checks graph constraints. |
| `validateReferences(const ValidationConfig &) const` | Returns reference issues. |
| `addComponent(ComponentModel)`, `replaceComponents(const QList<ComponentModel> &)`, `removeComponent(QStringView)` | Mutate definitions; callers are responsible for validation. |
| `setMetadata(QString, QVariant)`, `setExtension(QString, QString, QJsonValue)`, `removeExtension(QStringView, QStringView)` | Mutate a component's metadata. |
| `changes()` | Borrows an `EventSource<ComponentChange>`. |
| `references(const ComponentModel &)` | Returns schema-derived child references. |
| `dispose() noexcept` | Releases definitions and listeners. |

`addComponent()` rejects a live duplicate with `A2uiStateError`. Validation
can throw `A2uiValidationError`, `A2uiIntegrityError` or
`A2uiRecursionError`. These stores use callback subscriptions.

`HostFunctions` contains `locale = QStringLiteral("en-US")`, `baseUrl`,
`openUrl` (`std::function<void(const QUrl &)>`) and `timestamp`
(`std::function<QString()>`). URL opening is disabled with an empty callback.
`ActionDispatchOptions` owns `metadata` and a
`std::function<void(QJsonValue)> completion`. Its explicit constructor takes
`QVariant m` and optional `done = {}`. Completion runs on the owner thread and
can reenter. `ActivationIntent` is `Passive` or `UserGesture`. Only the latter
tells Core that the action comes from a trusted user gesture.

### Catalog and functions

Header: `core/catalog/catalog.h` (for catalog setup, schema plans and coercion
helpers). `CatalogApi` stores immutable schema data.
`Catalog` adds executable function callbacks and default validation messages.
They are value types with owned copies and shared immutable schema data.
Their declared copy operations also handle rvalues, leaving the source usable.

| CatalogApi member | Description |
| --- | --- |
| `static CatalogApi fromJson(QJsonObject, std::optional<QString> protocolVersion = std::nullopt)` | Parses a catalog; an omitted authored version requires an explicit supplied version. |
| `id()`, `protocolVersion()`, `metadata()` | Return catalog identity, version and metadata. |
| `components()`, `functions()` | Borrow const maps of `ComponentApi` and `FunctionApi`. |
| `document()`, `resolvedDocument()` | Return authored and localized-reference documents. |
| `registry()` | Borrows the schema registry. |
| `matches(Schema, QJsonValue) const` | Tests a value against a schema with format assertions enabled. |

`fromJson()` throws `A2uiCatalogError` for invalid catalog or schema input.
Invalid component metadata can also throw `A2uiValidationError`.
Concurrent const access to published `CatalogApi` values, including
`matches()`, is supported. Catalog function implementations must supply their
own synchronization when a `Catalog` is shared across threads. Processors
remain owner-thread objects.

| Catalog member | Description |
| --- | --- |
| `explicit Catalog(CatalogApi, QMap<QString, FunctionImplementation> = {}, QMap<QString, QString> defaultValidationMessages = {})` | Associates owned callback copies and validation messages with an API. |
| `api()` | Borrows the const `CatalogApi`. |
| `implementation(QStringView) const` | Returns a nullable pointer to a stored callback. |
| `defaultValidationMessage(QStringView name) const` | Returns a function's presentation fallback message. |
| `static Catalog basic(QString id = {})` | Returns basic schemas and functions; empty ID uses the bundled ID. |

`ComponentApi` contains `name`, `schema`, `metadata`, optional
`allowedParents`/`allowedChildren`, `properties` plans and `checkable = false`.
`FunctionApi` contains `name`, `returnType`, `schema`, `argsSchema`,
`arguments`, `allowedCallers = AllowedCallers::RendererOnly` and
`requiresUserActivation = false`. `AllowedCallers` also has `AgentOnly` and
`RendererOrAgent`.

`PropertyPlan` describes recursive binding traversal through `kind`, `schema`,
`properties`, `items`, `additionalProperties`, `alternatives` and
`canonicalTypeRef`. `dynamicUnion` defaults to `false`. It is `true` for a union of different
dynamic types, such as a string or a number. Such a value is not coerced; it
must match one of the branches once resolved.
`kind` defaults to `PropertyKind::Literal`. Other kinds
are `DynamicString`, `DynamicNumber`, `DynamicBoolean`, `DynamicStringList`,
`DynamicValue`, `Action`, `ComponentId`, `ChildList` and `CheckRules`.

`FunctionImplementation` is
`std::function<FunctionResult(const QJsonObject &, FunctionInvocationContext &)>`.
`FunctionResult` is
`std::variant<QJsonValue, std::shared_ptr<StateSource<QJsonValue>>,
std::shared_ptr<DeferredFunctionResult>>`.
Callbacks execute synchronously on the invoking owner thread. Evaluation
catches host exceptions and reports execution errors. The context is valid
only during the callback. Do not retain its address or a method bound to it.

`FunctionInvocationContext` is declared in `core/datamodel/datacontext.h`.
It cannot be copied or moved.

| Member | Description |
| --- | --- |
| `data` | A copyable `DataContext` whose retained copy keeps weak model access. |
| `origin` | Copyable `InvocationOrigin` identifying the calling surface without keeping it alive. |
| `evaluation` | `EvaluationOptions` for this invocation. |
| `resolvedCatalogId` | An owned optional catalog ID snapshot. |
| `read(QStringView path) const` | Reads an owned JSON snapshot and records actual dependencies. |
| `interpolate(QJsonValue value) const`, `formatString(QJsonValue value) const` | Evaluate a string template synchronously. |
| `openUrl(QStringView)` | Invokes the host with an allowed HTTP(S) URL under action/user activation. |
| `localeName() const` | Returns an owned locale snapshot. |

Reads and interpolation can throw `A2uiError` and reenter host code.
`openUrl()` throws `A2uiExpressionError` for an invalid URL, missing activation
or disabled handler. Host handler exceptions propagate to the evaluator.

`core/catalog/deferredfunctionresult.h` provides a one-time result for
asynchronous functions. Return a fresh `std::shared_ptr<DeferredFunctionResult>`
and complete it on the invoking thread. Bindings show null while pending;
actions wait for the outcome. Releasing a binding or disposing its
surface cancels pending work. Later action invocations execute again.

| Member | Description |
| --- | --- |
| `DeferredFunctionResult(std::function<void()> onCancel = {})` | Creates a pending result with an optional cancellation callback. |
| `outcome() const` | Returns `DeferredFunctionOutcome { status, value, error }`; status is Pending, Value, Error or Cancelled. |
| `resolve(QJsonValue)`, `reject(QString safeMessage)`, `cancel()` | Settle once; return false after settlement. |
| `cancellationHandle() const` | Returns a weak, copyable cancellation callback. |
| `subscribe(callback, overflow = {}) const` | Returns `StateSubscription<DeferredFunctionOutcome>` and immediately reports the current outcome. |

`InvocationOrigin`, in `core/datamodel/datacontext.h`, exposes `surfaceId()`,
`active()` and `sameSurface(const InvocationOrigin &)`. Copy `context.origin`
for later work and check it before applying results. Reusing an ID for a new
surface does not make an old origin active. Never retain the invocation
context itself.

`PayloadValidator` owns a catalog copy. Validation never invokes its callbacks.

| Member | Description |
| --- | --- |
| `explicit PayloadValidator(Catalog)` | Creates an owner-thread validator, including from a temporary catalog. |
| `validateComponent(QJsonObject, bool allowUnknown = false) const` | Validates one component in this catalog. |
| `normalizeComponent(QJsonObject, bool routedByBareCatalogId = false) const` | Normalizes root envelope aliases while preserving declared properties. |
| `validateFunction(QStringView, QJsonObject, bool allowUnknown = false) const` | Returns validated/coerced arguments with defaults. |
| `coerce(const PropertyPlan &, QJsonValue) const` | Applies a schema plan's coercion. |

Invalid payloads throw `A2uiValidationError`. The free functions
`validateMetadata(QJsonValue)` and `validateCommonType(QStringView definition,
QJsonValue)` validate shared shapes. `dynamicString(QJsonValue)`,
`dynamicBoolean(QJsonValue)` and `dynamicNumber(QJsonValue)` perform common
coercions. `validationFailure(QString message, QString path = {}, QString code
= QStringLiteral("VALIDATION_FAILED"), QList<SchemaIssue> details = {})`
throws a validation error carrying diagnostics.

### Schema validation

Header: `core/validation/schema.h` (for catalog tooling, adapters and tests).
`Schema` is `QJsonValue`. `CompiledSchema` holds a shared const program.
The compiler accepts a fixed set of keywords in its draft 2020-12 profile.
Unsupported keywords and unresolved references cause compilation to fail.
The resolver uses registered documents without fetching external resources.

| Class/member | Description |
| --- | --- |
| `SchemaRegistry::add(QUrl retrievalUri, Schema schema)` | Registers a document for reference resolution. |
| `SchemaRegistry::resolve(QUrl absoluteRef) const` | Resolves a registered reference. |
| `SchemaRegistry::bundled()` | Returns the bundled registry. |
| `SchemaRegistry::bundledBytes(QStringView name)` | Returns bundled schema/catalog bytes. |
| `explicit SchemaValidator(SchemaLimits limits = {})` | Creates a value-interface validator. |
| `SchemaValidator::compile(Schema, const SchemaRegistry &) const` | Returns a `CompiledSchema`; schema failures throw `A2uiCatalogError`. |
| `SchemaValidator::validate(const CompiledSchema &, QJsonValue, bool assertFormats = false) const` | Returns `QList<SchemaIssue>`. |
| `SchemaValidator::isValid(const CompiledSchema &, QJsonValue, bool assertFormats = false, quint64 *visits = nullptr) const` | Returns a verdict and optionally a work count. |

`format` is only checked when `assertFormats` is `true`. Then `date`, `time`,
`date-time`, `uri` and `regex` are checked, and any other format on a string
throws `A2uiValidationError`. Dates and times follow RFC 3339, with fractional
seconds, offsets and leap seconds at 23:59 UTC. Years have four digits, `0000`
included. A URI needs an ASCII scheme and no whitespace, as in upstream's
Python validator, not the full RFC 3986 syntax. Catalog and payload validation
turn the checks on; `validate()` and `isValid()` leave them off by default.

`SchemaValidator` has a virtual destructor and virtual `compile()` and
`validate()`. Invalid limits or an empty compiled program throw
`A2uiValidationError`. Resource-limit violations can throw Core errors rather
than returning a mismatch. Change the registry during setup, then publish the
completed values for validation. Invalid or conflicting registry documents
and unresolved references throw `A2uiCatalogError`. Unknown bundled schema
names also throw `A2uiCatalogError`.

| SchemaLimits member | Default |
| --- | --- |
| `instanceDepth` | `50` |
| `schemaDepth` | `100` |
| `maxNodes` | `200000` |
| `maxBytes` | `4 * 1024 * 1024` |
| `work` | `200000` |
| `maxIssues` | `64` |

### Data model and expressions

Headers: `core/datamodel/jsonpointer.h`, `core/datamodel/datamodel.h` and
`core/datamodel/datacontext.h` (for headless applications).
These interfaces have no QObject signals.

`JsonPointer` stores decoded path segments. A2UI normalization collapses
repeated and trailing slashes. Empty object keys are inaccessible. Escapes in
nonempty segments use RFC 6901.

| Member | Description |
| --- | --- |
| `static JsonPointer parse(QStringView)` | Parses and validates a path. |
| `static JsonPointer resolve(QStringView, const JsonPointer &scope)` | Resolves absolute or relative text; empty text and `.` retain the scope. |
| `toString()`, `segments()` | Return encoded text or copied decoded segments. |
| `parent()`, `child(QStringView decodedSegment)` | Return related pointers. |
| `isAncestorOf(const JsonPointer &) const` | Tests prefix ancestry, including equality. |

Pointers support equality and hashing. Malformed escapes, forbidden segments,
oversized pointers and empty `child()` segments throw `A2uiDataError`.

`DataModel` owns mutable JSON and callback subscriptions. It cannot be copied.

| Member | Description |
| --- | --- |
| `explicit DataModel(QJsonValue initial = QJsonObject{}, ReactiveScheduler scheduler = ReactiveScheduler(), DataModelLimits limits = {})` | Creates a model with a shared scheduler handle and limits. |
| `get(const JsonPointer &) const` | Returns a JSON value; absent data is Undefined. |
| `set(const JsonPointer &, QJsonValue)` | Applies an atomic path write. |
| `remove(const JsonPointer &path)` | Writes Undefined to remove the path. |
| `subscribe(const JsonPointer &, std::function<void(QJsonValue)>)` | Returns an owning `StateSubscription<QJsonValue>` with an initial synchronous callback. |
| `batch()` | Returns a `ReactiveBatch` to coalesce notification work. |
| `jsonSnapshot()` | Returns the current JSON snapshot. |
| `subscriptionStats()`, `diagnostics()` | Return subscription and accounting snapshots. |
| `changes()` | Borrows an `EventSource<JsonPointer>` for changed paths. |
| `retainExternal(QJsonValue)` | Returns an owning accounting lease for retained external data. |
| `dispose(bool clearStorage = false) noexcept` | Tombstones listeners; optionally releases storage and refuses writes. |

Floating-point constructor and `set()` overloads use `jsonNumber()` to reject
nonfinite values. Invalid traversal, depth, padding or storage limits throw
`A2uiDataError`. Expired access, released-storage writes and new subscriptions
after disposal throw `A2uiStateError`. Callbacks may reenter or destroy owners.
Disposal with `clearStorage = false` leaves direct get/set usable. After
destruction, surviving subscription snapshots return Undefined.

| Supporting type/member | Description and default |
| --- | --- |
| `DataModelLimits::maxDepth` | `256`. |
| `DataModelLimits::maxPadding` | `limits::ArrayPadding`, `100000`. |
| `DataModelLimits::maxBytes` | `limits::SurfaceDataBytes`, 16 MiB. |
| `DataModelDiagnostics` | `accountedBytes`, `lastAccountingVisits`, `sparseBookkeepingBytes`, `sparseHoleCount`, `retainedExternalBytes`, all initially zero. |

`DataContext` is a copyable handle for scoped model access. Its constructors
take `DataModel &`, optional `JsonPointer scope = {}` and optional template index
(`{}`), or `DataModel &`, `JsonPointer scope`, `SurfaceModel &` and optional
template index (`{}`). A retained context keeps neither model nor surface alive.
Its `set() const` changes the referenced model while preserving the context's scope.

| Member | Description |
| --- | --- |
| `path()`, `resolvePath(QStringView text) const` | Read the scope or resolve a pointer within it. |
| `nested(QStringView, std::optional<qsizetype> index = {}) const` | Creates a nested weak context. |
| `templateIndex()` | Returns the optional collection index. |
| `invocationOrigin() const` | Returns the weak calling-surface identity. |
| `get(QStringView) const`, `set(QStringView, QJsonValue) const` | Access scoped data; floating-point `set()` also checks finite numbers. |
| `resolveDynamicValue(QJsonValue, EvaluationOptions = {}) const` | Returns an `Evaluation` snapshot. |
| `subscribeDynamicValue(QJsonValue, EvaluationOptions, std::function<void(const Evaluation &)>) const` | Returns an owning reactive evaluation subscription. |
| `subscribe(QStringView, std::function<void(QJsonValue)>) const` | Returns an owning scoped data subscription. |
| `evaluateChecks(QJsonArray, EvaluationOptions = {EvaluationUse::Check}) const` | Returns normalized check properties. |
| `resolveFunctionCatalog(std::optional<QString>) const` | Resolves the execution catalog. |
| `canRoute(QJsonValue) const` | Tests whether evaluation may require agent routing. |

Subscription setup can throw `A2uiError`. Callbacks may run during setup.
Dynamic evaluation represents pending and failed results in `Evaluation` as
well as reporting through surface errors. Data/context lifetime failures can
throw `A2uiStateError`. Catalog resolution can throw `A2uiCatalogError`.
Use the evaluation result's state when consuming asynchronous values.

Headers `core/expressions/evaluation.h` and `core/expressions/expression.h`
provide expression and adapter interfaces.

| Type/member | Description |
| --- | --- |
| `EvaluationOptions` | Defaults to `EvaluationUse::OneShot`, `Caller::Renderer`, `userActivated = false`, `EvaluationCoercion::None`; also holds `memory`, `errorContext`, `remoteSnapshot = false`. Optional `valuePlan` and `valueCatalog` validate a present, settled value before coercion; the resolver uses them for dynamic leaf unions. |
| `EvaluationUse` | `Binding`, `Check`, `Action`, `OneShot`, `TemplatePart`, `AgentCall`. |
| `Caller` | `Renderer` or `Agent`. |
| `EvaluationCoercion` | `None`, `String`, `Number`, `Boolean`, `StringList`. |
| `Evaluation` | Contains `value` (initially Undefined), dependencies, pending/cancelled flags and optional failure, with stream and retained-evaluation state. |
| `DependencySet` | Holds `paths` and `functionStreams`; `merge()` combines sets. |
| `ValidationResult` | `valid = true`, optional `code`/`message`, `severity = QStringLiteral("error")`, `extra`; `json()` serializes it. |
| `AgentCallStatus` | `Pending`, `Answered`, `Failed`, `Cancelled`. |
| `parseExpressionTemplate(QStringView)` | Returns an `ExpressionTemplate`; malformed templates throw `A2uiExpressionError`. |
| `LiteralExpr`, `PathExpr`, `Expr`, `CallExpr`, `ExpressionTemplate` | Represent literal/path/call AST nodes and template parts. |
| `DependencyReader::read(QStringView path)` | Reads through a context and records a path dependency. |
| `DependencyReader::functionStream(QString identity)` | Records a stream dependency. |

### Reactive primitives, errors and activation

Headers: `core/common/reactive.h`, `core/common/errors.h`,
`core/common/limits.h`, `core/common/activation.h`.
`errors.h` is useful to any C++ caller.

| Class/member | Description |
| --- | --- |
| `Subscription` | Move-only RAII listener token; destruction or `reset() noexcept` unsubscribes. |
| `Subscription::active() const noexcept`, `functionLeaseCount() const noexcept` | Inspect the live token and its function leases. |
| `StateSubscription<T>` | Owns `handle` and a `snapshot` callable; `value()` reads the snapshot. |
| `SubscriptionStats` | Counts `dataPaths`, `definitions`, `structure`, `functions`, `nodeProps`, `nodeMetadata`, `surfaceEvents`, `quickBridges`; `total()` sums them. |
| `ReactiveScheduler(qsizetype maxWaves = limits::DrainWaves)` | Copyable handle sharing one owner-thread transaction queue; invalid wave limits throw `A2uiStateError`. |
| `ReactiveScheduler::setErrorHandler()` | Installs the callback-failure handler. |
| `ReactiveScheduler::invoke()`, `report()`, `drain()` | Contain callback exceptions; these functions are `noexcept`. |
| `ReactiveScheduler::begin()`, `end() noexcept` | Bound a transaction. |
| `ReactiveScheduler::enqueue()`, `enqueuePrepared()` | Schedule keyed work and optional overflow handling. |
| `ReactiveBatch` | Noncopyable scope that begins a scheduler transaction and ends it in its `noexcept` destructor. |
| `explicit EventSource(ReactiveScheduler scheduler = ReactiveScheduler())` | Constructs an owner-thread event source. |
| `EventSource<T>::subscribe(std::function<void(const T &)> callback) const` | Returns an owning token without replay. |
| `EventSource<T>::publish(T value, std::function<bool()> current = {})` | Publishes to active listeners. |
| `EventSource<T>::dispose() noexcept` | Revokes listeners. |
| `explicit StateSource(T value = {}, ReactiveScheduler scheduler = ReactiveScheduler())` | Constructs an owner-thread state source with an initial value. |
| `StateSource<T>::value() const` | Reads current state. |
| `StateSource<T>::subscribe(std::function<void(const T &)>, std::function<void()> overflow = {}) const` | Replays synchronously and returns an owning `StateSubscription<T>`. |
| `StateSource<T>::set(T value)` | Publishes a changed value. |
| `StateSource<T>::dispose(bool clearValue = false) noexcept` | Revokes listeners and optionally clears state. |
| `EventSource<T>::subscriberCount()`, `StateSource<T>::subscriberCount()` | Count listeners. |

Sources and tokens use the source's owner thread. Keep returned tokens alive
to keep listening. Subscription after source disposal throws
`A2uiStateError`. Delivery may reenter and destroy owners. The scheduler
catches callback exceptions. Scheduler jobs must capture weak references to
their owners' state. Read `StateSubscription<T>::value()` only on a returned
subscription with a snapshot callable. An empty default-constructed subscription throws
`std::bad_function_call` when read.

`A2uiError` derives from `std::exception`. `what() const noexcept` returns its
diagnostic text and `info() const noexcept` returns a reference to its
`A2uiErrorInfo`. `A2uiErrorInfo` contains `category`, `code`, `message`, optional
`surfaceId`, `functionCallId`, `path`, and a list of `SchemaIssue`. Each `SchemaIssue`
contains `instancePath`, `schemaPath`, `keyword` and `message`.

| Exception | Default category / code |
| --- | --- |
| `A2uiError` | `Error` / `EXECUTION_ERROR` |
| `A2uiValidationError` | `ValidationError` / `VALIDATION_FAILED` |
| `A2uiIntegrityError` | `IntegrityError` / `INTEGRITY_ERROR` |
| `A2uiRecursionError` | `RecursionError` / `RECURSION_LIMIT_EXCEEDED` |
| `A2uiCatalogError` | `CatalogError` / `CATALOG_ERROR` |
| `A2uiDataError` | `DataError` / `DATA_ERROR` |
| `A2uiStateError` | `StateError` / `STATE_ERROR` |
| `A2uiParseError` | `ParseError` / `PARSE_ERROR` |
| `A2uiExpressionError` | `ExpressionError` / `EXPRESSION_ERROR` |
| `A2uiRpcError` | `RpcError` / `EXECUTION_ERROR` |

`A2uiIntegrityError` and `A2uiRecursionError` derive from
`A2uiValidationError`. The other listed specialized errors derive from
`A2uiError`. `jsonNumber(double value)` throws `A2uiDataError` for NaN or
infinity before Qt can convert it to JSON null.

`UserActivationScope(bool activated)` records whether the host marks the
current synchronous call as a trusted gesture. `active()` reads this state,
and destruction restores the previous state. It is noncopyable and must remain
on the invoking stack and thread. Use `ActivationIntent::UserGesture` at
trusted Core action entry points.

`a2ui::limits` supplies resource constants used by the option defaults and
runtime guards, including `MountedNodes = 20000`, `Listeners = 100000`,
`DrainWaves = 100`, `GraphDepth = 50`, `ExpressionDepth = 100` and
`EvaluationVisits = 200000`. The same header declares byte-accounting
constants and RPC cache limits for implementation resource budgets.

### Node API

Header: `core/resolution/node.h` (for adapters and headless tests).
The installed convenience headers `componentnode.h`, `childlistmodel.h`,
`noderesolver.h`, `nodeaction.h`, `resolvedbinding.h`, `writablebinding.h` and
`genericbinder.h` in `core/resolution/` include this declaration header.

`NodeResolver` maintains a live tree for one surface without owning it. It owns
the nodes and responds to data and definition changes. All methods, signals
and cleanup callbacks use the owner thread.

| NodeResolver member | Description |
| --- | --- |
| `explicit NodeResolver(SurfaceModel &, QObject *parent = nullptr)` | Starts eager resolution for a live surface. |
| `NodeResolver(SurfaceModel &, ChildResolution, QObject *parent = nullptr)` | Selects `ChildResolution::Eager` or `ChildResolution::OnDemand` for structural child lists. |
| `rootNode()` | Returns a borrowed current root. |
| `rootNodeChanged()` | Signals root replacement. |
| `subscriptionStats()`, `diagnostics()` | Return accounting and `NodeResolverDiagnostics`. |
| `trackConnection(QMetaObject::Connection)` | Returns an owning lease for an adapter/root signal connection. |
| `dispose() noexcept` | Tears down all nodes and subscriptions. |

`NodeResolverDiagnostics` contains `mountedNodeCount`,
`lastResolvedNodeCount` and `propsEmissionCount`, initially zero. Nodes can
be replaced while their slot's `instanceId` stays stable. Use node pointers
only while their resolver or mount keeps them alive.

| ComponentNode member | Description |
| --- | --- |
| `instanceId()`, `id()`, `componentId()` | Read stable slot identity, node-object identity and wire definition identity. |
| `type()`, `catalogId()`, `dataPath()` | Read resolved dispatch identity and data scope. |
| `state()`, `isPlaceholder()`, `disposed()` | Inspect `Resolved`, `Pending`, `UnknownType`, `Cyclic` and disposal state. |
| `impl()` | Returns the resolved catalog entry in a QVariant. |
| `props()`, `metadata()` | Return separate snapshots of properties and envelope metadata; `props()` expands child lists into node-pointer lists. |
| `propsWithChildModels() const` | Returns resolved properties with structural child lists represented by their live `ChildListModel *`, including nested slots. |
| `std::shared_ptr<void> retain()` | Returns an owner-thread lifetime token that prevents cache eviction of this node and its ancestors; it does not count as a subscription. |
| `children()`, `childList(QStringView propertyPath) const` | Borrow resolved child-list models. |
| `write(QStringView propertyPath, QJsonValue)` | Writes through a writable property capability. |
| `invokeAction(QStringView propertyPath, ActionDispatchOptions = {}, ActivationIntent = ActivationIntent::Passive)` | Dispatches an action; returns `bool`. |
| `addCleanup(std::function<void()>)` | Registers teardown work. |
| `onDestroyed(std::function<void()>)` | Returns an owning disposal-notification token. |
| `trackConnection(QMetaObject::Connection, NodeConnectionKind = NodeConnectionKind::Props)` | Returns an owning signal-connection lease. |
| `subscriptionStats()` | Reads node accounting. |
| `propsChanged()`, `metadataChanged()` | Notify independent snapshot changes. |
| `disposedChanged()`, `disposedOnce()` | Notify teardown. |

Properties include dynamic `ResolvedBinding`/`WritableBinding` values and
`NodeAction` objects. `ResolvedBinding::value` starts Undefined.
`WritableBinding::set(QJsonValue) const` writes the bound data path.
`NodeAction::invoke(ActionDispatchOptions = {}, ActivationIntent =
ActivationIntent::Passive) const` returns `true` once the action is accepted and
`false` when checks fail, the definition was replaced, the action is no longer
valid, or the queue of waiting actions is full. An accepted action can still
fail later. Writing through an expired or nonwritable property throws
`A2uiStateError`. Data writes can also throw data errors. Dispatch may reenter
or destroy owners. `NodeConnectionKind` has `Props`, `Metadata` and `QuickBridge`.

`ChildListModel` is a `QAbstractListModel` with `NodeRole = Qt::UserRole + 1`
and `InstanceIdRole`, exposed as `node` and `instanceId`. Its `at(int)` returns
a `ComponentNode *` without transferring ownership. It implements
`rowCount()`, `data()` and `roleNames()`. Insert/remove/move notifications
preserve list identity; these models never reset.

Quick uses `ChildResolution::OnDemand`: `at()` and `NodeRole` resolve the
requested row; row counts and instance IDs do not create nodes. Consumers that
read all rows receive all nodes. The original constructor remains eager.

Row pointers are borrowed. Hold a `retain()` token across event turns to prevent
cache eviction. Core caches at most 32 unleased list nodes plus their single-child
subtrees. Retained descendants protect their ancestors. An evicted row gets a new
node with the same instance ID when requested again. Removal, replacement and
unmount revoke endpoints and subscriptions even while a token remains.

`props()` returns immutable snapshots and expands child lists into node-pointer
lists. `propsWithChildModels()` returns live child models without expanding them.
Quick facades retain rows until the engine collects the facades.

`GenericBinder::bind(ComponentNode &)` returns a `QVariantMap` using the
schema's binding plan inside Core. Adapters consume the Node API.

### Version and export headers

`core/version.h` declares `a2ui::version()`, returning the library version as
a `QString`. `quick/version.h` and `transport/version.h` provide the same
function in their respective namespaces. These are typical application
diagnostic includes. The returned version is independent of the protocol.

The generated installed headers `a2uicore_export.h`, `a2uiquick_export.h`,
`a2uicontract_export.h`, `a2uibasic_export.h`, `a2uitransport_export.h` and
optional `a2uimcp_export.h` provide visibility macros for their libraries.
Public declaration headers
include the needed export header. Include the class header in applications.

### RPC handles

Header: `core/processing/rpchandler.h` (for host RPC and scheduler injection
through `ProcessorOptions`). The processor owns its handler. Use `rpc()` or
`callAgentFunction()` for a connected processor.

| Type/member | Description |
| --- | --- |
| `RpcHandle` | Move-only owning cancellation token; destruction cancels without owning the processor. |
| `RpcHandle::reset() noexcept` | Cancels once and contains cancellation callback exceptions. |
| `RpcScheduler` | `std::function<RpcHandle(std::chrono::milliseconds, std::function<void()>)>`. |
| `defaultRpcScheduler()` | Returns the Qt timer scheduler. |
| `CallOptions::timeout` | Optional milliseconds override; empty by default. |
| `CallOptions::functionCallId` | Optional owned explicit correlation ID; empty by default. |
| `RpcResult` | `functionCallId`, `value` initialized to Null, optional `error`, `limitExceeded = false`. |
| `RpcCompletion` | `std::function<void(RpcResult)>`. |
| `AgentFunctionCaller` | `std::function<RpcHandle(QJsonObject, RpcCompletion)>`. |
| `RpcHandler::callAgentFunction(QString surfaceId, QJsonObject call, RpcCompletion, CallOptions = {})` | Returns a cancellation token; rejection is delivered as `RpcResult`. |
| `RpcHandler::cancelSurfaceCalls(QStringView)`, `cancelAgentCalls()` | Cancel selected or all pending calls. |
| `RpcHandler::pendingCallCount()`, `pendingRequestBytes()` | Read queue accounting. |
| `RpcHandler::dispose() noexcept` | Cancels calls and closes the handler. |

Retain the handle until completion. Completion may run before the call returns
and can reenter or destroy the owner. Allocation failures can throw.
Use fresh explicit IDs throughout the peer's lifetime. Only pending duplicates
are detected, and reused IDs can match late replies. Injected schedulers and
their cancellation callbacks must run on the owner thread. The default
scheduler needs a running Qt event loop for timeouts.

`RpcErrorCode` contains `INVALID_FUNCTION_CALL`, `EXECUTION_ERROR`, `TIMEOUT`,
`DUPLICATE`, `CANCELLED`, `DISPOSED` and `NO_LISTENER`.
`rpcErrorCode(RpcErrorCode)` returns the corresponding string.
`rpcJsonBytes(QJsonValue, qsizetype maximumBytes, int maximumDepth = 50)`
checks faithful JSON representation and bounds. `RpcLimitError` derives from
`A2uiExpressionError`. It rejects Undefined. For a renderer function without a
result, the caller turns Undefined into null before the check.

Inbound RPC enters through processor envelopes. Agent routing is available
for unresolved local functions in reactive bindings, checks and actions when
an outbound listener exists. One-shot evaluation can reuse a received answer
but cannot wait for a new remote result. Action calls execute per invocation.
Reactive calls can share pending work and cached answers within a surface.
Peer cancellation revokes these answers and pending work.

## Quick

### A2uiSurface

Header: `quick/surface/a2uisurface.h` (typical C++ host). QML import: `A2UI`.
`A2uiSurface` is the root `QQuickItem` for the selected model. QML also knows
the uncreatable `SurfaceModel` type supplied by Core.

| Property/member | Description and default |
| --- | --- |
| `surface` / `surface()`, `setSurface(SurfaceModel *surface) noexcept` | Borrows a model; initially null; null withdraws synchronously. |
| `pendingFallback`, `errorFallback` | Borrow nullable host-owned `QQmlComponent *` values. |
| `setPendingFallback(QQmlComponent *value) noexcept`, `setErrorFallback(QQmlComponent *value) noexcept` | Select fallback components; destruction clears the corresponding borrow. |
| `font` / `font()`, `setFont(const QFont &)`, `resetFont()` | Resolved host font; explicitly set attributes override inherited values. |
| `ready` / `ready()` | True when the root has visual contents, including a fallback. |
| `windowPopups` / `setWindowPopups(bool value) noexcept` | Host popup containment choice; `false`. |
| `setEngine(QQmlEngine *engine) noexcept` | Supplies a borrowed engine before mounting a C++-created item. |
| `surfaceChanged()`, `fallbacksChanged()`, `readyChanged()`, `windowPopupsChanged()` | GUI-thread property notifications. |
| `mountFailed(QString message)` | Local failure diagnostic; sends no agent error. |

Create the item on the GUI thread with optional `QQuickItem *parent = nullptr`.
Keep its engine alive for all mounts. A fallback must create an Item with
`required property var info`. `info.componentId` identifies the slot.
`parentComponentType` is supplied for children. Errors include `info.error`
with a `type` string whose possible values are not fixed and a known
`componentType` when available. Current types include `unknown-type`, `cyclic`,
`unresolved-reference` and `creation-failed`.

Setup or resolver failures withdraw the mount. Creation failures use the error
fallback where possible. If the fallback is absent or fails, the view is
withdrawn. Readiness describes the visual root. Descendants can still be
unresolved. Direct notification handlers can select another surface or
destroy the item. The latest reentrant selection wins.

### A2uiHost

Header: `quick/policy/a2uihost.h` (typical when enabling host resources).
`A2uiHost` configures engine resource loading and the host's URL handler.
Create it with an optional QObject parent and call `configure()` before
instantiating QML.

| Member | Description |
| --- | --- |
| `setNetworkAllowlist(UrlAllowlist)` | Installs `std::function<bool(const QUrl &)>`; remote resources are denied by default. |
| `setOpenUrlHandler(std::function<void(const QUrl &)>)` | Installs the host effect handler; empty disables it. |
| `setBaseUrl(QUrl)` | Supplies the base for relative resources. |
| `configure(QQmlEngine *engine)` | Configures the network-manager factory and image resolver. |
| `hostFunctions() const` | Returns host settings for `ProcessorOptions::host`. |
| `setMediaEnabled(bool)` | Enables Basic Catalog playback; initially `false`. |
| `mediaEnabled() const` | Reads host enablement, independently of build availability. |
| `allowsMedia(const QUrl &) const` | Checks enablement and the HTTP(S) allowlist for an absolute URL. |
| `setMediaByteLimit(qint64)` | Per-player encoded payload limit; 32 MiB by default, clamped to 1 byte through 256 MiB. |
| `setMediaTotalByteLimit(qint64)` | Shared encoded payload budget for all engines configured by this host; 64 MiB by default, at least 1 byte. |
| `setMediaTimeout(int milliseconds)` | Total download deadline, including redirects; 10000 ms by default, clamped to 1 through 300000 ms. |
| `mediaPolicyChanged()` | Signals a media, allowlist or base URL configuration change; active players stop. |

Configure Quick and change media policy on the GUI thread.
The allowlist can run on a QML resource-loader thread as well as the GUI
thread. A recursive mutex serializes calls and replacements. Callbacks must be
thread-safe and must not wait for the GUI thread. URL handlers run on
the invoking thread. Later configuration changes affect subsequent resource
checks. Decoded images are not automatically reloaded. The engine's resource
configuration and copied HostFunctions share callback state that can outlive
the A2uiHost QObject. Guard the lifetimes of objects captured by those callbacks.

### A2uiCatalog

Header: `quick/registry/a2uicatalog.h` (typical for custom catalogs). QML
import: `A2UI`. This GUI-thread QObject builder accepts trusted schemas,
local QML URLs and C++ callbacks.

| Member | Description |
| --- | --- |
| `catalogId`, `setCatalogId(QString id) noexcept` | Owned catalog ID and setter. |
| `lastError` | Owned local diagnostic. |
| `bool addComponent(QString name, QJsonObject schema, QUrl qmlUrl, QString accessibilityTarget = {}) noexcept` | Copies a props schema and absolute local QML URL; QML-invokable. |
| `bool addFunction(QString name, QJsonObject schema, FunctionImplementation implementation = {}) noexcept` | Copies a call schema and callback; C++ only; empty callback declares an agent function. |
| `bool registerWithEngine() noexcept` | QML-invokable engine-only installation. |
| `QJsonObject generatedDocument() const` | Returns the generated protocol catalog document. |
| `Catalog build() const` | Validates and returns an executable catalog. |
| `Catalog install(ImplementationRegistry &) const` | Installs engine entries and returns a catalog. |
| `bool install(MessageProcessor &, ImplementationRegistry &) noexcept` | Preflights and installs into both destinations. |
| `catalogIdChanged()`, `changed()`, `lastErrorChanged()` | Notify ID, definition and error transitions, including error clearing. |
| `registrationFailed(QString message)` | Reports a refused operation locally. |

Register before processing messages and mounting views. The combined install
copies the registrations into both destinations together after checking them.
Notification callbacks may reenter after the changes. Engine-only operations
require separate processor setup. `generatedDocument()` and `build()` can throw
`A2uiCatalogError`. Engine-only `install()` can throw for invalid or duplicate
registrations and QML compilation failures. Bool operations catch failures.

Component schemas describe props. The builder generates envelope traits and
discriminators. Use relocatable schemas without `$id`, local `$defs`
references, and `common_types.json` references for dynamic, child and action
properties. Function schemas describe the call object, including `args`,
`returnType`, caller permissions and activation requirements. The builder
supplies `@call`. QML URLs must be host-owned absolute file/qrc URLs.

An empty accessibility target selects the root. For a named target, the adapter
looks first for a root property holding an Item, then for a descendant with that
`objectName`, and falls back to the root. Property notifications update the target.

### Basic catalog and ImplementationRegistry

Header: `quick/registry/a2uibasiccatalog.h` (typical application).
`A2uiBasicCatalog::createCatalog(ImplementationRegistry &registry, QString id
= {})` and `createCatalog(QQmlEngine *engine, QString id = {})` register the
18 basic implementations and return the Core catalog. An empty ID uses the
bundled catalog ID. Existing entries with the Basic schema are kept, so host
overrides survive and several processors can share an engine. An entry with a
different schema throws `A2uiCatalogError` without any changes. `Video` and
`AudioPlayer` use Qt Multimedia when built with it and enabled by the host.
Otherwise they show the existing placeholder. See [host control](host-control.md)
for URL rules and playback limits.

The basic component names are `Text`, `Row`, `Column`, `Button`, `TextField`,
`Card`, `Icon`, `Tabs`, `Modal`, `Video`, `AudioPlayer`, `Divider`, `Image`,
`List`, `CheckBox`, `ChoicePicker`, `DateTimeInput` and `Slider`.
Use catalog registration to replace implementations. Their QML files and
resource URLs are implementation resources.

Header: `quick/registry/implementationregistry.h` (for registration and
adapter use). `ImplementationRegistry` is engine-owned and GUI-thread-only.
The engine must outlive its mounts.

| Member | Description |
| --- | --- |
| `explicit ImplementationRegistry(QQmlEngine *engine)` | Creates a registry parented to the engine. |
| `static ImplementationRegistry &forEngine(QQmlEngine *engine)` | Borrows or creates the engine's registry; null throws `A2uiCatalogError`. |
| `registerComponent(QString catalogId, ComponentImplementation implementation, bool replace = false)` | Copies a mapping; invalid URLs and implicit replacement throw `A2uiCatalogError`. |
| `static bool isLocalQmlUrl(const QUrl &url)` | Accepts absolute authority-free file/qrc URLs without query or fragment. |
| `engine()` | Borrows the engine, returning null after its destruction. |

`ComponentImplementation` contains `api`, `registeredUrl` and
`accessibilityTarget`. To replace an implementation, use `replace = true` before
mounting and keep the component's schema contract. Registry lookup and
compilation caches are internal. There are no class-specific signals.

### Data catalog

Header: `quick/registry/a2uidatacatalog.h`; link `A2ui::Data`.
`A2uiDataCatalog::createCatalog(QQmlEngine *)` and
`createCatalog(ImplementationRegistry &)` register the Data implementations
and return the catalog `urn:a2ui-qt:data:1`. Call on the GUI thread before
mounting; compatible host mappings survive and conflicts throw atomically.
Header `quick/registry/a2uidatagraphs.h` and target `A2ui::DataGraphs` supply
`registerDataGraphs(QQmlEngine *)` to select the optional Qt Graphs plot
backend for that engine before mounting. See [Data components](data-components.md)
and [host appearance](theming.md).

## Contract for component authors

Import `A2UI.Contract` versionless or at `1.0`. Public author types are `Node`,
`ChildView`, `ChildRepeater`, `FlexLayout`, `PlainControlText`, `SafeImage`,
`SafeMarkdown`, `SafeSvg`, `EditObserver`, `ActivationObserver`, and the attached
`ViewContext` properties described below. Other contract helpers are internal.
All component calls and notifications use the GUI thread.

### Node and component lifetime

Header: `quick/contract/node.h` (typical for C++ contract integration).
QML components declare `required property Node node` on an Item root. The
adapter owns both the root and its Node. Use them only during the current mount.
Do not destroy or reparent them, or keep them after the mount ends.

| Node property/member | Description |
| --- | --- |
| `props` | Read-only resolved `QVariantMap`, including plain values, child Nodes/models and action availability booleans. |
| `children` | Read-only `QAbstractItemModel *` with `node` and `instanceId` roles. |
| `metadata` | Read-only envelope metadata, independent of props. |
| `componentId`, `type` | Read-only definition ID and declared type. |
| `bool write(QString property, QVariant value) noexcept` | Writes a user edit through the named or nested property path. |
| `bool invokeAction(QString property, QVariantMap options = {}) noexcept` | Dispatches a native gesture synchronously; options may carry action metadata. |
| `propsChanged()`, `metadataChanged()`, `identityChanged()` | Notify property, metadata and identity changes. |
| `source()`, `setSource(NodeSource *source)` | C++ bridge wiring; the source is borrowed. |
| `Node(NodeSource *, QObject *, bool deferChildren)`, `completeCreation()` | Host construction hook: defer initial child rows, then publish them synchronously after constructing the implementation. |

The C++ constructor is `explicit Node(NodeSource *source = nullptr, QObject
*parent = nullptr)`. QML receives Nodes from its host bridge. Call `write()`
from native edit signals. When updating values from the model, preserve the
editor cursor, selection and input-method composition without writing back.
Paths accept a simple name or slash-separated nested path such as
`/entry/value`.

Invoke actions synchronously inside a native gesture handler, without timers
or queued connections. `false` means refused, and `true` means the action was
accepted for dispatch. RPC calls and device effects complete separately.
Dispatch can destroy the mount, so check that it still exists before using it
after a call. Components read their own props and contract values. Core handles
protocol routing.

Publish natural size with `implicitWidth` and `implicitHeight`. The dispatcher
sets actual size. Optional real `contractMargin` defaults to zero logical
pixels. Optional real `contractMinimumWidth` defaults to zero and lets rows
wrap before shrinking a child below its constraint when space permits. Publish
notify signals for dynamic values of these properties. Basic Text uses the
smaller of its natural width and 24 average character widths as its minimum.
Cards add their padding, and rows and columns pass child minima to their parent.
The minimum follows the font; short text keeps its natural width.

The adapter applies explicit or inferred accessibility to the registered target.
When neither provides a name, it keeps the component's own name. An explicit
empty `@accessibility.label` clears the name.
After component completion it sets root `objectName` to
`a2ui.<surfaceId>.<componentId>` and sets `a2uiComponentId`, `a2uiType`,
`a2uiDataPath`, `a2uiInstanceId` and `a2uiNodeId`. These values are available
after completion. Template rows can share `objectName`, so inspect individual
instances through their instance and node IDs.

### ChildView, ChildRepeater and FlexLayout

Header: `quick/contract/childview.h` (for C++ author tooling). QML authors use
the module. `ChildView` renders a supplied Node through the host factory and
owns its created view.

| ChildView property/signal | Description |
| --- | --- |
| `node` | Required `Node *` input; borrowed. |
| `renders` | True when the current view has visual contents. |
| `item` | Borrowed rendered dispatcher item, or null. |
| `weight` | Resolved layout weight. |
| `margin`, `minimumWidth` | Forwarded layout constraints in logical pixels; empty slots return zero. |
| `nodeChanged()`, `rendersChanged()`, `itemChanged()`, `weightChanged()` | Notify input, rendering and layout changes. |

Use `ChildView { node: root.node.props.child }` for a single reference. Child
lists use stable `instanceId` slots, including distinct template instances.
`ChildRepeater` is a QML Repeater with the usual `model`, `delegate`, `count`
and item lifecycle API. Its delegates become siblings of the repeater.

```qml
import QtQuick
import A2UI.Contract

FlexLayout {
    id: root
    required property Node node
    orientation: Qt.Vertical
    ChildRepeater {
        model: root.node.children
        delegate: ChildView { }
    }
}
```

`FlexLayout` lays out direct ChildView children and excludes empty slots from
size, gaps and weights. List changes preserve view identity.

| FlexLayout property/signal | Description and default |
| --- | --- |
| `orientation` | `Qt::Orientation`, `Qt::Horizontal`. |
| `gap`, `wrap` | Space between children (0), and explicit row wrapping (false). |
| `orderedItems` | Optional list of ChildView items in layout order; otherwise uses direct children. |
| `justify` | String, `"start"`; supports `end`, `center`, `spaceBetween`, `spaceAround`, `spaceEvenly`, `stretch`. |
| `align` | String, `"stretch"`; supports `start`, `center`, `end`, `stretch`. |
| `layoutChanged()` | Notifies layout settings and schedules layout. |

Rows shrink wide content or wrap at minimum-width constraints. Columns expose
natural height for the host's scrolling policy.

### Text, images and native input helpers

These are public QML types. Their implementation headers are outside the
installed C++ header set. Treat agent strings as text and use `Text.PlainText`
on labels, placeholders, tooltips and popup delegates.

| Type/member | Description |
| --- | --- |
| `PlainControlText.control` | Required native control whose text and font supply a plain-text label. |
| `PlainControlText.reserveIndicator` | Boolean, `false`; reserves the control indicator and spacing. |
| `PlainControlText.centered` | Boolean, `false`; centers the label when enabled. |
| `SafeMarkdown.prepare(const QString &input)` | Singleton function preparing bounded text for `Text.MarkdownText`; input cap is 65536 UTF-16 units. |
| `SafeSvg.prepare(const QString &path)` | Singleton function returning accepted bounded SVG path data, or an empty string on refusal. |
| `SafeImage.source` | String image source, initially empty, under engine host policy. |
| `SafeImage.fit` | String, `"fill"`; also supports `contain`, `cover`, `none` and `scaleDown`. |
| `SafeImage.round` | Boolean, `false`; enables elliptical clipping. |
| `SafeImage.sourceSize` | Decode size, initially `QSize(1024, 1024)`. |
| `SafeImage.ready`, `naturalSize` | Read-only decode readiness and original image size. |
| `SafeImage.sourceChanged()`, `fitChanged()`, `roundChanged()`, `sourceSizeChanged()`, `readyChanged()` | Property notifications; natural size uses `readyChanged`. |
| `EditObserver.target` | Borrowed QObject editor; initially null. |
| `EditObserver.targetChanged()`, `edited()` | Target notification and native user edit transaction. |
| `ActivationObserver.target` | Borrowed `QQuickItem *`; initially null. |
| `ActivationObserver.refresh()` | Refreshes native clicked-signal observation. |
| `ActivationObserver.targetChanged()`, `activated()` | Target notification and synchronous native activation. |

SafeImage accepts raster sources within its limits. It refuses file/qrc URLs
and unapproved remote sources. Configure image and media policy with `A2uiHost`.
Media playback is off until the app enables it. Pass Markdown through
`SafeMarkdown.prepare()` before using MarkdownText. SVG input consists of path
data. Public helpers avoid executing agent-supplied strings.

EditObserver includes input-method commits. On Qt 6.8, host menu calls to
`paste()` or `undo()` appear programmatic and are not reported as user edits.
ActivationObserver observes native clicked signals. Custom triggers can use a
native `TapHandler`.

### Adapter extension interfaces

Headers: `quick/contract/nodesource.h`, `quick/contract/childrenmodel.h` and
`quick/contract/viewfactory.h` (for another bridge or adapter and
tests). These C++ interfaces belong to the GUI thread.

| Class/member | Description |
| --- | --- |
| `NodeSource` | Abstract QObject bridge supplying resolved snapshots and endpoints. |
| `NodeSource::props()`, `metadata()`, `componentId()`, `type()`, `children()` | Pure virtual snapshot and borrowed-model accessors. |
| `NodeSource::write(const QString &property, const QVariant &value)` | Pure virtual edit endpoint returning `bool`. |
| `NodeSource::invokeAction(const QString &property, const QVariantMap &options)` | Pure virtual action endpoint returning `bool`. |
| `NodeSource::lazyChildren() const` | Optional opt-in for child models whose ID reads do not resolve nodes; defaults to `false`. |
| `NodeSource::retain()` | Optional opaque lifetime token for a facade; the default returns an empty `std::shared_ptr<void>`. |
| `NodeSource::observeMetadata(bool observed)` | Optional metadata lease hook; default does nothing. |
| `NodeSource::propsChanged()`, `metadataChanged()`, `identityChanged()`, `childrenChanged()` | Bridge notifications. |
| `ChildrenModel::setSource(QAbstractItemModel *source, bool lazy = false)` | Borrows a source model; `lazy = true` creates facades on `NodeRole` reads and retains facade identity while referenced. The default prepares facades eagerly. |
| `ChildrenModel::rowCount()`, `data()`, `roleNames()` | Implements `node` and `instanceId` roles through `NodeRole` and `InstanceIdRole`. |
| `AbstractNodeView::hasContents()` | Pure virtual visual-content state. |
| `AbstractNodeView::contractMargin()`, `contractMinimumWidth()` | Virtual layout constraints, both defaulting to zero. |
| `AbstractNodeView::hasContentsChanged()`, `contractMarginChanged()`, `contractMinimumWidthChanged()` | Notify view and layout state. |
| `ViewFactory::create(Node *node, QQuickItem *parent, const QString &parentComponentType)` | Pure virtual creation of an owned `AbstractNodeView *` under the supplied parent. |
| `ViewFactory::popupArea() const` | Virtual borrowed popup item, default null. |
| `ViewFactory::popupAreaChanged()` | Notifies popup-area replacement. |
| `ViewContext::get(QObject *object)`, `setFactory(ViewFactory *factory)` | C++ ambient context lookup and borrowed factory wiring. |
| `ViewContext::componentType` | Attached containing component type. |
| `ViewContext::contextItem` | Attached borrowed item for visual ancestry, with `contextItemChanged()`. |
| `ViewContext::popupArea` | Attached read-only popup item, with `factoryChanged()`. |

NodeSource snapshots recursively contain primitives, `NodeSource *`
references and `QAbstractItemModel *` child lists. Actions appear as availability
booleans. Child models expose `node` and stable unique `instanceId` roles and
emit insert/remove/move/dataChanged notifications without resets or layout
changes. A ChildrenModel updates the existing slot's Node to use the replacement
source. These interfaces do not own sources or factories. The host controls
their lifetime. Node writes and action calls catch exceptions from their source.

## Transport

Headers: `transport/transport.h`, `transport/jsonltransport.h`,
`transport/stdiodevice.h` and `transport/transportsession.h` (for a
live host). `transport/websockettransport.h` is installed when WebSockets
support is enabled. `transport/version.h` supplies the version function.
These implement the project's demo `a2ui-qt/1` binding. See
[transport](transport.md) for framing and deployment details.

### Transport and Limits

`Transport` is the abstract QObject endpoint for binding frames. Its parent
owns it. Implementations and callers use one event-loop thread. Devices
remain implementor-owned or host-owned according to the concrete transport.

| Member | Description |
| --- | --- |
| `virtual bool send(const QJsonObject &)` | Admits one frame to the bounded output queue; returns false on refusal. |
| `virtual void close()` | Idempotently drops the endpoint; may discard queued input. |
| `virtual bool isConnected() const` | Reports endpoint usability independently of session negotiation. |
| `virtual qint64 pendingBytes() const` | Includes endpoint output buffers. |
| `virtual Limits frameLimits() const` | Returns configured bounds; base implementation returns defaults. |
| `connected()`, `disconnected()` | Endpoint lifecycle signals. |
| `received(QJsonObject)` | Complete decoded binding frame, before session validation. |
| `diagnostic(QString)` | Local error text. |
| `drained()` | Output queue became empty. |

`Limits::maxFrameBytes` defaults to `4 * 1024 * 1024`.
`Limits::maxPendingBytes` defaults to `8 * 1024 * 1024`.
Successful send and drained notifications describe local queue state.
Applications requiring peer confirmation must supply that separately.

Implementors update state before emitting signals, preserve frame order and
emit `disconnected()` once after delivering preserved peer input. Signals may
reenter, replace or destroy the transport. After callbacks, check that the
transport still exists and the connection generation still matches. Event
callbacks must catch exceptions. `decode(const QByteArray
&)` is the protected JSON frame decoder.

### JsonlTransport

`JsonlTransport(QIODevice *input, QIODevice *output, Limits = {}, QObject
*parent = nullptr)` uses its devices on their owner thread without owning them.
One duplex device can serve both roles.

| Member | Description |
| --- | --- |
| `bool start()` | Validates endpoints and limits, connects signals and begins input; idempotent. |
| `void finishInput()` | Explicit EOF for devices without `readChannelFinished`; drains complete input first. |
| `send(const QJsonObject &)` | Queues compact JSON followed by LF. |
| `close()` | Detaches without closing the borrowed devices. |
| `isConnected()`, `pendingBytes()`, `frameLimits()` | Return endpoint and queue snapshots. |

Operations don't throw, and they may notify or destroy owners synchronously.
A refused start or send returns `false`. A frame over the limits also emits
`diagnostic`; sending on a closed transport doesn't.
The transport buffers partial reads and writes. It reports invalid JSON, UTF-8
or nonobject lines and closes the endpoint for an oversized frame. At EOF it
reports an incomplete final line and preserves preceding complete frames.
Destruction detaches the devices. Notifications are inherited from Transport.

### StdioDevice

`StdioDevice` is a Unix asynchronous `QIODevice`. The default constructor
takes `QObject *parent = nullptr`. The other takes `int inputFd, int outputFd,
QObject *parent = nullptr`. Default descriptors are standard input/output.

| Member | Description |
| --- | --- |
| `bool start()` | Duplicates descriptors and installs nonblocking event-loop notifiers; false on setup failure. |
| `close()` | Releases duplicates and restores descriptor flags. |
| `isSequential() const` | Returns true. |
| `bytesAvailable() const` | Includes readable descriptor bytes. |

Inherited `readyRead`, `bytesWritten` and `readChannelFinished` signals drive
JSONL. Keep all access on the owner event-loop thread. Destruction calls
`close()`. Reserve standard output for frames and standard error for logs.

### TransportSession

`TransportSession(MessageProcessor &, Transport &, QObject *parent = nullptr)`
uses both dependencies without owning them. Destroy the session first. It
takes over the processor's outbound listener and owns surfaces created during
attachment, including surfaces created through direct processor calls.
Pre-existing surfaces stay host-owned. Their data, actions, calls and errors are
not sent to the agent. Incoming agent messages cannot modify, delete or replace
these surfaces. Renderer calls targeting them receive "Surface not found" before
argument evaluation.
An agent still receives the errors that its own messages cause.

| Member | Description |
| --- | --- |
| `status` / `status()` | Display text, initially `"Disconnected"`. |
| `ready` / `isReady()` | Boolean, initially false; true after valid hello and renderer reply admission. |
| `stop() noexcept` | Detaches, closes the peer and cancels work; idempotent. |
| `statusChanged()`, `readyChanged()` | Synchronous owner-thread notifications. |
| `inbound(QJsonObject)` | Observes bare A2UI envelopes before Core, including rejected envelopes. |
| `outbound(QJsonObject)` | Observes complete binding frames after queue acceptance, including hello and metadata. |
| `turnEnded()` | Observes a valid peer turnEnd in order. |
| `diagnostic(QString)` | Reports local framing, handshake, I/O or processing failures. |

Construction throws `A2uiStateError` before mutation if another live session
owns the processor or the transport, or if an outbound listener is already
installed. Leave the listener under session control while attached. Observe
`inbound` without feeding it back to Core. Use readiness for state and status
text for display.

Callbacks may reenter or destroy the session and must never throw. Stop and
destruction cancel peer work immediately. Surface cleanup can be deferred
until a Core callback unwinds. Old cleanup tracks surface identities so it
cannot remove replacement surfaces. Peer loss clears session-owned surfaces
and caches. Reconnection requires fresh negotiation and has no automatic
retry or action replay. A true readiness value means the local queue accepted
the handshake reply. It does not confirm that the peer received it.

### WebSocketTransport

Available under `#if A2UI_HAS_WEBSOCKETS`. It owns its sockets and listener.
The constructor is `explicit WebSocketTransport(Limits = {}, QObject *parent
= nullptr)`.

| Member | Description |
| --- | --- |
| `bool open(const QUrl &)` | Validates a client endpoint before replacement; false and diagnostic on refusal. |
| `bool listen(quint16 port = 0, const QStringList &allowedOrigins = {})` | Binds loopback; zero requests an available port. |
| `quint16 serverPort() const` | Returns the listener port or zero. |
| `send(const QJsonObject &)` | Queues one JSON text message. |
| `close()` | Drops endpoints. |
| `isConnected()`, `pendingBytes()`, `frameLimits()` | Read endpoint, output and limit snapshots. |

Methods don't throw. Callbacks can replace endpoints or
destroy owners. Invalid replacements and bind failures preserve a healthy
endpoint. `open()` accepts `ws` or `wss` URLs with a host and refuses
credentials, query strings and fragments. Browser Origins require the
supplied allowlist. An absent Origin is accepted. The listener serves one peer.
Binary messages close the connection. Signals are inherited from Transport.
No automatic reconnect is performed.

## A2A

Header: `a2a/a2asession.h`, optional component `A2ui::A2a`. See [A2A](a2a.md)
for the protocol, security and limits. A2A 0.3 and 1.0 use JSON-RPC, with
SSE when the card advertises streaming.
The session selects a compatible interface automatically in card order;
`Options` has no version override. The choice stays fixed until close/reopen.

The session uses an empty processor and owns its network manager. Call it on
the processor's thread and destroy it before the processor. The constructor
refuses a processor that another session already uses.

| Member | Description |
| --- | --- |
| `A2aSession(MessageProcessor &, Options, QObject *parent = nullptr)` | Creates a closed session. Throws for a processor in use or invalid limits. |
| `state`, `contextId`, `taskId` | Current state, conversation ID and the ID of the running or paused task. |
| `open()` | Ends any previous conversation, reads the agent card and starts a new one. |
| `sendText(QString, bool offerUi = true)` | Queues a message. Returns its ID, or an empty string if it can't be sent. |
| `replyToInput(QString taskId, QString text)` | Answers the task that asked for input. |
| `cancelTask()` | Asks the agent to cancel the task. False if there is nothing to cancel. |
| `observeInterruptedTask()` | Asks for the status of the interrupted task, without changing the UI. |
| `close()` | Revokes pending calls, aborts requests and removes the agent's surfaces. Safe to call twice. |
| `stateChanged()`, `contextChanged()`, `taskChanged()` | Emitted when the property changes. |
| `taskStatus(QString taskId, QString wireState)` | The agent reported the selected version's wire state, such as `working` (0.3) or `TASK_STATE_WORKING` (1.0). |
| `textReceived(QString turnId, QString text)` | Plain text from the agent's main reply. |
| `turnFinished(QString turnId, Outcome)` | How a message ended. Emitted once per message. |
| `failure(QString turnId, Layer, int code, QString safeReason)` | Something failed locally. Never contains text from the agent. The turn ID is empty for requests that don't belong to a message. |

States are `Closed`, `Discovering`, `Ready`, `Streaming`, `InputRequired`,
`AuthRequired`, `Interrupted`, `Observing` and `Failed`. Outcomes are
`Completed`, `NeedsInput`, `NeedsAuth`, `Cancelled`, `Rejected`, `TaskFailed`,
`Incomplete` and `RequestFailed`. Failure layers are `Network`, `Http`,
`JsonRpc`, `Task`, `Binding` and `Core`. HTTP and JSON-RPC failures carry their
own codes; other codes are local. On both wires, clean EOF at input-required
reports `NeedsInput`; streaming EOF while working reports `Incomplete`.
Non-streaming working tasks are polled until settlement or the original deadline. A 1.0
auth-required state reports `NeedsAuth` even if the stream remains open.
Close and reopen with credentials to continue.

UI the agent sends without an offer is ignored, with one `Binding` failure for
the turn. UI in another A2UI version is ignored with a `Binding` failure per
item. Neither changes the turn's outcome.

`Options` has `cardUrl`, `allowLoopbackHttp` (false), `offerUnadvertisedA2ui`
(false), `approvedInlineCatalogs`, an optional
`std::function<QByteArray(const QUrl &origin)> bearerToken`, `SessionLimits`,
an optional `HttpProxy { QString host; quint16 port; } httpProxy`, and
`headerTimeoutMs`, `idleTimeoutMs` and `totalTimeoutMs`.
`messageMode` defaults to `Options::Automatic`: a true streaming capability
selects streaming; false or omitted selects send. `Options::Streaming` and
`Options::NonStreaming` override that choice for all session messages.
The token callback
must not throw, but may close or delete the session. It may return an empty
token unless the card requires bearer authentication. `SessionLimits` holds the
size, queue and ID limits listed in [A2A](a2a.md); the other limits are fixed.

Signal handlers may close or delete the session and must not throw. The UI
stays after a message completes normally. Closing, an interruption and
`open()` remove it. `observeInterruptedTask()` keeps the old conversation and
task but doesn't bring their UI back. The session never retries a request that
has side effects.

## MCP

Headers: `mcp/mcpclient.h`, `mcp/mcptransport.h`, `mcp/types.h`,
`mcp/stdiotransport.h`, `mcp/httptransport.h` and `mcp/mcpuibinding.h`.
Request the optional `Mcp` component and link `A2ui::Mcp`. See [MCP](mcp.md)
for connection examples, grants and supported features.

| Type/member | Description |
| --- | --- |
| `McpClient(std::unique_ptr<McpTransport>, ClientOptions = {}, QObject *parent = nullptr)` | Owns an unparented transport on the same thread. |
| `open()`, `close()`, `state()` | Start discovery, cancel outstanding calls or read Closed/Opening/Discovering/Ready/Failed. |
| `tools()`, `serverInfo()`, `refreshTools()` | Read metadata or request a new complete tool list. |
| `callTool(QString, QJsonObject, Completion, beforeDispatch = {})` | Returns a `RequestHandle`; completion receives `Reply { result, error }`. |
| `readResource(QString, Completion, beforeDispatch = {})` | Returns a cancellable raw resource reply. |
| `McpClient::decodeResources(const Reply &, Version, QList<ResourceContent> &, Limits = {})` | Validates and decodes resource contents, returning an `Error`. |
| `RequestHandle::cancel()` | Cancels local waiting; destruction also cancels. |
| `stateChanged(State)`, `toolsChanged()`, `resourceUpdated(QString)`, `errorOccurred(Error)` | Report client state, metadata updates and failures. |
| `StdioTransport(StdioOptions, QObject *parent = nullptr)` | Configures a host-selected program with explicit arguments, working directory and environment. |
| `HttpTransport(HttpOptions, QObject *parent = nullptr)` | Uses a host-selected endpoint, optional loopback HTTP and bearer provider. |
| `McpUiBinding(MessageProcessor &, BindingOptions = {}, QObject *parent = nullptr)` | Borrows a processor; destroy the binding before its dependencies. |
| `createCatalog()`, `McpUiBinding::catalogId()` | Return the native function catalog and its ID. |
| `createPublishedCatalog() const` | Explicit opt-in to the published MCP catalog ID, five functions and McpApp wire schema; hosts register a fixed notice view. |
| `addClient(QString hostId, McpClient &)`, `removeClient(QStringView hostId)` | Add or remove a borrowed client. |
| `setGrants(QList<ToolGrant>)` | Replaces permissions, preserving matching grants and cancelling calls for changed or removed grants. |
| `revokeSurface(const InvocationOrigin &)` | Withdraws that surface's grants and pending work. |
| `invalidateTemplates()`, `close()`, `pendingOperations()` | Clear cached resources, detach and remove owned UI, or count pending work. |
| `surfaceAvailable(QString)`, `textReceived(QString)`, `unsupportedUi(QString)` | Report produced surfaces, plain text and the fixed HTML-app notice. |

`HttpOptions::mode` defaults to `HttpOptions::Streamable`. The explicit
`HttpOptions::LegacySse` mode selects 2025-11-25 over a GET event stream and
server-supplied POST endpoint. Its initial GET may carry the host-supplied bearer
credential; the POST endpoint is validated before its credential lookup.

Client methods, handles and completions use the client thread. Wait for Ready
before calling tools. Keep returned handles until completion. Callbacks may
close or destroy owners and must not throw. Direct client calls use host
authority; `ToolGrant` applies to calls through the catalog function.

## Compatibility

Within 0.1.x, the documented C++ API provides source compatibility. Rebuild
C++ consumers for each release. The QML component contract is the most stable
part of the API. Its module version is independent of the A2UI protocol version.
Anything outside an installed header or the public QML types listed here is
internal. Private namespaces and implementation details exposed incidentally
through installed headers are internal as well.
