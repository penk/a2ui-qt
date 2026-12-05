<!-- SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io> -->
<!-- SPDX-License-Identifier: Apache-2.0 -->

These synthetic fixtures describe the two supported wire revisions. They are
hand-authored test data, not captured SDK output. Live interoperability is
reported separately. No fixture grants authority or causes resource hydration.

The `python-2.3.0` and `python-1.30.0` subdirectories contain separately
identified live captures, with normalized response IDs. Their READMEs record
provenance; the top-level result fixtures remain synthetic.

`shaping-golden.json` ports the upstream function expectations without accepting
its legacy surface syntax; its metadata identifies the source. It also checks
modern raw scalar/null results. `sdk/` contains the pinned-peer workflow captures
and their source manifest, refreshed by `agents/capture.py`. Adversarial changes
are authored in `tst_captured.cpp` and never labelled as SDK output. JSON and SSE
keep their original formats; `.license` files carry their SPDX declarations.
