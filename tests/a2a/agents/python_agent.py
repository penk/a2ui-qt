# SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
# SPDX-License-Identifier: Apache-2.0
"""Deterministic executor using a2a-sdk 1.4.0 and public A2UI 0.5.0 helpers."""
import argparse
import asyncio
import json
from pathlib import Path
from uuid import uuid4

import uvicorn
from google.protobuf.json_format import MessageToDict, ParseDict
from starlette.applications import Starlette
from a2a.server.agent_execution import AgentExecutor
from a2a.server.request_handlers import DefaultRequestHandler
from a2a.server.routes.agent_card_routes import create_agent_card_routes
from a2a.server.routes.jsonrpc_routes import create_jsonrpc_routes
from a2a.server.tasks import InMemoryTaskStore
from a2a.types import a2a_pb2 as pb
from a2ui.a2a import create_a2ui_part, get_a2ui_messages, renderer_capabilities_from_message

WORKFLOW = json.loads(Path(__file__).with_name('workflow.json').read_text())
URI = 'https://a2ui.org/a2a-extension/a2ui/v1.0'


class Executor(AgentExecutor):
    def __init__(self):
        self.reverse = {}
        self.forward = {}

    async def execute(self, context, event_queue):
        msg = context.message
        envelopes = get_a2ui_messages(msg)
        caps = renderer_capabilities_from_message(msg)
        metadata = MessageToDict(msg.metadata)
        print(json.dumps({'message': MessageToDict(msg), 'helperCapabilities': caps,
                          'helperMessages': envelopes}), flush=True)
        task, conversation = context.task_id, context.context_id

        def message(text='', items=()):
            value = pb.Message(message_id=str(uuid4()), context_id=conversation,
                               role=pb.ROLE_AGENT)
            if text:
                value.parts.append(pb.Part(text=text))
            for item in items:
                value.parts.append(create_a2ui_part(item))
            return value

        async def direct(text='', items=()):
            await event_queue.enqueue_event(message(text, items))

        for envelope in envelopes:
            if 'callAgentFunction' in envelope:
                call_id = envelope['callAgentFunction']['functionCallId']
                self.forward[conversation].set()
                await direct(items=[{'version': '1.0', 'agentFunctionResponse':
                                     {'functionCallId': call_id, 'value': 23}}])
                return
            if 'rendererFunctionResponse' in envelope:
                assert envelope['rendererFunctionResponse']['value'] == 'saved'
                self.reverse[conversation].set()
                await direct('reverse acknowledged')
                return

        command = context.get_user_input()
        if command == 'values':
            value = message('Grüße 🌍')
            for data in (None, True, 1, 'scalar', {'ordinary': 1}):
                value.parts.append(ParseDict({'data': data}, pb.Part()))
            envelope = {'version': '1.0', 'updateDataModel': {'surfaceId': 'decision',
                'value': {'numbers': [9007199254740991, 9007199254740992, 9007199254740993]}}}
            value.parts.append(create_a2ui_part(envelope))
            media_only = create_a2ui_part(envelope)
            media_only.ClearField('metadata')
            value.parts.append(media_only)
            metadata_only = create_a2ui_part(envelope)
            metadata_only.ClearField('media_type')
            value.parts.append(metadata_only)
            value.parts.append(ParseDict({'data': [envelope, envelope],
                'mediaType': 'application/a2ui+json'}, pb.Part()))
            await event_queue.enqueue_event(value)
            return
        if command in ('plain', 'unsolicited'):
            assert caps is None
            await direct('plain reply', WORKFLOW['form'] if command == 'unsolicited' else ())
            return
        if command == 'form':
            assert caps and WORKFLOW['catalog'] in caps['1.0']['supportedCatalogIds']
        if envelopes and 'action' in envelopes[0]:
            assert msg.task_id
            assert metadata['a2uiRendererDataModel']['surfaces']['decision']['choice'] == 'Berlin'
            command = 'action'
        await event_queue.enqueue_event(pb.Task(id=task, context_id=conversation,
            status=pb.TaskStatus(state=pb.TASK_STATE_SUBMITTED)))

        async def status(state, text='', items=()):
            value = pb.TaskStatus(state=state)
            if text or items:
                value.message.CopyFrom(message(text, items))
            await event_queue.enqueue_event(pb.TaskStatusUpdateEvent(
                task_id=task, context_id=conversation, status=value))

        if command == 'form':
            await status(pb.TASK_STATE_WORKING, 'progress one')
            await asyncio.sleep(.15)
            await status(pb.TASK_STATE_INPUT_REQUIRED, 'choose', WORKFLOW['form'])
        elif command == 'action':
            await status(pb.TASK_STATE_COMPLETED, 'accepted', [WORKFLOW['accepted']])
        elif command == 'rpc':
            self.reverse[conversation] = asyncio.Event()
            self.forward[conversation] = asyncio.Event()
            await status(pb.TASK_STATE_WORKING, 'calling renderer', [WORKFLOW['reverse']])
            await asyncio.wait_for(self.reverse[conversation].wait(), 10)
            await asyncio.wait_for(self.forward[conversation].wait(), 10)
            await status(pb.TASK_STATE_COMPLETED, 'rpc done')
        elif command == 'wait':
            await status(pb.TASK_STATE_WORKING, 'waiting')
            await asyncio.sleep(30)
        else:
            await status(pb.TASK_STATE_COMPLETED, 'done')

    async def cancel(self, context, event_queue):
        await event_queue.enqueue_event(pb.TaskStatusUpdateEvent(task_id=context.task_id,
            context_id=context.context_id, status=pb.TaskStatus(state=pb.TASK_STATE_CANCELED)))


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--port', type=int, required=True)
    parser.add_argument('--wire', choices=['1.0', '0.3'], default='1.0')
    parser.add_argument('--unadvertised', action='store_true')
    parser.add_argument('--non-streaming', action='store_true')
    args = parser.parse_args()
    card = ParseDict({'name': 'Qt test executor', 'description': 'Deterministic interop fixture',
        'version': '1', 'supportedInterfaces': [{'url': f'http://127.0.0.1:{args.port}/rpc',
        'protocolBinding': 'JSONRPC', 'protocolVersion': args.wire,
        **({'tenant': 'qt-test'} if args.wire == '1.0' else {})}],
        'capabilities': {'streaming': not args.non_streaming, 'extensions': [] if args.unadvertised else [{'uri': URI}]},
        'defaultInputModes': ['text/plain', 'application/a2ui+json'],
        'defaultOutputModes': ['text/plain', 'application/a2ui+json'],
        'skills': [{'id': 'test', 'name': 'Test', 'description': 'Test', 'tags': ['test']}]}, pb.AgentCard())
    handler = DefaultRequestHandler(Executor(), InMemoryTaskStore(), card)
    app = Starlette(routes=[*create_agent_card_routes(card),
        *create_jsonrpc_routes(handler, '/rpc', enable_v0_3_compat=args.wire == '0.3')])
    uvicorn.run(app, host='127.0.0.1', port=args.port, log_level='warning')


if __name__ == '__main__':
    main()
