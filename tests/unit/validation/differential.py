# SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
# SPDX-License-Identifier: Apache-2.0

# /// script
# requires-python = ">=3.10"
# dependencies = ["PyYAML==6.0.3", "jsonschema[format]==4.26.0", "regex==2026.11.25"]
# ///
"""Compare both backends and Python; retain every result.
The unknown-extension mutation is a standard $comment in this closed profile.
"""

import random, json, copy, time, sys, collections, signal
from pathlib import Path
from urllib.parse import urljoin
import argparse, hashlib, importlib.metadata, subprocess

parser = argparse.ArgumentParser()
parser.add_argument("--build", type=Path, default=Path("build-qv"))
parser.add_argument("--pairs", type=int, default=55000)
args = parser.parse_args()
BUILD = args.build.resolve()
OUTPUT = BUILD / "differential"
OUTPUT.mkdir(parents=True, exist_ok=True)


class Runner:
    def __init__(self, backend="qt"):
        executable = "schema-runner" if backend == "qt" else "jsoncons-runner"
        self.error = open(OUTPUT / (backend + "-fuzz-stderr.log"), "w")
        self.p = subprocess.Popen(
            [str(BUILD / "tests/unit/validation" / executable)],
            stdin=subprocess.PIPE,
            stdout=subprocess.PIPE,
            stderr=self.error,
            text=True,
        )

    def query(self, query):
        self.p.stdin.write(json.dumps(query, ensure_ascii=True) + "\n")
        self.p.stdin.flush()
        line = self.p.stdout.readline()
        if not line:
            raise RuntimeError("runner stopped: " + str(self.p.poll()))
        return json.loads(line)

    def close(self):
        self.p.stdin.close()
        if self.p.wait() != 0:
            raise RuntimeError("runner failed")
        self.error.close()


from referencing import Resource
from referencing.jsonschema import DRAFT202012

sys.path.insert(0, str(Path(__file__).resolve().parent))
from regenerate_agreement import Reference, registry as refregistry
import agreement_inputs as ai

SEED = 20261130
rng = random.Random(SEED)
docs, catalogs, queries = ai.inputs()
basic = docs["catalog.json"]
reg = {}
for k, v in docs.items():
    if "/" in k:
        continue
    reg[k] = v
    for base in [
        "https://a2ui.org/specification/v1_0/",
        "https://a2ui.org/specification/v1_0/json/",
        "https://a2ui.org/specification/v1_0/catalogs/basic/",
        "https://spike.invalid/",
        "https://a2ui.invalid/",
    ]:
        reg[base + k] = v
preg = refregistry(docs, basic)
MAPS = {"$defs", "properties", "patternProperties", "dependentSchemas", "definitions"}
SINGLE = {
    "items",
    "additionalProperties",
    "unevaluatedProperties",
    "contains",
    "propertyNames",
    "not",
    "if",
    "then",
    "else",
    "unevaluatedItems",
}
ARRAY = {"allOf", "anyOf", "oneOf", "prefixItems"}
fragments = []


def collect(v, base):
    if not isinstance(v, dict):
        return
    if "$id" in v:
        base = urljoin(base, v["$id"])

    def absolute(x):
        if isinstance(x, dict):
            return {
                k: (urljoin(base, y) if k in {"$ref", "$dynamicRef"} else absolute(y))
                for k, y in x.items()
            }
        if isinstance(x, list):
            return [absolute(y) for y in x]
        return x

    if "$schema" not in v and "$id" not in v:
        fragments.append(absolute(v))
    for k, x in v.items():
        if k in MAPS:
            for c in x.values():
                collect(c, base)
        elif k in SINGLE:
            collect(x, base)
        elif k in ARRAY:
            for c in x:
                collect(c, base)


for k, v in docs.items():
    if "/" not in k:
        collect(v, v.get("$id", "https://spike.invalid/" + k))
        for kind in ["components", "functions"]:
            for c in v.get(kind, {}).values():
                collect(c, v["$id"])
values = [
    1.0000000000001,
    0.30000000000000004,
    9007199254740992,
    9007199254740993,
    None,
    False,
    True,
    -3,
    -1,
    0,
    0.1,
    0.3,
    1,
    1.0,
    2,
    3,
    4,
    10,
    "",
    "a",
    "x",
    "hello",
    "𝑥Label",
    "é",
    "\ufeff",
    "\n",
    [],
    {},
    [1, 2],
    {"a": 1},
    {"x": "a"},
    [True, 1],
    {"n": None},
]


def instance(d=0):
    if d > 2 or rng.random() < 0.6:
        return copy.deepcopy(rng.choice(values))
    if rng.random() < 0.5:
        return [instance(d + 1) for _ in range(rng.randrange(4))]
    return {
        k: instance(d + 1)
        for k in rng.sample(["a", "b", "x", "n", "@call", "args"], rng.randrange(4))
    }


anchorSerial = 0


def schema(d=0):
    global anchorSerial
    if d > 2:
        return rng.choice(
            [
                True,
                False,
                {
                    "type": rng.choice(
                        ["string", "integer", "object", "array", "boolean", "null"]
                    )
                },
            ]
        )
    s = {}
    for _ in range(rng.randrange(1, 5)):
        k = rng.choice(
            [
                "type",
                "const",
                "enum",
                "pattern",
                "properties",
                "patternProperties",
                "additionalProperties",
                "unevaluatedProperties",
                "required",
                "dependentRequired",
                "dependentSchemas",
                "items",
                "prefixItems",
                "contains",
                "uniqueItems",
                "minItems",
                "maxItems",
                "minProperties",
                "maxProperties",
                "minLength",
                "maxLength",
                "minimum",
                "maximum",
                "exclusiveMinimum",
                "exclusiveMaximum",
                "multipleOf",
                "propertyNames",
                "allOf",
                "anyOf",
                "oneOf",
                "not",
                "if",
                "then",
                "else",
                "unevaluatedItems",
                "$ref",
                "$anchor",
            ]
        )
        if k == "type":
            s[k] = rng.choice(
                [
                    "object",
                    "array",
                    "integer",
                    "number",
                    "string",
                    "boolean",
                    "null",
                    ["null", "string"],
                ]
            )
        elif k == "const":
            s[k] = instance(3)
        elif k == "enum":
            s[k] = rng.sample(values, rng.randrange(1, 5))
        elif k == "pattern":
            s[k] = rng.choice(
                ["a", "^a$", "^[a-z]+$", "^\\w+$", "\\p{L}", "^.$", "^\\s$", "^\\d+$"]
            )
        elif k in {"properties", "patternProperties", "dependentSchemas"}:
            s[k] = {
                n: schema(d + 1)
                for n in rng.sample(
                    ["a", "b", "x"] if k != "patternProperties" else ["a", "^b", ".*"],
                    rng.randrange(3),
                )
            }
        elif k == "required":
            s[k] = rng.sample(["a", "b", "x"], rng.randrange(4))
        elif k == "dependentRequired":
            s[k] = {"a": rng.sample(["a", "b", "x"], rng.randrange(4))}
        elif k in ARRAY:
            s[k] = [schema(d + 1) for _ in range(rng.randrange(1, 4))]
        elif k in SINGLE:
            s[k] = schema(d + 1)
        elif k == "uniqueItems":
            s[k] = rng.choice([True, False])
        elif k == "multipleOf":
            s[k] = rng.choice([0.1, 0.2, 0.3, 1, 2, 3])
        elif k in {"minimum", "maximum", "exclusiveMinimum", "exclusiveMaximum"}:
            s[k] = rng.choice([-1, 0, 0.1, 1, 3])
        elif k == "$ref":
            s.setdefault("$defs", {})["target"] = schema(d + 1)
            anchorSerial += 1
            s["$id"] = "https://fuzz.invalid/r" + str(anchorSerial)
            s[k] = s["$id"] + "#/$defs/target"
        elif k == "$anchor":
            anchorSerial += 1
            s[k] = "local" + str(anchorSerial)
        else:
            s[k] = rng.randrange(4)
    if "contains" in s:
        if rng.random() < 0.5:
            s["minContains"] = rng.randrange(3)
        if rng.random() < 0.5:
            s["maxContains"] = rng.randrange(4)
    return s


def timeout(a, b):
    raise TimeoutError("Python 0.25s wall cap")


signal.signal(signal.SIGALRM, timeout)
import os

(OUTPUT / "fuzz.pid").write_text(str(os.getpid()))
N = args.pairs
qt = Runner()
jc = Runner("jsoncons")
counts = collections.Counter()
disagreements = []
refusals = []
start = time.monotonic()
with open(OUTPUT / "fuzz-results.jsonl", "w") as f:
    for i in range(N):
        spec = i % 5 == 0
        if spec:
            s = copy.deepcopy(rng.choice(fragments))
            k = rng.choice(
                [
                    "minLength",
                    "maxLength",
                    "minProperties",
                    "maxProperties",
                    "minItems",
                    "maxItems",
                    "minimum",
                    "maximum",
                    "unevaluatedProperties",
                    "allOf",
                    "anyOf",
                    "not",
                    "required",
                ]
            )
            if k in {"unevaluatedProperties", "not"}:
                s[k] = rng.choice([True, False, {"type": "string"}])
            elif k in {"allOf", "anyOf"}:
                s[k] = [schema(2), schema(2)]
            elif k == "required":
                s[k] = rng.sample(["a", "b", "x"], rng.randrange(4))
            else:
                s[k] = rng.randrange(4)
        else:
            s = schema()
        if i % 19 == 0:
            s = {
                "$id": "https://fuzz.invalid/tree",
                "$dynamicAnchor": "node",
                "$ref": "#/$defs/base",
                "unevaluatedProperties": rng.choice([True, False]),
                "$defs": {
                    "base": {
                        "$dynamicAnchor": "base",
                        "type": "object",
                        "properties": {"a": {"$dynamicRef": "#node"}, "x": schema(2)},
                    }
                },
            }
        if i % 23 == 0:
            s["$comment"] = (
                "Supported annotation mutation; fail-closed unknown keywords are tested separately."
            )
        if i % 29 == 0:
            s["$defs"] = {
                **s.get("$defs", {}),
                "anchored": {
                    "$anchor": "targetAnchor",
                    "type": rng.choice(["string", "object", "integer"]),
                },
            }
            s["$ref"] = "#targetAnchor"
        x = instance()
        q = {"schema": s, "instance": x}
        if spec:
            q["registry"] = reg
        a = qt.query(q)
        b = jc.query(q)
        try:
            signal.setitimer(signal.ITIMER_REAL, 0.25)
            py = {
                "valid": Reference(
                    s,
                    registry=preg.with_resource(
                        "https://fuzz.invalid/evaluation",
                        Resource.from_contents(s, default_specification=DRAFT202012),
                    ).crawl(),
                ).is_valid(x)
            }
        except Exception as e:
            py = {"refused": type(e).__name__, "error": str(e)}
        finally:
            signal.setitimer(signal.ITIMER_REAL, 0)
        verdicts = [v["valid"] for v in [a, b, py] if "valid" in v]
        disagree = len(set(verdicts)) > 1
        row = {
            "inputSha256": hashlib.sha256(
                json.dumps([s, x], sort_keys=True, ensure_ascii=True).encode()
            ).hexdigest(),
            "i": i,
            "kind": "spec-mutated" if spec else "random",
            "qt": a,
            "jsoncons": b,
            "python": py,
        }
        if disagree:
            row.update(schema=s, instance=x)
            disagreements.append(row)
        if any("refused" in v for v in [a, b, py]):
            row.update(schema=s, instance=x)
            refusals.append(row)
        counts["pairs"] += 1
        counts["spec-mutated" if spec else "random"] += 1
        if len(verdicts) == 3:
            counts["three-verdicts"] += 1
        if disagree:
            counts["disagreements"] += 1
        if any("refused" in v for v in [a, b, py]):
            counts["refused"] += 1
        f.write(json.dumps(row, ensure_ascii=True) + "\n")
        if (i + 1) % 1000 == 0:
            print(
                i + 1,
                dict(counts),
                "seconds",
                round(time.monotonic() - start, 2),
                flush=True,
            )
qt.close()
jc.close()
(OUTPUT / "fuzz-summary.json").write_text(
    json.dumps(
        {
            "seed": SEED,
            "packages": {
                n: importlib.metadata.version(n)
                for n in ["jsonschema", "regex", "referencing", "PyYAML"]
            },
            "counts": dict(counts),
            "seconds": time.monotonic() - start,
            "disagreements": disagreements,
            "refusals": refusals,
        },
        indent=2,
    )
)
print("DONE", dict(counts))

# Recheck the complete composition using exact rational arithmetic over JSON
# decimal representations. This is independent of both C++ arithmetic paths.
from fractions import Fraction
from jsonschema import validators, ValidationError


def exact_multiple(validator, divisor, value, schema):
    if validator.is_type(value, "number") and Fraction(str(value)) % Fraction(
        str(divisor)
    ):
        yield ValidationError("Exact decimal multipleOf failed")


Exact = validators.extend(Reference, {"multipleOf": exact_multiple})
for row in disagreements:
    schema_value = row["schema"]
    resource = Resource.from_contents(schema_value, default_specification=DRAFT202012)
    oracle = Exact(
        schema_value,
        registry=preg.with_resource(
            "https://fuzz.invalid/evaluation", resource
        ).crawl(),
    ).is_valid(row["instance"])
    row["exactDecimalOracle"] = oracle
    row["correctImplementations"] = [
        name
        for name in ["qt", "jsoncons", "python"]
        if row[name].get("valid") == oracle
    ]
    row["reason"] = (
        "Complete schema re-evaluated with rational multipleOf over JSON decimal values."
    )
(OUTPUT / "fuzz-adjudications.json").write_text(json.dumps(disagreements, indent=2))
if refusals or any(
    row["qt"].get("valid") != row["exactDecimalOracle"] for row in disagreements
):
    raise SystemExit("Unresolved differential results; see the output directory")
