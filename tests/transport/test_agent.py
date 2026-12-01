# SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
# SPDX-License-Identifier: Apache-2.0

"""Offline SDK/custom-catalog and simulated model SSE checks (stdlib unittest)."""
import argparse
import asyncio
import importlib.util
import json
import os
from pathlib import Path
import threading
import subprocess
import sys
import tempfile
import socket
import time
from websockets.asyncio.client import connect
import unittest
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

path = Path(__file__).resolve().parents[2] / "samples/agent/agent.py"
spec = importlib.util.spec_from_file_location("sample_agent", path)
agent = importlib.util.module_from_spec(spec)
spec.loader.exec_module(agent)


class SampleAgentTest(unittest.TestCase):
    def session(self):
        session = agent.Conversation(argparse.Namespace(scripted=True))
        custom = {"catalogId": "urn:a2ui-qt:test:unfamiliar", "protocolVersion": "1.0", "components": {
            "UnknownDial": {"type": "object", "properties": {
                "component": {"const": "UnknownDial"},
                "setpoint": {"$ref": "common_types.json#/$defs/DynamicNumber"}}, "required": ["component", "setpoint"]},
            "StatusTile": {"type": "object", "properties": {"component": {"const": "StatusTile"}, "label": {"type": "string"}}, "required": ["component", "label"]}}}
        session.negotiate({"a2uiRendererCapabilities": {"1.0": {
            "supportedCatalogIds": [agent.BASIC.catalog_id, custom["catalogId"]], "inlineCatalogs": [custom]}}})
        return session

    @staticmethod
    def report(surface, kind):
        return {"version": "1.0", "error": {"code": "VALIDATION_FAILED", "surfaceId": surface,
                "message": f"Invalid {kind}"}}

    @staticmethod
    def components(messages):
        return next(item["createSurface"]["components"] for item in messages if "createSurface" in item)

    def test_required_label_and_schema_defaults(self):
        # Guards schema_value's required-label fallback and the negotiator's
        # optional-label omission. SDK parsing in answer() validates the actual
        # emitted custom components, including a required label with no default.
        self.assertEqual(agent.schema_value({"$ref": "common_types.json#/$defs/DynamicString",
                                            "default": "Battery reserve"}, {}, "label"), "Battery reserve")
        session = self.session()
        async def run():
            messages = [item async for item in session.answer(None, {})]
            status = next(item for item in self.components(messages) if item["component"] == "StatusTile")
            self.assertEqual(status["label"], "Label")
        asyncio.run(run())

        custom = {"catalogId": "urn:a2ui-qt:test:label-defaults", "protocolVersion": "1.0", "components": {
            "Battery": {"type": "object", "properties": {
                "component": {"const": "Battery"},
                "label": {"$ref": "common_types.json#/$defs/DynamicString", "default": "Battery reserve"}},
                "required": ["component"]},
            "Climate": {"type": "object", "properties": {
                "component": {"const": "Climate"}, "label": {"type": "string"}}, "required": ["component"]}}}
        defaults = agent.Conversation(argparse.Namespace(scripted=True))
        defaults.negotiate({"a2uiRendererCapabilities": {"1.0": {
            "supportedCatalogIds": [agent.BASIC.catalog_id, custom["catalogId"]], "inlineCatalogs": [custom]}}})
        async def run_defaults():
            messages = [item async for item in defaults.answer(None, {})]
            by_type = {item["component"]: item for item in self.components(messages)}
            self.assertEqual(by_type["Battery"]["label"], "Battery reserve")
            self.assertNotIn("label", by_type["Climate"])
        asyncio.run(run_defaults())

    def test_generic_errors_do_not_reply_or_replace_surface(self):
        session = self.session()
        async def run():
            first = [x async for x in session.answer(None, {})]
            self.assertTrue({"UnknownDial", "StatusTile"} <= {x["component"] for x in self.components(first)})
            original = session.surface
            for surface in (original, "stale-surface"):
                for code in ("VALIDATION_FAILED", "UNKNOWN_COMPONENT_TYPE", "INVALID_STATE"):
                    report = self.report(surface, "component")
                    report["error"]["code"] = code
                    for _ in range(4):
                        self.assertEqual([x async for x in session.answer(report, {})], [])
                    self.assertEqual(session.surface, original)
            metadata = {"a2uiRendererDataModel": {"version": "1.0", "surfaces": {
                original: {"trip": {"destination": "Harbor"}}}}}
            action = {"version": "1.0", "action": {"surfaceId": original, "name": "planTrip"}}
            response = [x async for x in session.answer(action, metadata)]
            self.assertIn("Harbor", response[0]["updateDataModel"]["value"])
            action["action"]["surfaceId"] = "stale-surface"
            self.assertEqual([x async for x in session.answer(action, {})], [])
        asyncio.run(run())

    def test_connection_noise_has_no_tracebacks(self):
        with tempfile.TemporaryDirectory() as temp:
            ready = Path(temp)/"ready"
            process = subprocess.Popen([sys.executable, str(path), "--scripted", "--port", "0", "--ready-file", str(ready)], stdout=subprocess.PIPE, stderr=subprocess.PIPE)
            try:
                deadline=time.monotonic()+15
                while not ready.exists() and time.monotonic()<deadline and process.poll() is None: time.sleep(0.02)
                self.assertTrue(ready.exists(), "agent did not start")
                port=int(ready.read_text())
                for data in (b"", b"GET / HTTP/1.1\r\nUpgrade: websocket\r\n"):
                    with socket.create_connection(("127.0.0.1",port)) as probe:
                        if data: probe.sendall(data)
                async def close_early():
                    async with connect(f"ws://127.0.0.1:{port}") as client:
                        await client.recv()  # Close before replying to binding hello.
                asyncio.run(close_early())
                time.sleep(0.1)
                self.assertIsNone(process.poll())
            finally:
                process.terminate()
                stdout, stderr=process.communicate(timeout=10)
            self.assertEqual(stdout,b"")
            self.assertNotIn("Traceback",stderr.decode())
            self.assertNotIn("opening handshake failed",stderr.decode())

    def test_incremental_model_sse(self):
        observed = []
        message = {"version": "1.0", "createSurface": {"surfaceId": "streamed", "catalogId": agent.BASIC.catalog_id,
                   "sendDataModel": True, "components": [{"id": "root", "component": "Text", "text": {"@path": "/text"}}]}}
        update = {"version": "1.0", "updateDataModel": {"surfaceId": "streamed", "value": {"text": "A pleasant lakeside journey"}}}
        content = "<a2ui-json>" + json.dumps([message, update]) + "</a2ui-json>"
        class Handler(BaseHTTPRequestHandler):
            def do_POST(self):
                observed.append((self.path, json.loads(self.rfile.read(int(self.headers["Content-Length"]))), self.headers.get("Authorization")))
                self.send_response(200)
                self.send_header("Content-Type", "text/event-stream")
                self.end_headers()
                for i in range(0, len(content), 7):
                    event = {"choices": [{"delta": {"content": content[i:i + 7]}}]}
                    self.wfile.write(("data: " + json.dumps(event) + "\n\n").encode())
                    self.wfile.flush()
                self.wfile.write(b"data: [DONE]\n\n")
            def log_message(self, *_): pass
        server = ThreadingHTTPServer(("127.0.0.1", 0), Handler)
        thread = threading.Thread(target=server.serve_forever, daemon=True)
        thread.start()
        args = argparse.Namespace(scripted=False, codex=False, prompt="Make a trip card", model="mock", key_env="A2UI_QT_TEST_UNUSED_KEY",
                                  base_url=f"http://127.0.0.1:{server.server_port}/v1")
        session = agent.Conversation(args)
        session.negotiate({"a2uiRendererCapabilities": {"1.0": {"supportedCatalogIds": [agent.BASIC.catalog_id]}}})
        async def run():
            emitted = [x async for x in session.answer(None, {})]
            updates = [item["updateDataModel"] for item in emitted if "updateDataModel" in item]
            self.assertGreater(len(updates), 1, "SDK should produce progressive data-model text updates")
            self.assertEqual(updates[-1]["value"]["text"], "A pleasant lakeside journey")
            self.assertEqual(session.state.surface_ids, ["streamed"])
        try:
            asyncio.run(run())
            self.assertEqual(observed[0][0], "/v1/chat/completions")
            self.assertTrue(observed[0][1]["stream"])
            self.assertIsNone(observed[0][2])
        finally:
            server.shutdown()
            server.server_close()
            thread.join()

    def test_codex_turn(self):
        """A stand-in codex program: arguments, prompt, failure and timeout."""
        with tempfile.TemporaryDirectory() as temp:
            program, seen = Path(temp, "codex"), Path(temp, "seen")
            program.write_text(f"""#!{sys.executable}
import json, os, sys, time
args = sys.argv[1:]
prompt = sys.stdin.read()
json.dump({{"args": args, "prompt": prompt, "files": os.listdir(args[args.index("-C") + 1])}}, open({str(seen)!r}, "w"))
if "FAIL" in prompt: sys.exit("login required")
if "HANG" in prompt: time.sleep(30)
open(args[args.index("-o") + 1], "w").write("reply text")
""")
            program.chmod(0o755)
            args = argparse.Namespace(model="m", effort="low", timeout=10)

            async def turn(content):
                return [x async for x in agent.codex_chunks(args, "SYSTEM", [{"role": "user", "content": content}])]
            old = os.environ["PATH"]
            os.environ["PATH"] = temp + os.pathsep + old
            try:
                self.assertEqual(asyncio.run(turn("Plan")), ["reply text"])
                call = json.loads(seen.read_text())
                self.assertEqual(call["args"][call["args"].index("-s") + 1], "read-only")
                self.assertEqual(call["files"], [])
                self.assertIn("SYSTEM", call["prompt"])
                self.assertIn("[user]\nPlan", call["prompt"])
                with self.assertRaisesRegex(ValueError, "login required"):
                    asyncio.run(turn("FAIL"))
                args.timeout = 1
                with self.assertRaisesRegex(ValueError, "did not answer"):
                    asyncio.run(turn("HANG"))
            finally:
                os.environ["PATH"] = old


if __name__ == "__main__":
    unittest.main()
