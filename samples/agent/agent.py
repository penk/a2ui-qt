# SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
# SPDX-License-Identifier: Apache-2.0

"""NON-official a2ui-qt/1 demo agent. Stdout is exclusively JSONL in stdio mode."""
from __future__ import annotations

import argparse
import asyncio
import json
import logging
import os
from pathlib import Path
import sys
import tempfile
import urllib.parse
import urllib.request
import uuid

from a2ui.core.basic_catalog import BasicCatalog
from a2ui.inference_formats.direct_json import DirectJsonFormatFactory
from a2ui.parser import A2uiPart
from a2ui.processor import A2uiGenerator, CatalogConfig
from a2ui.utils import read_renderer_capabilities
from websockets.asyncio.server import serve
from websockets.exceptions import ConnectionClosed, InvalidHandshake

BINDING = "a2ui-qt/1"
MAX_FRAME = 4 * 1024 * 1024
BASIC = BasicCatalog("1.0")


def envelope(kind, **fields):
    return {"binding": BINDING, "type": kind, "metadata": {}, **fields}


def wire(message):
    return message if isinstance(message, dict) else message.model_dump(by_alias=True, exclude_unset=True)


def schema_value(schema, document, name, depth=0):
    """Small demo-value author, not a validator. The SDK validates the result."""
    if depth > 12:
        raise ValueError("Recursive custom property requires a host example")
    if "default" in schema:
        return schema["default"]
    if "$ref" in schema:
        ref = schema["$ref"]
        if ref.startswith("#/"):
            target = document
            for part in ref[2:].split("/"):
                target = target[part.replace("~1", "/").replace("~0", "~")]
            return schema_value(target, document, name, depth + 1)
        # The SDK supplies validation; use literal branches of common dynamic values.
        ref_name = ref.rsplit("/", 1)[-1]
        if ref_name == "DynamicString":
            return schema_value({"type": "string", "title": schema.get("title")}, document, name)
        if ref_name == "DynamicNumber":
            return {"@path": "/climate/temperature"} if any(word in name.lower() for word in ("setpoint", "temperature")) else 21
        if ref_name == "DynamicBoolean":
            return True
        if ref_name == "Action":
            return {"event": {"name": "adjustCabin", "context": {"temperature": {"@path": "/climate/temperature"}}}}
        raise ValueError(f"No demo value for {ref}")
    if "const" in schema:
        return schema["const"]
    if schema.get("enum"):
        return schema["enum"][0]
    for key in ("oneOf", "anyOf"):
        if key in schema:
            return schema_value(schema[key][0], document, name, depth + 1)
    kind = schema.get("type")
    if kind == "string":
        if "pattern" in schema:
            raise ValueError("Patterned custom property requires a host example")
        text = "Lakeside route · cabin ready · acoustic mix"
        if "unit" in name.lower(): text = "°C"
        if "destination" in name.lower(): text = "Lakeside"
        if "title" in name.lower() or "label" in name.lower():
            text = schema.get("title") or name.replace("_", " ").capitalize()
        return text[:schema.get("maxLength", len(text))]
    if kind in ("number", "integer"):
        return max(schema.get("minimum", 0), min(21, schema.get("maximum", 100)))
    if kind == "boolean": return True
    if kind == "array":
        return [schema_value(schema.get("items", {}), document, name, depth + 1)
                for _ in range(schema.get("minItems", 0))]
    if kind == "object":
        return {key: schema_value(schema["properties"][key], document, key, depth + 1)
                for key in schema.get("required", [])}
    raise ValueError(f"No demo value for {name}")


class Conversation:
    def __init__(self, args):
        self.args = args
        self.processor = None
        self.state = None
        self.surface = None
        self.models = {}
        self.history = []
        self.basic_types = set()
        self.custom = []

    def negotiate(self, metadata):
        caps = read_renderer_capabilities(metadata, "1.0")
        if caps is None:
            raise ValueError("Renderer must advertise A2UI 1.0")
        self.processor = A2uiGenerator(
            [CatalogConfig(BASIC)], accepts_inline_catalogs=True,
            inference_format_factory=DirectJsonFormatFactory(progressive_keys=frozenset({"text"})),
        ).create_processor(caps)
        self.state = self.processor.create_state()
        for catalog in self.processor.active_catalogs:
            document = catalog.to_json()
            if catalog.catalog_id == BASIC.catalog_id:
                self.basic_types = set(document.get("components", {}))
            else:
                for name, schema in document.get("components", {}).items():
                    try:
                        props = {}
                        for key, value in schema.get("properties", {}).items():
                            if key in {"component", "id"}: continue
                            if (key.lower() in {"title", "label"}
                                    and key not in schema.get("required", [])
                                    and "default" not in value):
                                continue
                            try:
                                if key.lower() in {"title", "label"} and schema.get("title"):
                                    value = {"title": schema["title"], **value}
                                props[key] = schema_value(value, document, key)
                            except ValueError:
                                if key in schema.get("required", []): raise
                        self.custom.append({"component": name, "@catalogId": catalog.catalog_id, **props})
                    except (ValueError, KeyError) as exc:
                        print(f"custom demo skipped: {name}: {exc}", file=sys.stderr)

    def script(self, message):
        if message and message.get("action", {}).get("surfaceId") != self.surface:
            return []
        data = self.models.get(self.surface, {"trip": {"destination": "Lakeside"},
                                              "climate": {"temperature": 21}, "media": {"playlist": "Acoustic"}})
        action = message.get("action", {}) if isinstance(message, dict) else {}
        if action:
            destination = data.get("trip", {}).get("destination", "Lakeside")
            return [{"version": "1.0", "updateDataModel": {
                "surfaceId": self.surface, "path": "/status",
                "value": f"Route to {destination} ready. Cabin {data.get('climate', {}).get('temperature', 21)} °C; music queued."}}]
        required = {"Column", "Text", "TextField", "Button"}
        if not required <= self.basic_types:
            raise ValueError("Scripted journey needs advertised basic form components")
        self.surface = "journey-" + uuid.uuid4().hex
        components = [
            {"id": "root", "component": "Column", "children": []},
            {"id": "heading", "component": "Text", "text": "Plan a lakeside trip · climate & media"},
            {"id": "destination", "component": "TextField", "label": "Destination", "value": {"@path": "/trip/destination"}},
            {"id": "submit", "component": "Button", "child": "submitLabel", "action": {"event": {
                "name": "planTrip", "context": {"destination": {"@path": "/trip/destination"}}}}},
            {"id": "submitLabel", "component": "Text", "text": "Prepare trip"},
            {"id": "status", "component": "Text", "text": {"@path": "/status"}},
        ]
        if "Video" in self.basic_types:
            components.append({"id": "preview", "component": "Video", "url": ""})
        for index, custom in enumerate(self.custom):
            component = {"id": f"custom{index}", **custom}
            try:
                trial = self.processor.create_state()
                trial.apply({"version": "1.0", "createSurface": {"surfaceId": "probe",
                    "catalogId": BASIC.catalog_id, "components": [{**component, "id": "root"}]}})
                trial.check_topology(["probe"])
            except Exception as exc:
                print(f"custom demo skipped: {custom['component']}: {exc}", file=sys.stderr)
                continue
            components.append(component)
        custom_ids = [item["id"] for item in components if item.get("@catalogId") not in (None, BASIC.catalog_id)]
        if self.custom and "Row" in self.basic_types:
            components.append({"id": "customControls", "component": "Row", "justify": "stretch", "children": custom_ids})
        referenced = {item["child"] for item in components if "child" in item}
        referenced |= {child for item in components if item["id"] != "root" for child in item.get("children", [])}
        order = ["heading", "customControls", *custom_ids, "destination", "submit", "status", "preview"]
        children = [item["id"] for item in components if item["id"] != "root" and item["id"] not in referenced]
        components[0]["children"] = sorted(children, key=lambda name: order.index(name) if name in order else len(order))
        data = {"status": "Choose a destination, then prepare your trip.", **data}
        return [{"version": "1.0", "createSurface": {"surfaceId": self.surface,
            "catalogId": BASIC.catalog_id, "sendDataModel": True, "components": components, "dataModel": data}}]

    async def answer(self, message, metadata):
        self.models = metadata.get("a2uiRendererDataModel", {}).get("surfaces", self.models)
        # Synchronize local user edits into the SDK's state before the next turn.
        for surface_id, data in self.models.items():
            if surface_id in self.state.surface_ids:
                self.state.apply({"version": "1.0", "updateDataModel": {
                    "surfaceId": surface_id, "value": data}})
        if message is not None:
            if not isinstance(message, dict):
                return
            event = message.get("error", message.get("action", {}))
            if event.get("surfaceId") not in self.state.surface_ids:
                return
            if "error" in message:
                return
        if self.args.scripted:
            content = json.dumps(self.script(message), ensure_ascii=False)
            chunks = (content[index:index + 67] for index in range(0, len(content), 67))
            stream = self.processor.open_stream(wrapped=False, state=self.state)
            for chunk in chunks:
                for part in stream.feed(chunk):
                    if isinstance(part, A2uiPart):
                        for item in part.a2ui: yield wire(item)
                await asyncio.sleep(0)
            for part in stream.close():
                if isinstance(part, A2uiPart):
                    for item in part.a2ui: yield wire(item)
        else:
            prompt = self.args.prompt if message is None else json.dumps({"event": message, "metadata": metadata})
            self.history.append({"role": "user", "content": prompt})
            stream = self.processor.open_stream(state=self.state)
            text = ""
            source = codex_chunks if self.args.codex else model_chunks
            async for chunk in source(self.args, self.processor.prompt_snippet, self.history):
                text += chunk
                if len(text.encode("utf-8")) > 8 * MAX_FRAME:
                    raise ValueError("Model response exceeds limit")
                for part in stream.feed(chunk):
                    if isinstance(part, A2uiPart):
                        for item in part.a2ui: yield wire(item)
            for part in stream.close():
                if isinstance(part, A2uiPart):
                    for item in part.a2ui: yield wire(item)
            self.history.append({"role": "assistant", "content": text})


GUIDANCE = "\nSet sendDataModel true. Use fresh surface IDs. For progressive prose, create Text bound to /text and stream updateDataModel value {text: ...}; v1.0 component objects wait until complete."


async def codex_chunks(args, instructions, history):
    """One turn through the Codex CLI, using its own login; no key is handled here.

    The CLI returns a finished reply, so the surface does not build up while the
    model writes. It runs read-only in an empty directory: it only writes text.
    """
    prompt = (instructions + GUIDANCE
              + "\nReply only with the A2UI response. Do not run commands or read files.\n\n"
              + "\n\n".join(f"[{turn['role']}]\n{turn['content']}" for turn in history))
    with tempfile.TemporaryDirectory() as empty:
        reply = os.path.join(empty, "reply")
        command = ["codex", "exec", "--ephemeral", "--skip-git-repo-check", "-s", "read-only", "-C", empty, "-o", reply]
        if args.model != "local": command += ["-m", args.model]
        if args.effort: command += ["-c", f"model_reasoning_effort={args.effort}"]
        process = await asyncio.create_subprocess_exec(*command, "-", stdin=asyncio.subprocess.PIPE,
                                                       stdout=asyncio.subprocess.DEVNULL, stderr=asyncio.subprocess.PIPE)
        try:
            _, errors = await asyncio.wait_for(process.communicate(prompt.encode()), args.timeout)
        except asyncio.TimeoutError:
            raise ValueError(f"Codex did not answer within {args.timeout} s") from None
        finally:
            if process.returncode is None:
                process.kill()
                await process.wait()
        if process.returncode or not os.path.exists(reply):
            raise ValueError("Codex failed: " + errors.decode(errors="replace").strip()[-400:])
        with open(reply, encoding="utf-8") as file:
            yield file.read(8 * MAX_FRAME)


async def model_chunks(args, instructions, history):
    """OpenAI-compatible chat/completions SSE, with a key read only from env."""
    payload = json.dumps({"model": args.model, "stream": True, "messages": [
        {"role": "system", "content": instructions + GUIDANCE}, *history]}).encode()
    headers = {"Content-Type": "application/json"}
    key = os.environ.get(args.key_env)
    if key: headers["Authorization"] = "Bearer " + key
    request = urllib.request.Request(args.base_url.rstrip("/") + "/chat/completions", payload, headers)
    response = await asyncio.to_thread(urllib.request.urlopen, request, timeout=60)
    try:
        while True:
            line = await asyncio.to_thread(response.readline, MAX_FRAME + 1)
            if len(line) > MAX_FRAME: raise ValueError("Model SSE line exceeds limit")
            if not line: break
            if not line.startswith(b"data:"): continue
            raw = line[5:].strip()
            if raw == b"[DONE]": break
            event = json.loads(raw)
            for choice in event.get("choices", []):
                chunk = choice.get("delta", {}).get("content")
                if chunk: yield chunk
    finally:
        response.close()


async def conversation(args, receive, send):
    await send(envelope("hello", metadata={"a2uiAgentCapabilities": {"1.0": {
        "acceptsInlineCatalogs": True, "supportedCatalogIds": [BASIC.catalog_id]}}}))
    first = True
    session = Conversation(args)
    while True:
        raw = await receive()
        if raw is None:
            break
        if not isinstance(raw, str) or len(raw.encode("utf-8")) > MAX_FRAME:
            raise ValueError("Expected bounded WebSocket text/JSONL")
        value = json.loads(raw)
        if value.get("binding") != BINDING or not isinstance(value.get("metadata"), dict):
            raise ValueError("Invalid binding envelope")
        if first:
            if value.get("type") != "hello": raise ValueError("Expected renderer hello")
            session.negotiate(value["metadata"])
            first = False
            message = None
        else:
            if value.get("type") != "message" or not isinstance(value.get("message"), dict):
                raise ValueError("Expected message")
            message = value["message"]
        async for item in session.answer(message, value["metadata"]):
            await send(envelope("message", message=item))
        await send(envelope("turnEnd"))


async def main(args):
    if args.stdio:
        loop = asyncio.get_running_loop()
        reader = asyncio.StreamReader(limit=MAX_FRAME + 1)
        protocol = asyncio.StreamReaderProtocol(reader)
        pipe, _ = await loop.connect_read_pipe(lambda: protocol, sys.stdin.buffer)
        async def receive():
            while True:
                raw = await reader.readline()
                if not raw: return None
                if len(raw) > MAX_FRAME + 1 or not raw.endswith(b"\n"):
                    raise ValueError("Oversized or unterminated JSONL frame")
                if raw.strip(): return raw.decode("utf-8")
        async def send(value):
            raw = json.dumps(value, ensure_ascii=False, separators=(",", ":")).encode() + b"\n"
            if len(raw) > MAX_FRAME + 1: raise ValueError("Output exceeds frame limit")
            await asyncio.to_thread(sys.stdout.buffer.write, raw)
            await asyncio.to_thread(sys.stdout.buffer.flush)
        try:
            await conversation(args, receive, send)
        finally:
            pipe.close()
    else:
        async def handler(socket):
            try:
                async def receive():
                    try: return await socket.recv()
                    except Exception:
                        if socket.close_code is not None: return None
                        raise
                async def send(value):
                    raw = json.dumps(value, ensure_ascii=False, separators=(",", ":"))
                    if len(raw.encode()) > MAX_FRAME: raise ValueError("Output exceeds frame limit")
                    await socket.send(raw)
                await conversation(args, receive, send)
            except (ConnectionClosed, ConnectionError):
                pass  # Ordinary peer disconnect, including before hello reply.
            except Exception as exc:
                print(f"session error: {exc}", file=sys.stderr)
                try:
                    await socket.close(code=1008, reason="Session rejected")
                except (ConnectionClosed, ConnectionError):
                    pass
        class ConnectionNoise(logging.Filter):
            def filter(self, record):
                return not (record.exc_info and isinstance(record.exc_info[1],
                    (InvalidHandshake, ConnectionClosed, ConnectionError, EOFError)))
        logger = logging.getLogger("a2ui_qt.agent.websocket")
        logger.addFilter(ConnectionNoise())
        async with serve(handler, "127.0.0.1", args.port, origins=[None, *args.allow_origin], logger=logger,
                         max_size=MAX_FRAME, max_queue=8, write_limit=65536) as server:
            port = server.sockets[0].getsockname()[1]
            print(f"LISTENING ws://127.0.0.1:{port}", file=sys.stderr, flush=True)
            if args.ready_file:
                # Rename into place so readers never see the file before the port is in it.
                ready = Path(args.ready_file)
                partial = ready.with_name(ready.name + ".partial")
                partial.write_text(str(port), encoding="utf-8")
                os.replace(partial, ready)
            await asyncio.Future()


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--scripted", action="store_true", help="Offline deterministic multi-turn journey")
    parser.add_argument("--codex", action="store_true", help="Use the logged-in Codex CLI as the model (sends the conversation to that service)")
    parser.add_argument("--effort", default="low", help="Codex reasoning effort")
    parser.add_argument("--timeout", type=float, default=180, help="Seconds to wait for one Codex turn")
    parser.add_argument("--stdio", action="store_true")
    parser.add_argument("--port", type=int, default=8765)
    parser.add_argument("--allow-origin", action="append", default=[])
    parser.add_argument("--ready-file", help="Write selected port (for integration tests)")
    parser.add_argument("--base-url", default="http://127.0.0.1:8080/v1")
    parser.add_argument("--model", default="local")
    parser.add_argument("--key-env", default="OPENAI_API_KEY", help="Environment variable name, never a literal key")
    parser.add_argument("--prompt", default="Plan a lakeside trip with cabin climate and music controls.")
    args = parser.parse_args()
    url = urllib.parse.urlsplit(args.base_url)
    if url.scheme not in {"http", "https"} or not url.hostname or url.username or url.password or url.query or url.fragment:
        parser.error("--base-url must be http(s), without credentials/query/fragment")
    try:
        asyncio.run(main(args))
    except KeyboardInterrupt:
        pass
