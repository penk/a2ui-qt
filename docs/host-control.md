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

`Video` and `AudioPlayer` only play if a2ui-qt was built with Qt Multimedia and
your app turns playback on. Do that, and allow the origins you trust, before
mounting a surface:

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

### Downloading

Nothing downloads until the user clicks Play or activates it from the keyboard.
Poster images load like any other image.

URLs follow the image rules. Relative HTTP(S) URLs resolve against the host's
base URL and go through the allowlist. Every redirect is checked again, up to
five. `file`, `qrc` and other schemes are refused. Data URLs need strict base64
within the size limit and one of these MIME types: `audio/wav`, `audio/mpeg`,
`audio/mp4`, `video/mp4`, `audio/ogg`, `video/ogg`, `audio/flac`, `audio/webm`
and `video/webm`. The content has to match the type.

The whole file downloads into memory before playback starts.
`setMediaByteLimit()` caps one player and `setMediaTotalByteLimit()` caps all
players together. Memory the decoder and the network stack use comes on top of
that. `setMediaTimeout()` covers the whole download, redirects included.

### What plays

Self-contained MP4/M4A, WebM/Matroska, Ogg, WAV, MP3 and FLAC files. Files that
link to other files, carry attachments or are playlists or manifests are
refused, as are unsupported codecs and files the parser can't read with
certainty. Some optional metadata, such as ID3 artwork and private frames, is
refused too. That is a smaller set than Qt Multimedia itself would play. The
decoder gets the bytes and a format name, never the URL.

### Stopping

Playback stops, the download is cancelled and the memory is freed when the URL
or the host's media settings change, when the view is hidden or removed, when
its surface is withdrawn or deleted, or when the engine is destroyed. After
that the user has to press Play again. Playback doesn't loop.

Errors show as plain text in the player and aren't sent to the agent. Custom
components have to free whatever they allocate themselves.

Before Qt 6.12.1, Qt's FFmpeg backend leaks about 33 KB for every clip it opens
from memory; see [dependencies](dependencies.md).
