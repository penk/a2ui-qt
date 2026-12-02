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

## Media playback

Playback is off by default. When built with Qt Multimedia, enable it explicitly
and allow the origins your app trusts before mounting a surface:

```cpp
host.setNetworkAllowlist([](const QUrl &url) {
    return url.scheme() == QStringLiteral("https")
        && url.host() == QStringLiteral("media.example.org");
});
host.setMediaEnabled(true);
host.setMediaByteLimit(32 * 1024 * 1024);
host.setMediaTotalByteLimit(64 * 1024 * 1024);
host.setMediaTimeout(10000);
host.configure(&engine);
```

A click or keyboard activation of Play starts the download. Poster images use
the image loader. Relative HTTP(S) URLs use the host base URL and the image URL
policy; each redirect is checked again, with at most five redirects. Agent
file, qrc and other schemes are refused. As with images, data URLs must use
bounded, strict base64 and an explicit supported MIME type. Media accepts
`audio/wav`, `audio/mpeg`, `audio/mp4`, `video/mp4`, `audio/ogg`, `video/ogg`,
`audio/flac`, `audio/webm` and `video/webm`; the decoded content is checked too.

The engine's network manager fetches the whole encoded file into memory before
playback. The byte limits cover retained encoded payloads across downloads and
players. Decoder allocations and network buffers are additional. Downloads
have a total deadline. The decoder receives a memory device and a fixed format
hint, without the source URL. Recognized self-contained MP4/M4A, WebM/Matroska,
Ogg, WAV, MP3 and FLAC files are accepted. Linked containers, attachments,
playlists, manifests, unsupported codecs and ambiguous structures are refused.
This deliberately accepts a narrower set than the platform decoder. Some optional
metadata is refused, including ID3 artwork and private frames.

Changing the URL or host resource policy, hiding or removing the view,
withdrawing or deleting its surface, or destroying its engine stops playback,
cancels downloads and releases retained bytes. Showing the view again requires
another Play gesture. Playback never loops automatically. Errors are local
plain text and are not sent to the agent. Custom component implementations
remain responsible for any resources they create themselves.

Before Qt 6.12.1, Qt's FFmpeg backend leaks about 33 KB for every clip it opens
from memory; see [dependencies](dependencies.md).
