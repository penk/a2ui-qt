# Installing

```sh
qt-cmake -B build -G Ninja -DCMAKE_BUILD_TYPE=Release \
  -DA2UI_BUILD_TESTS=OFF -DA2UI_BUILD_SAMPLES=OFF -DA2UI_BUILD_TOOLS=OFF
cmake --build build
cmake --install build --prefix /path/to/a2ui
```

In your project, add the prefix to `CMAKE_PREFIX_PATH`:

```cmake
find_package(A2ui REQUIRED COMPONENTS Quick Transport)
target_link_libraries(app PRIVATE A2ui::Quick A2ui::Transport)
```

| Component | Needs |
|---|---|
| `Core` | Qt Core |
| `Contract` | Qt Quick, Qt Network |
| `Basic` | `Contract`, Qt Quick Controls, Qt Multimedia if it was built with it |
| `Quick` | `Core`, `Contract`, `Basic` |
| `A2a` | `Core`, Qt Network; requires `A2UI_WITH_A2A=ON` |
| `Data` | `Quick` |
| `DataGraphs` | `Data`, Qt Graphs |
| `Transport` | `Core`, Qt WebSockets if it was built with it |

Building from source needs Qt 6.8 or above. An installed package needs at least the Qt minor
version it was built with. C++ code should be rebuilt for each release; there is no
binary compatibility between releases yet.

The same target names work with `add_subdirectory()` and FetchContent.

## Options

| Option | Default | |
|---|---|---|
| `BUILD_SHARED_LIBS` | `ON` | `OFF` builds static libraries |
| `A2UI_BUILD_TESTS`, `A2UI_BUILD_SAMPLES`, `A2UI_BUILD_TOOLS`, `A2UI_INSTALL` | `ON` at top level | |
| `A2UI_WITH_MULTIMEDIA` | `ON` | playback is built when Qt Multimedia is found; the app must also enable it |
| `A2UI_WITH_A2A` | `OFF` | builds the optional A2A 0.3 and 1.0 client |
| `A2UI_WITH_DATA` | `ON` | Data catalog |
| `A2UI_WITH_GRAPHS` | `OFF` | separate backend, only when Qt Graphs is found |
| `A2UI_WITH_WEBSOCKETS` | `ON` | used when Qt WebSockets is found |
| `A2UI_INSTALL_QMLDIR` | `lib/a2ui-qt/qml` | where the QML modules go |

## QML modules

Apps that link `A2ui::Quick` don't have to set an import path, the modules are
compiled into the libraries. Pass `A2UI_QML_DIR` to `qt_add_qml_module()` so that
`qmllint` and the editor find them:

```cmake
qt_add_qml_module(app URI MyApp
    IMPORT_PATH "${A2UI_QML_DIR}" QML_FILES Main.qml)
```

## Layout

| Path | |
|---|---|
| `include/a2ui-qt` | headers |
| `lib` | libraries |
| `lib/cmake/A2ui` | CMake package |
| `lib/a2ui-qt/qml` | QML modules |
| `share/licenses/a2ui-qt` | license texts |

The installed tree can be moved. Your executable still needs a way to find the
shared libraries, for example an rpath.

Installed headers are listed in `cmake/A2uiInstall.cmake`. Other headers in the
source tree are internal.

## Static builds

With `BUILD_SHARED_LIBS=OFF` the QML plugins are linked in automatically. This has
been tested with shared Qt. A static Qt should work the same way but hasn't been
tried.

If you link LGPL Qt statically, the [license](https://doc.qt.io/qt-6/lgpl.html) has
requirements about relinking.

## Optional media

`A2UI_WITH_MULTIMEDIA=OFF` leaves out playback and every QML file that imports
QtMultimedia. `Video` and `AudioPlayer` then always show their placeholder.

Only `A2ui::Basic` links Qt Multimedia. If the library was built with playback,
`find_package(A2ui)` needs Qt Multimedia for the `Basic` and `Quick`
components. `Core`, `Contract` and `Transport` never need it.

## Qt Graphs

Binaries using the optional DataGraphs backend fall under GPLv3 unless a
commercial Qt license is used. Link `A2ui::DataGraphs` and call
`a2ui::quick::registerDataGraphs(&engine)` before mounting to select it.
`A2ui::Data` has no Qt Graphs dependency. See [Data components](data-components.md).
