# Run a2ui-qt on a Raspberry Pi 5

Qt Quick can draw an agent’s A2UI surface through Wayland or straight to a KMS display with EGLFS. Both use the Pi’s V3D GPU without a browser. We tested a Pi 5 with 8 GB RAM, Debian 13, Qt 6.8.2 and the official 720 × 1280 portrait DSI touch display.

<img src="images/raspberry-pi-eglfs.png" width="360" alt="The viewer under EGLFS on the Pi touch display, showing a line chart">

## Build

On Debian 13:

```sh
sudo apt-get update
sudo apt-get install git cmake ninja-build g++ \
  qt6-declarative-dev qt6-shadertools-dev qt6-shader-baker \
  qt6-websockets-dev qt6-multimedia-dev qt6-svg-dev qt6-wayland \
  qt6-qpa-plugins qml6-module-qtquick-controls qml6-module-qtquick-window \
  qml6-module-qtquick-shapes qml6-module-qtquick-layouts \
  qml6-module-qtqml-workerscript qml6-module-qtmultimedia

git clone --recurse-submodules https://github.com/penk/a2ui-qt.git
cd a2ui-qt
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release \
  -DA2UI_BUILD_TESTS=OFF -DA2UI_WITH_A2A=ON
cmake --build build -j4
```

The Data catalog draws charts with Qt Quick Shapes; Qt Graphs is optional. See the [README](../README.md) for other build options.

## Wayland

Run as the user who owns the graphical session. From SSH, select that user’s runtime directory and compositor socket:

```sh
export XDG_RUNTIME_DIR="/run/user/$(id -u)"
export WAYLAND_DISPLAY=wayland-0
QT_QPA_PLATFORM=wayland build/tools/a2ui-viewer/a2ui-viewer \
  --size 720x1280 \
  --replay third_party/a2ui/catalogs/basic/v1/examples/coffee-order.json
```

Check your session’s socket name if it differs. Add `--dark` for dark appearance, or replay a file from `examples/data`. The viewer includes gallery and inspection panels; for a fullscreen host, start with [examples/hello](../examples/hello) and size `A2uiSurface` to its window.

## EGLFS

EGLFS needs exclusive access to the display. Keep SSH open while you stop the display manager. Save this KMS configuration as `kms.json`:

```json
{"device":"/dev/dri/card0","hwcursor":false,"outputs":[{"name":"DSI1","mode":"720x1280"}]}
```

These settings match our Pi’s `card0-DSI-1` panel. Choose the DRM device, connector and mode for your board. The tested panel uses native portrait orientation with no rotation.

Run this in a subshell so the exit trap restores the desktop. Replace `lightdm` if you use another display manager:

```sh
(
  trap 'sudo systemctl start lightdm' EXIT
  trap 'exit 130' HUP INT TERM
  sudo systemctl stop lightdm
  QT_QPA_PLATFORM=eglfs \
  QT_QPA_EGLFS_KMS_CONFIG="$PWD/kms.json" \
  QT_QPA_EGLFS_HIDECURSOR=1 \
    build/tools/a2ui-viewer/a2ui-viewer \
      --replay third_party/a2ui/catalogs/basic/v1/examples/coffee-order.json
)
```

## Touch input

Wayland delivers touch through the compositor. On EGLFS, Qt found our Goodix touchscreen through libinput; the application user had access to the DRM and input devices through the `video`, `render` and `input` groups. Check device permissions before running your host.

For text entry under Wayland, use a compositor-compatible keyboard such as `wvkbd`; Qt 6.8.2’s Virtual Keyboard client integration did not work in our labwc session. On EGLFS, install `qt6-virtualkeyboard-plugin` and `qml6-module-qtquick-virtualkeyboard`, set `QT_IM_MODULE=qtvirtualkeyboard`, and add an `InputPanel` to your host. Give popups and the keyboard enough space in the window.

## Connect an agent

With `A2UI_WITH_A2A=ON`, point the viewer at an A2A agent. For an agent listening on localhost port 11102:

```sh
QT_QPA_PLATFORM=wayland build/tools/a2ui-viewer/a2ui-viewer \
  --size 720x1280 --a2a http://localhost:11102 \
  --a2a-loopback --a2a-offer-ui --prompt 'Find restaurants in Berlin'
```

`--a2a-loopback` permits local HTTP. Use `--a2a-offer-ui` for a trusted agent whose card omits A2UI, including the upstream restaurant sample. Its `STUB_LLM=true` mode returns canned responses; booking confirmations retain placeholders, and repeated `stub-notice` surfaces can cause duplicate-surface errors. See [A2A](a2a.md) for connection policy and API details.

Configure your host’s [asset policy](host-control.md) to allow the remote images and media you want to display.

## What to expect

On the Pi above at commit `a2fe652`, a Release fullscreen Qt Quick host rendered a local text-field/button form:

| Platform | First native surface swap (ms), median / p95 | Client PSS (MiB), median |
|---|---:|---:|
| Wayland | 443 / 544 | 86.7 |
| EGLFS | 531 / 581 | 136.0 |

Each condition used ten fresh processes after one warmup, with warm page caches and GPU rendering. Timing starts at observed process exec and excludes agent/network latency.

Resident memory was about 146 MiB on both. PSS shares library pages among the processes that map them, so it is lower inside a desktop session.

In earlier Release measurements on `d001eda`, a 10,000-row List mounted in 202 ms median and used 100.7 MiB PSS (ten runs, Wayland); the 1,000-row List took 134 ms, a 1.51× time ratio for ten times the rows. Upstream relaxed and composition validation timing cases grew about 4× for 4× the input across three consecutive runs, below their 8× limit. The List and validation code is unchanged in `a2fe652`. Measure your own host and assets before setting its memory budget.
