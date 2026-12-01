# SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
# SPDX-License-Identifier: Apache-2.0

"""Run the real stdio test agent against a scripted peer, in both formats."""
from __future__ import annotations

import asyncio
import json
import os
from pathlib import Path
import sys
import tempfile
import unittest

sys.dont_write_bytecode = True
from a2ui_e2e_agent.scenarios import load_scenarios
from a2ui.core.basic_catalog import BasicCatalog

HERE = Path(__file__).resolve().parent
UPSTREAM = HERE.parents[1] / "third_party/a2ui"
CATALOG = BasicCatalog("1.0").catalog_id
BINDING = "a2ui-qt/1"


def canonical(messages):
    messages = json.loads(json.dumps(messages))
    for message in messages:
        for key in ("createSurface", "updateComponents"):
            if key in message and "components" in message[key]:
                message[key]["components"].sort(key=lambda component: component["id"])
    return messages


class AgentTest(unittest.IsolatedAsyncioTestCase):
    async def frame(self, process):
        line = await asyncio.wait_for(process.stdout.readline(), 10)
        self.assertTrue(line, "Agent closed stdout unexpectedly")
        frame = json.loads(line)
        self.assertEqual(frame["binding"], BINDING)
        self.assertIn(frame["type"], ("hello", "message", "turnEnd"))
        return frame

    async def send(self, process, kind, **fields):
        process.stdin.write((json.dumps({"binding": BINDING, "type": kind,
                                        "metadata": {}, **fields}) + "\n").encode())
        await process.stdin.drain()

    async def run_pair(self, name, format_name):
        scenario = next(s for s in load_scenarios(UPSTREAM / "e2e/web/scenarios") if s.name == name)
        with tempfile.TemporaryDirectory() as directory:
            fifo = Path(directory) / "control"
            os.mkfifo(fifo, 0o600)
            fd = os.open(fifo, os.O_RDWR | os.O_NONBLOCK)
            process = await asyncio.create_subprocess_exec(
                sys.executable, str(HERE / "agent.py"), "--scenario", name,
                "--format", format_name, "--rpc-delay-ms", "10", "--control-fifo", str(fifo),
                stdin=asyncio.subprocess.PIPE, stdout=asyncio.subprocess.PIPE,
                stderr=asyncio.subprocess.PIPE)

            def control(command):
                os.write(fd, (command + "\n").encode())

            try:
                hello = await self.frame(process)
                self.assertEqual(hello["type"], "hello")
                self.assertEqual(hello["metadata"]["a2uiAgentCapabilities"]["1.0"]["supportedCatalogIds"], [CATALOG])
                await self.send(process, "hello", metadata={"a2uiRendererCapabilities": {
                    "1.0": {"supportedCatalogIds": [CATALOG]}}})
                for index, turn in enumerate(scenario.turns):
                    if index:
                        control("next-turn")
                    expected = turn.a2ui_messages
                    actual = []
                    for _ in expected:
                        frame = await self.frame(process)
                        self.assertEqual(frame["type"], "message", "A2UI must precede turnEnd")
                        actual.append(frame["message"])
                    self.assertEqual(canonical(actual), canonical(expected))
                    if name == "agent_functions":
                        calls = [("lookupPrice", {"sku": "sku-100"}, "price-success"),
                                 ("failingLookup", {}, "binding-failure")]
                        for function, args, call_id in calls:
                            await self.send(process, "message", message={"version": "1.0", "callAgentFunction": {
                                "surfaceId": "prices", "functionCallId": call_id,
                                "callFunction": {"@call": function, "catalogId": CATALOG, "args": args}}})
                        control("release-rpc")
                        replies = {}
                        for _ in calls:
                            frame = await self.frame(process)
                            self.assertEqual(frame["type"], "message", "RPC must answer while turnEnd is held")
                            reply = frame["message"]["agentFunctionResponse"]
                            replies[reply["functionCallId"]] = reply
                        self.assertEqual(replies["price-success"]["value"], "$10.00")
                        self.assertNotIn("error", replies["price-success"])
                        self.assertEqual(replies["binding-failure"]["error"]["code"], "EXECUTION_ERROR")
                    control("release-turn")
                    self.assertEqual((await self.frame(process))["type"], "turnEnd")
                if name == "agent_functions":
                    await self.send(process, "message", message={"version": "1.0", "callAgentFunction": {
                        "surfaceId": "prices", "functionCallId": "action-failure",
                        "callFunction": {"@call": "failingLookup", "catalogId": CATALOG, "args": {}}}})
                    reply = (await self.frame(process))["message"]["agentFunctionResponse"]
                    self.assertEqual(reply["functionCallId"], "action-failure")
                    self.assertEqual(reply["error"]["code"], "EXECUTION_ERROR")
                    await self.send(process, "message", message={"version": "1.0", "error": {
                        "code": "EXPRESSION_ERROR", "functionCallId": "action-failure", "message": "Failed"}})
                process.stdin.close()
                await asyncio.wait_for(process.wait(), 10)
                stderr = (await process.stderr.read()).decode()
                self.assertEqual(process.returncode, 0, stderr)
                print(f"{name}/{format_name}: pinned chunks, wire equality, stdio handshake"
                      + (", RPC replies before turnEnd and after turn" if name == "agent_functions" else ", both turns"))
            finally:
                os.close(fd)
                if process.returncode is None:
                    process.kill()
                    await process.wait()

    async def test_agent_functions_direct_json(self):
        await self.run_pair("agent_functions", "direct_json")

    async def test_agent_functions_express(self):
        await self.run_pair("agent_functions", "express")

    async def test_user_activation_direct_json(self):
        await self.run_pair("user_activation", "direct_json")

    async def test_user_activation_express(self):
        await self.run_pair("user_activation", "express")


if __name__ == "__main__":
    unittest.main(verbosity=2)
