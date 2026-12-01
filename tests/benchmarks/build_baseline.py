# SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
# SPDX-License-Identifier: Apache-2.0

"""Generate or build the explicit test-only reference Core target.

The frozen comparator supplies the old validator and regex implementation.
Only namespace and resource-loader adapters are undone. Neither the production
target nor any project checks are replaced. Requires A2UI_SCHEMA_CROSSCHECK=ON.
"""

import argparse
from pathlib import Path
import subprocess

parser = argparse.ArgumentParser()
parser.add_argument("--build", type=Path, default=Path("build-qv"))
parser.add_argument("--generate-only", action="store_true")
args = parser.parse_args()
repo = Path(__file__).resolve().parents[2]
build = args.build.resolve()
work = build / "baseline-sources"
work.mkdir(parents=True, exist_ok=True)
source = (repo / "tests/unit/validation/jsoncons_schema.cpp").read_text()
source = source.replace(
    '#include "jsoncons_schema.h"', "#include <core/validation/schema.h>"
)
source = source.replace("namespace a2ui::crosscheck {", "namespace a2ui {")
start = source.index("QByteArray SchemaRegistry::bundledBytes")
end = source.index("SchemaRegistry SchemaRegistry::bundled()", start)
source = source[:start] + """QByteArray SchemaRegistry::bundledBytes(QStringView name)
{
    initializeBaselineSchemas();
    QString path = QStringLiteral(":/a2ui/schemas/specification/v1_0/json/") + name.toString();
    if (name == QLatin1String("catalog.json"))
        path = QStringLiteral(":/a2ui/schemas/catalogs/basic/v1/catalog.json");
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        throw A2uiCatalogError(QStringLiteral("Unknown bundled schema"));
    return file.readAll();
}
""" + source[end:]
source = source.replace(
    "namespace a2ui {",
    """static void initializeBaselineSchemas()
{
    static const bool initialized = [] { Q_INIT_RESOURCE(a2ui_schemas); return true; }();
    Q_UNUSED(initialized);
}
namespace a2ui {""",
    1,
)
(work / "schema.cpp").write_text(source)
regex = (repo / "tests/unit/validation/jsoncons_regex.cpp").read_text()
(work / "regex.cpp").write_text(
    regex.replace("namespace a2ui::crosscheck {", "namespace a2ui {")
)
if not args.generate_only:
    subprocess.run(
        ["cmake", "--build", str(build), "--target",
         "a2ui-jsoncons-reference-core", "-j", "2"],
        check=True,
    )
    print(build / "tests/benchmarks/reference/libA2uiCore.dylib")
