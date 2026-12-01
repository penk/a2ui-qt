# Function calls

A2UI lets both sides call functions of the other.

## Agent to renderer

`callRendererFunction` runs a function from a registered catalog and returns
`rendererFunctionResponse`. The call fails if the function doesn't exist, isn't
declared for agent callers, or requires user activation. Text of C++ exceptions
thrown by a function isn't sent to the agent.

Without a `surfaceId` the function runs against an empty data model.

## Renderer to agent

A function that is declared in a catalog without an implementation is sent to the
agent as `callAgentFunction`. This works in bindings, checks and actions while an
outbound listener is installed.

From C++:

```cpp
auto handle = processor.callAgentFunction(
    QStringLiteral("surface"),
    {{QStringLiteral("@call"), QStringLiteral("lookup")},
     {QStringLiteral("args"), QJsonObject{{QStringLiteral("id"), 4}}}},
    [](a2ui::RpcResult result) {
        if (result.error)
            qWarning() << result.error->message;
        else
            qInfo() << result.value;
    });
```

Keep the handle: destroying it cancels the call without running the callback. The
callback may run before `callAgentFunction()` returns. Calls time out after 30
seconds unless `CallOptions::timeout` or `ProcessorOptions::defaultRpcTimeout` says
otherwise.

Error codes are `INVALID_FUNCTION_CALL`, `EXECUTION_ERROR`, `TIMEOUT`, `DUPLICATE`,
`CANCELLED`, `DISPOSED` and `NO_LISTENER`.

### In bindings and checks

While an answer is pending the value is null. Equal calls on the same surface share
one request, and the answer is cached until the surface or the connection goes away.
A failed call is repeated when its arguments change or the component is mounted
again.

Pressing a button evaluates local checks again. Remote checks use the last answer.

### In actions

Every press sends its own calls. Arguments and context entries that were already
evaluated keep their value while an answer is outstanding. Event context entries are
evaluated in key order, because `QJsonObject` doesn't keep the written order.

A function that requires user activation runs only while the gesture is being
handled. If its arguments have to wait for the agent, it is refused.

`dispatchAction()`, `NodeAction::invoke()` and `ComponentNode::invokeAction()` return
false if the action was refused and true once it was accepted. An accepted action
can still fail later.

## Connections

When the agent changes, pending calls are cancelled, queued messages for the old
agent are dropped and cached answers are cleared. `TransportSession` does this on
disconnect. If you use your own transport with the same listener, call
`MessageProcessor::cancelAgentCalls()` before accepting a new agent.

## Limits

| Limit | Value |
|---|---|
| Pending calls per surface | 256 |
| Pending calls per processor | 1024 |
| Size of one request | 64 KiB |
| Pending requests per surface | 4 MiB |
| Waiting actions per surface | 64 |
| Cached answers per surface | 256, 4 MiB |
| Size of one cached answer | 1 MiB |
