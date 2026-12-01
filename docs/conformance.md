# Conformance tests

The conformance cases of the pinned A2UI checkout run unchanged, in two runners:
`qt-core` without a UI, and `qt-quick` with mounted Qt Quick views, including the
upstream end-to-end scenarios.

| Runner | Passed | Known failures | Skipped |
|---|---:|---:|---:|
| `qt-core` | 603 | 9 | 267 |
| `qt-quick` | 40 | 0 | 20 |

Skipped cases are for older protocol versions, for catalog export, for the
scaling suites, or belong to the other runner.

## Known failures

They are listed in `tests/conformance/known_failures.json`.

- Five RPC cases build a function with `requiresUserActivation` and
  `allowedCallers: rendererOrAgent`. The catalog schema only allows
  `rendererOnly` there, so the catalog is refused when it loads.
- One RPC case needs a v0.9 catalog.
- One routing case uses NaN and infinity, which `QJsonValue` can't hold.
- One routing case expects a notification when a value is rewritten with an equal
  value. The alternative case for implementations that don't notify passes.
- One routing case expects event context entries to be evaluated in the order they
  were written. `QJsonObject` sorts its keys.

## Running

You need Python 3.10 or above and [uv](https://docs.astral.sh/uv/) in addition to the build
requirements.

```sh
qt-cmake -B build -G Ninja -DCMAKE_BUILD_TYPE=Debug
cmake --build build
QT_QPA_PLATFORM=offscreen QT_QUICK_CONTROLS_STYLE=Basic ctest --test-dir build
./scripts/check-conformance.sh build
```

`check-conformance.sh` also runs upstream's coverage checker on the result. The
build converts the YAML suites to JSON with `tools/conformance/yaml2json.py`; all
output stays in the build directory. The end-to-end scenarios are described in
[tests/e2e](../tests/e2e/README.md).

Each run writes `build/qt-core-scope.md` and `build/qt-quick-scope.md` with the
results per suite. The number of skipped cases is checked against
`tests/conformance/scope_expectations.json`, so a change there shows up in review.
A case listed as a known failure that starts to pass is reported as an error.
