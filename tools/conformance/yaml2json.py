# SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
# SPDX-License-Identifier: Apache-2.0

# /// script
# requires-python = ">=3.10"
# dependencies = ["PyYAML==6.0.3"]
# ///
"""Convert read-only upstream fixtures, using exactly PyYAML safe_load semantics.

JSON cannot encode timestamps, non-string map keys, non-finite numbers or cycles:
reject these rather than changing their meaning. Aliases are expanded as JSON
values (identity is not part of the fixture contract). Keep insertion order.
Potential Qt losses are reported by JSON pointer, without rounding the JSON.
"""
from __future__ import annotations

import argparse
import json
import math
from pathlib import Path
import sys

import yaml


def inspect_value(value, where="", active=None, findings=None):
    active = set() if active is None else active
    findings = [] if findings is None else findings
    if isinstance(value, (dict, list)):
        if id(value) in active:
            raise ValueError(f"{where}: cyclic YAML alias is not JSON")
        active.add(id(value))
        items = value.items() if isinstance(value, dict) else enumerate(value)
        for key, child in items:
            if isinstance(value, dict) and not isinstance(key, str):
                raise ValueError(f"{where}: non-string key {key!r} is not JSON")
            segment = str(key).replace("~", "~0").replace("/", "~1")
            if isinstance(key, str):
                inspect_value(key, where + "/<key>", active, findings)
            inspect_value(child, where + "/" + segment, active, findings)
        active.remove(id(value))
    elif isinstance(value, str):
        if any(0xD800 <= ord(c) <= 0xDFFF for c in value):
            findings.append({"path": where, "kind": "surrogate", "detail": "UTF-16 surrogate code unit; Qt UTF-8 round-trip may lose it"})
    elif type(value) is int:
        if abs(value) > 2**53:
            findings.append({"path": where, "kind": "large-integer", "detail": str(value)})
    elif type(value) is float:
        if not math.isfinite(value):
            raise ValueError(f"{where}: NaN/infinity is not JSON")
        if value.is_integer():
            findings.append({"path": where, "kind": "integral-float", "detail": repr(value) + "; QJsonDocument does not retain float vs int spelling"})
    elif value is not None and type(value) is not bool:
        raise ValueError(f"{where}: {type(value).__name__} from safe_load is not JSON")
    return findings


def extract_cases(data):
    """Same name/id precedence and truthiness as check_executed_cases.py."""
    if isinstance(data, list):
        candidates = [(i, item.get("name")) for i, item in enumerate(data) if isinstance(item, dict)]
    elif isinstance(data, dict) and isinstance(data.get("tests"), list):
        candidates = [(i, item.get("id") or item.get("name")) for i, item in enumerate(data["tests"]) if isinstance(item, dict)]
    else:
        raise ValueError("Unsupported suite YAML structure")
    result = [{"ordinal": i, "id": str(case_id)} for i, case_id in candidates if case_id]
    if not result:
        raise ValueError("Empty suite")
    ids = [row["id"] for row in result]
    if len(ids) != len(set(ids)):
        raise ValueError("Duplicate case identifier")
    # Unlike the checker, never silently drop a malformed case.
    cases = data if isinstance(data, list) else data["tests"]
    if len(result) != len(cases):
        raise ValueError("Case missing name/id")
    return result


def write_json(path, data):
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(json.dumps(data, ensure_ascii=True, allow_nan=False, indent=2) + "\n", encoding="utf-8")


def convert(root, output, quarantine_non_json=False):
    spec = json.loads((root / "manifest_corpora.json").read_text())
    corpora = {}
    for corpus in ("core", "adapter", "e2e"):
        if corpus == "e2e" and corpus not in spec:
            continue
        suites = set()
        for pattern in spec[corpus]["include"]:
            matches = [p for p in sorted(root.glob(pattern)) if p.is_file()]
            if not matches:
                raise ValueError(f"{corpus}: pattern matched nothing: {pattern}")
            suites.update(p.relative_to(root).as_posix() for p in matches)
        corpora[corpus] = sorted(suites)
    suites = set().union(*map(set, corpora.values()))
    inputs = {root / name for name in suites}
    inputs.update(p for p in (root / "test_data").rglob("*") if p.suffix in (".yaml", ".yml"))
    index = {"corpora": corpora, "suites": []}
    report = []
    outputs = set()
    for source in sorted(inputs):
        rel = source.relative_to(root).as_posix()
        source_text = source.read_text(encoding="utf-8")
        data = yaml.safe_load(source_text)
        descriptors = extract_cases(data) if rel in suites else None
        findings = []
        original = None
        if descriptors is not None and quarantine_non_json:
            cases = data if isinstance(data, list) else data["tests"]
            for descriptor in descriptors:
                ordinal = descriptor["ordinal"]
                try:
                    inspect_value(cases[ordinal], f"/{ordinal}", findings=findings)
                except ValueError as error:
                    # Refuse conversion of the whole case; NEVER replace an
                    # individual NaN/date/key with a plausible JSON value.
                    descriptor["conversionError"] = str(error)
                    original = output / rel
                    cases[ordinal] = {"$unconvertedYamlCase": {"source": rel, "ordinal": ordinal}}
                    findings.append({"path": f"/{ordinal}", "kind": "quarantined-non-json-case", "detail": str(error)})
        else:
            inspect_value(data, findings=findings)
        report.extend({"file": rel, **finding} for finding in findings)
        target = output / Path(rel).with_suffix(".json")
        if target in outputs:
            raise ValueError(f"Output collision: {target}")
        outputs.add(target)
        write_json(target, data)
        if original is not None:
            original.parent.mkdir(parents=True, exist_ok=True)
            original.write_text(source_text, encoding="utf-8")
            outputs.add(original)
        if descriptors is not None:
            index["suites"].append({"suite": rel, "json": target.relative_to(output).as_posix(), "cases": descriptors})
    # Live-only renderer/agent pairs are fixtures, not manifest corpus suites.
    for source in sorted((root.parent / "e2e/web/scenarios").glob("*.yaml")):
        data = yaml.safe_load(source.read_text(encoding="utf-8"))
        findings = inspect_value(data)
        report.extend({"file": "../e2e/web/scenarios/" + source.name, **finding} for finding in findings)
        target = output / "live" / source.with_suffix(".json").name
        outputs.add(target)
        write_json(target, data)
    # Audit JSON fixtures as well; malformed-input fixtures remain untouched.
    for source in sorted((root / "test_data").rglob("*.json")):
        rel = source.relative_to(root).as_posix()
        try:
            data = json.loads(source.read_text(encoding="utf-8"), parse_constant=lambda s: (_ for _ in ()).throw(ValueError(s)))
            report.extend({"file": rel, **finding} for finding in inspect_value(data))
        except (ValueError, UnicodeError) as error:
            report.append({"file": rel, "kind": "invalid-json-fixture", "detail": str(error)})
    # Remove only converter-owned stale outputs after a successful conversion.
    previous = output / "outputs.json"
    if previous.exists():
        for rel in json.loads(previous.read_text()):
            stale = output / rel
            if stale not in outputs and stale.is_relative_to(output) and ".." not in Path(rel).parts:
                stale.unlink(missing_ok=True)
    write_json(output / "fidelity-report.json", report)
    write_json(output / "index.json", index)
    write_json(previous, sorted(p.relative_to(output).as_posix() for p in outputs))
    counts = {c: sum(len(s["cases"]) for s in index["suites"] if s["suite"] in paths) for c, paths in corpora.items()}
    print(f"Converted {len(inputs)} YAML files; cases {counts}; fidelity findings: {len(report)} (see {output / 'fidelity-report.json'})")


def main():
    parser = argparse.ArgumentParser(__doc__)
    parser.add_argument("--source", type=Path, required=True)
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--quarantine-non-json", action="store_true", help="M0 only: refuse non-JSON cases individually, preserve original YAML and index the conversion error")
    args = parser.parse_args()
    try:
        convert(args.source.resolve(), args.output.resolve(), args.quarantine_non_json)
    except (ValueError, yaml.YAMLError) as error:
        print(f"yaml2json: {error}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
