# Contributing

Bug reports and patches are welcome. For larger changes, please open an issue first
so we can talk about the approach.

## Building and testing

```sh
git clone --recurse-submodules https://github.com/penk/a2ui-qt.git
cd a2ui-qt
qt-cmake -B build -G Ninja -DCMAKE_BUILD_TYPE=Debug
cmake --build build
QT_QPA_PLATFORM=offscreen QT_QUICK_CONTROLS_STYLE=Basic ctest --test-dir build
```

The tests need Python 3.10 or above and [uv](https://docs.astral.sh/uv/). Add
`-DA2UI_SANITIZE=ON` for a build with AddressSanitizer and UBSan. On Linux one test
plays audio and needs a running sound server.

## Guidelines

- Qt coding style, four spaces, C++20. The code has to build with Qt 6.8 and newer versions.
- Core uses Qt Core only. Components use the contract only. `tests/check_layers.py`
  checks both.
- No Qt private headers and no commercial Qt modules.
- Text and URLs from an agent are data. They must not reach anything that runs or
  loads code.
- Fix bugs together with a test.
- `third_party/a2ui` is a submodule with a fixed commit. Don't change files in it or
  relax conformance cases. If a case looks wrong, report it
  [upstream](https://github.com/a2ui-project/a2ui/issues).
- Commit messages: one line in the imperative, no period.

Contributions are licensed under [Apache-2.0](LICENSE).
