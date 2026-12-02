# Data components

Use the optional Data catalog for charts, tables, layouts and status displays.
Data components use the same contract as Basic. Set their palette, font and
Controls style in the host application; see [host appearance](theming.md).

Build with `A2UI_WITH_DATA=ON` (the default), request the installed `Data`
component and link `A2ui::Data`:

```cmake
find_package(A2ui REQUIRED COMPONENTS Data)
target_link_libraries(app PRIVATE A2ui::Data)
```

```cpp
#include <quick/registry/a2uidatacatalog.h>

auto data = a2ui::quick::A2uiDataCatalog::createCatalog(&engine);
a2ui::MessageProcessor processor({data});
```

You can also pass an `ImplementationRegistry &` to `createCatalog`. Register
the catalog before mounting a surface. Both overloads keep compatible host
replacements and reject conflicting schemas without changing the registry.
Use catalog ID `urn:a2ui-qt:data:1`, or `@catalogId` on a component to mix Data
and Basic on one surface. To replace a component, register it through the
catalog API. The implementation QML types are internal.

## Charts

| Component | Properties |
|---|---|
| `LineChart` | `series`, `axis`, `title`, `legend` |
| `BarChart` | Same, plus `horizontal` and `stacked` |
| `PieChart` | `values`, `donut`, `title`, `legend` |
| `Sparkline` | Same data as LineChart, without axes or legend |

`series` is an array of `{ "name": "Meter", "points": [{ "x": 1, "y": 12 }] }`.
Supply the array as a literal or a DynamicValue binding such as
`{"@path":"/meters"}`. Bound data updates redraw the chart without replacing it.
`axis` is `number` (the line default), `date` (ISO 8601 strings), or `category`
(text; the bar default). Values of `y` may be null; this breaks a line.
Pies start at 12 o'clock and run clockwise. Plots reserve space around points
and bars. Series keep their input order. Category positions follow first occurrence.
Bars align matching x values and leave absent values empty. Positive and
negative stacks accumulate independently. `values` for a pie is an array of
`{"label":"Used","value":36}`. Pie values must be nonnegative.

Charts accept at most 8 series and 4096 points in total; pies accept 256 slices.
Invalid or empty data shows a message. Duplicate names, duplicate x values
within a series, nonfinite numbers, invalid dates and overflowing stacks count
as invalid data; charts reject the input rather than drop points. You can use
zeros, equal values and single points. Values and ticks use the host locale.
Date ticks align to UTC time intervals or calendar month boundaries; labels
use the local time zone. Labels are omitted when they would overlap; the first
and last data points need not have ticks. Subsecond ranges include milliseconds.

Hover near a point for its value. Tab focuses the chart; arrows, Home and End
move between points in series order. Screen readers can read the chart size
and each point's series, axis value and value. Numbered legends and alternating
circle and square markers distinguish series alongside color. Set the host's
layout direction for right-to-left layouts. Tooltips follow the chart's font
and palette.

The default backend draws with Qt Quick Shapes and items and supports the
software renderer. Neither backend uses Qt Charts.

## Qt Graphs backend

`A2UI_WITH_GRAPHS=ON` builds a separate `A2UI.Data.Graphs` module when Qt Graphs
is found. It is off by default. Binaries using this backend fall under GPLv3
unless a commercial Qt license is used. Data itself has no Qt Graphs dependency.

```cmake
find_package(A2ui REQUIRED COMPONENTS DataGraphs)
target_link_libraries(app PRIVATE A2ui::DataGraphs)
```

```cpp
#include <quick/registry/a2uidatagraphs.h>
a2ui::quick::registerDataGraphs(&engine);
```

Call `registerDataGraphs` once per engine, before mounting surfaces. Charts
keep the same properties, data validation, axes, legends, keyboard controls and
accessible descriptions. Slice outlines can differ between backends; neither
backend exposes pan or zoom.

Qt Graphs 6.8.2 on Linux needs an OpenGL context during initialization, even
with software rendering. Use the default backend for headless windows without
that context. See [dependencies](dependencies.md#qt-graphs) for its known leaks.

## Table

`columns` is an array of `{key,title,type,alignment,width}`. Type is `text`,
`number`, `date` or `boolean`; alignment is `start`, `center` or `end`.
Numeric cells default to end alignment. Width hints are logical pixels from
40 to 2000. Drag header borders to resize; click a heading to sort, and click
again to reverse the order. The header stays above the vertically scrolling
rows. Narrow tables scroll horizontally.

`rows` is a DynamicValue array of objects. `rowKey` names a stable text or
number key (default `id`). Keys must be unique and present. The table refuses
more than 100000 rows or 64 columns and displays the reason. TableView creates
visible cells and reuses them as you scroll. Row keys preserve identity,
selection and the top visible row during sorting and data updates. Changing
columns rebuilds the column structure. The host's message and data limits can
impose a lower row cap; use `ProcessorOptions::limits` to configure them.

`filter: true` shows a text filter across formatted cells. `selectable: true`
enables selection; bind `selected` to the row key with `{"@path":"/selected"}`.
Only user selection writes that property. Arrow keys, Home, End and Space
select rows. Double-click or Return invokes optional `rowAction` synchronously,
with the row key in `metadata.extensions.rowKey`. Model updates never invoke actions.
Cells display plain text and elide long values. Screen readers and hover
tooltips have the full text. Dates and numbers use `Qt.locale()`.

## Layout and status

`Grid` takes ordinary `children`, `minimumWidth` (200), `maximumColumns` (4)
and `gap` (8). It reduces the column count as available width shrinks.
`Stack` takes ordinary `children`, `direction` (`row` or `column`), `gap` (8),
`align`, `justify` and `wrap`. Insert or move children through the normal child
list to keep their views. Both layouts follow the component contract's margins
and minimum widths. Stack distributes extra space by child weight. Grid uses
the greatest child weight in each column to distribute extra column width.
Set `weight` to a number or binding on any Data component. Positive weights
share spare space. In a wrapping Stack, `align` and `justify` apply within each
row or column.

`Progress` takes `value` (0), `maximum` (100), `circular` (false),
`indeterminate` (false) and `label`. Values outside the range display at the
nearest bound.

`Stat` takes a literal or bound `value`, `label` and optional numeric `trend`.
An arrow and accessible text describe the trend direction alongside its value.

Run the six examples with:

```sh
./build/tools/a2ui-viewer/a2ui-viewer --examples examples/data \
  --dark
```

The viewer opens the first example in that directory. Use `--replay` to choose
one, `--viewport Phone` for the phone width, and `--graphs` for Qt Graphs when
built with `A2UI_WITH_GRAPHS=ON`. The Appearance selector switches light and dark
palettes live.
