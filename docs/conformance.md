# Conformance tests

The conformance cases of the pinned A2UI checkout run unchanged, in two runners:
`qt-core` without a UI, and `qt-quick` with mounted Qt Quick views, including the
upstream end-to-end scenarios.

The upstream pin is `a2ui-project/a2ui@53a931343970b374ee4a213ef036282afd5f27b4`
(2026-12-04). The v1.0 specification and Basic Catalog are unchanged from the
previous pin, `36725eee042da90c526f469f94246f96e16fdc35`.

| Runner | Passed | Known failures | Skipped |
|---|---:|---:|---:|
| `qt-core` | 650 | 9 | 271 |
| `qt-quick` | 40 | 0 | 20 |

These are the default counts. Skipped cases are for older protocol versions,
for catalog export, for the three timing cases, or belong to the other runner.
The timing cases are recorded as skipped with a reason, so the checker still
sees all 930 Core cases. With timing enabled they run separately, and the Core
counts become 653 passed, 9 known failures and 268 skipped. Quick records 52
adapter-corpus cases (36 passed, 16 skipped) and 8 e2e-corpus cases (4 passed,
4 skipped).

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

To check the Quick runner's e2e records as well as its adapter records:

```sh
build/uv/checker-venv/bin/python third_party/a2ui/conformance/scripts/check_executed_cases.py \
  --manifest-dir build/manifest --harness qt-quick --corpus e2e
```

`check-conformance.sh` also runs upstream's coverage checker on the result. The
build converts the YAML suites to JSON with `tools/conformance/yaml2json.py`; all
output stays in the build directory. The end-to-end scenarios are described in
[tests/e2e](../tests/e2e/README.md).

Timing tests are disabled by default. On an idle machine, configure a Release
build with `cmake -S . -B build-timing -G Ninja -DCMAKE_BUILD_TYPE=Release -DA2UI_TIMING_TESTS=ON`,
build it with `cmake --build build-timing --target tst-conformance-core`, and run
`ctest --test-dir build-timing -R '^conformance-scaling$' -V`. The timing runner
runs serially and writes `qt-core-scaling.jsonl`; it compares medians from five
alternating measurements after a warmup at each size. RelWithDebInfo is also
accepted; other build types are refused.

Each run writes `build/qt-core-scope.md` and `build/qt-quick-scope.md` with the
results per suite. Permanent scope exclusions are checked against
`tests/conformance/scope_expectations.json`; default timing skips are reported
separately. A case listed as a known failure that starts to pass is reported as
an error.
