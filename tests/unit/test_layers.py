# SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
# SPDX-License-Identifier: Apache-2.0

import importlib.util
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

sys.dont_write_bytecode = True

SCRIPT = Path(__file__).resolve().parents[1] / 'check_layers.py'
spec = importlib.util.spec_from_file_location('layers', SCRIPT)
layers = importlib.util.module_from_spec(spec)
spec.loader.exec_module(layers)


class LayerTests(unittest.TestCase):
    def test_negative_rules(self):
        examples = [
            ('core/bad.cpp', '#include <QtGui/QColor>'),
            ('core/bad.cpp', '#include <QQuickItem>'),
            ('core/bad.cpp', '#include <qguiapplication.h>'),
            ('core/datamodel/bad.h', 'class Bad : public QObject {};'),
            ('core/expressions/bad.h', 'Q_OBJECT'),
            ('core/catalog/bad.h', '#include <QtCore/QObject>'),
            ('core/validation/bad.h', 'QObject *bad;'),
            ('quick/bad.cpp', '#include <core/datamodel/store.h>'),
            ('quick/bad.cpp', '#include "../core/expressions/parser.h"'),
            ('transport/bad.cpp', '#include <QtCore/private/qobject_p.h>'),
            ('quick/surface/bad.qml', 'import "../catalog/basic"'),
            ('quick/nodes/bad.cpp', '#include "../catalog/basic/text.h"'),
            ('quick/catalog/data/Bad.qml', 'import A2UI'),
            ('quick/catalog/data/Bad.qml', 'import QtGraphs'),
            ('quick/catalog/data/Bad.qml', 'import QtCharts'),
            ('quick/catalog/data/Bad.qml', 'import A2UI.Basic'),
            ('quick/catalog/data/Bad.qml', 'import QtQml.Models'),
            ('quick/catalog/data/bad.cpp', '#include <quick/registry/a2uidatacatalog.h>'),
            ('quick/nodes/bad.qml', 'import QtGraphs'),
            ('quick/catalog/data/graphs/Bad.qml', 'import QtCharts'),
            ('quick/binding/bad.qml', 'import A2UI.Data'),
            ('quick/surface/bad.qml', 'import A2UI.Data'),
            ('quick/nodes/bad.cpp', '#include "../catalog/data/chartgeometry.h"'),
            ('quick/catalog/basic/Bad.qml', 'import A2UI'),
            ('quick/catalog/basic/Bad.qml', 'import "../../surface"'),
            ('quick/catalog/basic/bad.cpp', '#include <core/version.h>'),
            ('quick/catalog/basic/bad.cpp', '#include <quick/registry/catalog.h>'),
        ]
        for path, code in examples:
            with self.subTest(path=path, code=code), tempfile.TemporaryDirectory() as tmp:
                root = Path(tmp)
                target = root / 'src' / path
                target.parent.mkdir(parents=True)
                target.write_text(code)
                self.assertTrue(layers.check(root), code)
                result = subprocess.run([sys.executable, str(SCRIPT), '--root', tmp], capture_output=True)
                self.assertNotEqual(result.returncode, 0)

    def test_permitted_contract_and_comments(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            path = root / 'src/quick/catalog/basic/Good.qml'
            path.parent.mkdir(parents=True)
            path.write_text('import QtQuick\nimport A2UI.Contract\nimport "../../contract"\n// import A2UI\n')
            (path.parent / 'good.cpp').write_text('#include <QString>\n#include "../../contract/node.h"\n')
            self.assertEqual(layers.check(root), [])


if __name__ == '__main__':
    unittest.main()
