# SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
# SPDX-License-Identifier: Apache-2.0

"""Scripted upstream SDK peer for a2ui-qt/1. No model or remote input hooks.

The optional FIFO is a separate, local test control channel. Protocol stdout
contains only documented binding frames. RPC dispatch never waits for a turn.
"""
from __future__ import annotations

import argparse
import asyncio
import json
import logging
import os
from pathlib import Path
import sys

sys.dont_write_bytecode = True
from a2ui_e2e_agent.functions import build_catalog
from a2ui_e2e_agent.scenarios import load_scenarios
from a2ui.inference_formats import DirectJsonFormatFactory, ExpressFormatFactory
from a2ui.parser import A2uiPart, ErrorPart, to_message_dicts
from a2ui.processor import A2uiGenerator, CatalogConfig
from a2ui.rpc import RendererToAgentMessageProcessor
from a2ui.utils import read_renderer_capabilities

BINDING = "a2ui-qt/1"
UPSTREAM = Path(__file__).resolve().parents[2] / "third_party/a2ui"


def send(kind, **fields):
    print(json.dumps({"binding": BINDING, "type": kind, "metadata": {}, **fields},
                     ensure_ascii=False, separators=(",", ":")), flush=True)


def wire(message):
    return message if isinstance(message, dict) else message.model_dump(by_alias=True, exclude_unset=True)


class Peer:
    def __init__(self, args):
        self.args = args
        self.scenario = next(s for s in load_scenarios(UPSTREAM / "e2e/web/scenarios")
                             if s.name == args.scenario)
        self.catalog = build_catalog("1.0", rpc_delay_ms=args.rpc_delay_ms)
        self.rpc = RendererToAgentMessageProcessor([self.catalog],
                                                   on_error=lambda _: True,
                                                   on_action=lambda _: True)
        self.rpc_release = asyncio.Event()
        self.turn_release = asyncio.Event()
        self.next_turn = asyncio.Queue()
        self.tasks = set()
        if not args.control_fifo:
            self.rpc_release.set()
            self.turn_release.set()

    def spawn(self, coroutine):
        task = asyncio.create_task(coroutine)
        self.tasks.add(task)
        # Keep completed tasks until shutdown so exceptions are observed.
        return task

    def control(self, command):
        if command == "release-rpc":
            self.rpc_release.set()
        elif command == "release-turn":
            self.turn_release.set()
        elif command == "next-turn":
            self.next_turn.put_nowait(True)
        elif command.startswith("reply "):
            # Test a late/foreign RPC envelope over the real negotiated pipe.
            message = json.loads(command.removeprefix("reply "))
            if set(message) != {"version", "agentFunctionResponse"}:
                raise ValueError("Test reply must be an agentFunctionResponse")
            send("message", message=message)
            send("turnEnd")  # Ordered receive barrier for this injected reply.
        else:
            raise ValueError(f"Unknown test control: {command}")

    async def dispatch(self, message):
        # Runs concurrently with replay(), including while turnEnd is held.
        if "callAgentFunction" in message:
            await self.rpc_release.wait()
        result = await self.rpc.process_message(message)
        if not result.handled:
            raise ValueError(f"Unhandled renderer message: {message}")
        for reply in result.replies:
            send("message", message=wire(reply))

    async def replay(self, metadata):
        caps = read_renderer_capabilities(metadata, "1.0")
        if caps is None:
            raise ValueError("Missing renderer capabilities")
        factory = DirectJsonFormatFactory if self.args.format == "direct_json" else ExpressFormatFactory
        processor = A2uiGenerator([CatalogConfig(self.catalog)],
                                 inference_format_factory=factory()).create_processor(caps)
        state = processor.create_state()
        for index, turn in enumerate(self.scenario.turns):
            if index:
                await self.next_turn.get()
            if self.args.control_fifo:
                self.turn_release.clear()
            stream = processor.open_stream(state=state)
            for chunk in turn.chunks_for(self.args.format):
                self.emit(stream.feed(chunk))
                # Yield to the input/RPC tasks between model chunks.
                await asyncio.sleep(0)
            await self.turn_release.wait()
            self.emit(stream.close())
            send("turnEnd")

    @staticmethod
    def emit(parts):
        for part in parts:
            if isinstance(part, ErrorPart):
                raise ValueError(f"SDK rejected scenario: {part}")
            if isinstance(part, A2uiPart):
                for message in to_message_dicts(part.a2ui):
                    send("message", message=message)

    async def run(self):
        loop = asyncio.get_running_loop()
        if self.args.control_fifo:
            fd = os.open(self.args.control_fifo, os.O_RDWR | os.O_NONBLOCK)
            buffer = bytearray()

            def readable():
                buffer.extend(os.read(fd, 4096))
                while b"\n" in buffer:
                    line, _, rest = buffer.partition(b"\n")
                    buffer[:] = rest
                    self.control(line.decode("ascii"))

            loop.add_reader(fd, readable)
        else:
            fd = None
        reader = asyncio.StreamReader(limit=4 * 1024 * 1024)
        protocol = asyncio.StreamReaderProtocol(reader)
        transport, _ = await loop.connect_read_pipe(lambda: protocol, sys.stdin)
        send("hello", metadata={"a2uiAgentCapabilities": {"1.0": {
            "supportedCatalogIds": [self.catalog.catalog_id]}}})
        negotiated = False
        try:
            while line := await reader.readline():
                frame = json.loads(line)
                if frame.get("binding") != BINDING:
                    raise ValueError("Invalid binding")
                if frame["type"] == "hello" and not negotiated:
                    negotiated = True
                    self.spawn(self.replay(frame["metadata"]))
                elif frame["type"] == "message" and negotiated:
                    self.spawn(self.dispatch(frame["message"]))
                else:
                    raise ValueError("Invalid frame or handshake")
                for task in self.tasks:
                    if task.done():
                        task.result()
        finally:
            transport.close()
            if fd is not None:
                loop.remove_reader(fd)
                os.close(fd)
            for task in self.tasks:
                task.cancel()
            results = await asyncio.gather(*self.tasks, return_exceptions=True)
            for result in results:
                if isinstance(result, Exception) and not isinstance(result, asyncio.CancelledError):
                    raise result


def main():
    parser = argparse.ArgumentParser(__doc__)
    parser.add_argument("--scenario", choices=["agent_functions", "user_activation"], required=True)
    parser.add_argument("--format", choices=["direct_json", "express"], required=True)
    parser.add_argument("--rpc-delay-ms", type=int, default=0)
    parser.add_argument("--control-fifo", type=Path)
    parser.add_argument("--rpc-log", type=Path)
    args = parser.parse_args()
    if args.rpc_delay_ms < 0:
        parser.error("--rpc-delay-ms must be nonnegative")
    if args.rpc_log:
        # Upstream logs the intentionally failing fixture handler. Preserve
        # that diagnostic separately; unexpected process stderr remains fatal.
        logger = logging.getLogger("a2ui.rpc._agent_function_registry")
        logger.addHandler(logging.FileHandler(args.rpc_log, encoding="utf-8"))
        logger.propagate = False
    asyncio.run(Peer(args).run())


if __name__ == "__main__":
    main()
