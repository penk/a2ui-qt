# Host control

Your app decides when agent UI is on screen and what its actions do.

## Showing and removing a surface

```cpp
void DisplayHost::updateDisplay()
{
    view->setSurface(vehicleStateKnown && parked ? sessionSurface : nullptr);
}
```

`A2uiSurface::setSurface(nullptr)` removes the whole view at once. Its items leave
the window, and writes or actions from components that are still referenced
somewhere are refused. The agent isn't notified. The processor keeps handling
messages, so mounting the surface again shows the latest data. Text being typed,
focus, scroll position and open popups are lost.

Start without a surface and mount one when you know it is allowed.

## Checking effects

Check permissions where something happens: in the handlers for actions and
functions, in the `openUrl` handler, and in the network allowlist of `A2uiHost`. If
an effect is delayed, check again when it runs. Removing a view doesn't cancel an
operation the app has already accepted.

## Restricting what an agent can use

An agent can use every component and function that is registered with the
processor it talks to, on every surface. For an agent that should see less, create
a second processor and session with fewer catalogs.

Register catalogs before surfaces are created. Adding one later doesn't affect
existing surfaces.

## Clipping and popups

`A2uiSurface` clips its content. Set `clip: false` to allow drawing outside.

Popups of components (dialogs, date pickers, combo boxes) stay inside the surface,
and a modal popup only blocks the surface. Set `windowPopups: true` to let them use
the whole window. Agents can't change either setting.

A custom component can open its own top-level window. The surface can't prevent
that, so register components you trust.
