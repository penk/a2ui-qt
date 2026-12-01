# SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
# SPDX-License-Identifier: Apache-2.0

import importlib.util
import json
from pathlib import Path
import sys
import tempfile
import unittest

import yaml

sys.dont_write_bytecode = True

SCRIPT = Path(__file__).resolve().parents[2] / 'tools/conformance/yaml2json.py'
spec = importlib.util.spec_from_file_location('converter', SCRIPT)
converter = importlib.util.module_from_spec(spec)
spec.loader.exec_module(converter)


class ConverterTests(unittest.TestCase):
    def test_safe_load_types_order_aliases(self):
        data = yaml.safe_load('b: yes\na: no\noctal: 012\nsexagesimal: 1:20\nx: &x [1, 1.0]\ny: *x\nquoted: "2026-01-01"\n')
        findings = converter.inspect_value(data)
        encoded = json.dumps(data, allow_nan=False)
        restored = json.loads(encoded)
        self.assertEqual(restored, data)
        self.assertEqual(list(restored), list(data))
        self.assertIs(restored['b'], True)
        self.assertIs(restored['a'], False)
        self.assertEqual(restored['octal'], 10)
        self.assertEqual(restored['sexagesimal'], 80)
        self.assertEqual(type(restored['x'][0]), int)
        self.assertEqual(type(restored['x'][1]), float)
        self.assertTrue(any(f['kind'] == 'integral-float' for f in findings))

    def test_unrepresentable_values_fail(self):
        for source in ['d: 2026-01-01', 'd: 2026-01-01T01:02:03Z', 'yes: 1', '1: x', 'x: .nan', 'x: .inf', 'x: -.inf', 'x: &x [*x]', 'x: !!set {a: null}', 'x: !!binary YQ==']:
            with self.subTest(source=source), self.assertRaises(ValueError):
                converter.inspect_value(yaml.safe_load(source))

    def test_qt_fidelity_findings_preserve_source_values(self):
        data = {'integer': 2**63 + 1, 'surrogate': '\ud800', 'float': 1.0, 'negative_zero': -0.0}
        self.assertEqual({f['kind'] for f in converter.inspect_value(data)}, {'large-integer', 'surrogate', 'integral-float'})
        with tempfile.TemporaryDirectory() as tmp:
            target = Path(tmp) / 'fixture.json'
            converter.write_json(target, data)
            self.assertEqual(json.loads(target.read_text())['integer'], 2**63 + 1)
            self.assertIn('1.0', target.read_text())
            self.assertIn('-0.0', target.read_text())

    def test_quarantine_is_explicit_and_preserves_original(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp) / 'upstream'
            (root / 'core').mkdir(parents=True)
            (root / 'test_data').mkdir()
            (root / 'manifest_corpora.json').write_text(json.dumps({'core': {'include': ['core/*.yaml']}, 'adapter': {'include': ['core/suite.yaml']}}))
            original = '- name: non_json\n  args: {value: .nan}\n'
            (root / 'core/suite.yaml').write_text(original)
            with self.assertRaises(ValueError):
                converter.convert(root, Path(tmp) / 'strict')
            output = Path(tmp) / 'quarantine'
            converter.convert(root, output, quarantine_non_json=True)
            self.assertEqual((output / 'core/suite.yaml').read_text(), original)
            index = json.loads((output / 'index.json').read_text())
            self.assertIn('NaN/infinity', index['suites'][0]['cases'][0]['conversionError'])
            self.assertIn('$unconvertedYamlCase', json.loads((output / 'core/suite.json').read_text())[0])

    def test_checker_case_id_precedence(self):
        self.assertEqual(converter.extract_cases([{'name': 'one'}]), [{'ordinal': 0, 'id': 'one'}])
        self.assertEqual(converter.extract_cases({'tests': [{'id': 'id', 'name': 'name'}, {'id': '', 'name': 'fallback'}, {'id': 42}]}), [{'ordinal': 0, 'id': 'id'}, {'ordinal': 1, 'id': 'fallback'}, {'ordinal': 2, 'id': '42'}])
        for data in [[], [{'name': 'x'}, {'name': 'x'}], [{'action': 'missing-name'}]]:
            with self.assertRaises(ValueError):
                converter.extract_cases(data)


if __name__ == '__main__':
    unittest.main()
