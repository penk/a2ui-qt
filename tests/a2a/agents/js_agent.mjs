// SPDX-FileCopyrightText: 2026 Penk Chen <penk.chen@qt.io>
// SPDX-License-Identifier: Apache-2.0
// Run from the isolated directory containing the pinned package-lock.json.
import express from 'express';
import { readFileSync } from 'node:fs';
import { randomUUID } from 'node:crypto';
import { AgentCard, Message, Part, Task, TaskStatusUpdateEvent } from '@a2a-js/sdk';
import { AgentEvent, DefaultRequestHandler, InMemoryTaskStore } from '@a2a-js/sdk/server';
import { agentCardHandler, jsonRpcHandler, UserBuilder } from '@a2a-js/sdk/server/express';

const args = process.argv.slice(2);
const port = Number(args[args.indexOf('--port') + 1]);
const wire = args[args.indexOf('--wire') + 1] || '1.0';
const workflow = JSON.parse(readFileSync(new URL('./workflow.json', import.meta.url)));
const uri = 'https://a2ui.org/a2a-extension/a2ui/v1.0';
const sleep = ms => new Promise(resolve => setTimeout(resolve, ms));
const reverse = new Map(), forward = new Map(), tasks = new Map();
const part = data => ({data, mediaType: 'application/a2ui+json', metadata: {mimeType: 'application/a2ui+json'}});
const executor = {
  async execute(context, bus) {
    const msg = Message.toJSON(context.userMessage);
    console.log(JSON.stringify({message: msg}));
    const envelopes = msg.parts.filter(p => p.data).map(p => p.data);
    const caps = msg.metadata?.a2uiRendererCapabilities;
    const conversation = context.contextId, task = context.taskId;
    const message = (text = '', items = []) => Message.fromJSON({messageId: randomUUID(), contextId: conversation,
      role: 'ROLE_AGENT', parts: [...(text ? [{text}] : []), ...items.map(part)]});
    const direct = (text, items = []) => bus.publish(AgentEvent.message(message(text, items)));
    for (const envelope of envelopes) {
      if (envelope.callAgentFunction) {
        forward.get(conversation)?.();
        direct('', [{version: '1.0', agentFunctionResponse: {functionCallId: envelope.callAgentFunction.functionCallId, value: 23}}]);
        return;
      }
      if (envelope.rendererFunctionResponse) {
        if (envelope.rendererFunctionResponse.value !== 'saved') throw Error('bad renderer response');
        reverse.get(conversation)?.(); direct('reverse acknowledged'); return;
      }
    }
    let command = msg.parts.find(p => p.text)?.text;
    if (command === 'values') {
      const value = message('Grüße 🌍');
      // Set the native oneof directly: Part.fromJSON treats null as absent.
      for (const data of [null, true, 1, 'scalar', {ordinary: 1}])
        value.parts.push({...Part.fromJSON({}), content: {$case: 'data', value: data}});
      const envelope = {version: '1.0', updateDataModel: {surfaceId: 'decision',
        value: {numbers: [9007199254740991, 9007199254740992, 9007199254740993]}}};
      value.parts.push(Part.fromJSON(part(envelope)));
      value.parts.push(Part.fromJSON({data: envelope, mediaType: 'application/a2ui+json'}));
      value.parts.push(Part.fromJSON({data: envelope, metadata: {mimeType: 'application/a2ui+json'}}));
      value.parts.push(Part.fromJSON({data: [envelope, envelope], mediaType: 'application/a2ui+json'}));
      bus.publish(AgentEvent.message(value)); return;
    }
    if (command === 'plain' || command === 'unsolicited') {
      if (caps) throw Error('unexpected UI offer');
      direct('plain reply', command === 'unsolicited' ? workflow.form : []); return;
    }
    if (command === 'form' && !caps?.['1.0']?.supportedCatalogIds.includes(workflow.catalog)) throw Error('missing capability');
    if (envelopes[0]?.action) {
      if (!msg.taskId || msg.metadata?.a2uiRendererDataModel?.surfaces.decision.choice !== 'Berlin') throw Error('bad continuation/model');
      command = 'action';
    }
    tasks.set(task, conversation);
    bus.publish(AgentEvent.task(Task.fromJSON({id: task, contextId: conversation, status: {state: 'TASK_STATE_SUBMITTED'}})));
    const status = (state, text = '', items = []) => bus.publish(AgentEvent.statusUpdate(TaskStatusUpdateEvent.fromJSON({
      taskId: task, contextId: conversation, status: {state, ...((text || items.length) ? {message: Message.toJSON(message(text, items))} : {})}})));
    if (command === 'form') {
      status('TASK_STATE_WORKING', 'progress one'); await sleep(150);
      status('TASK_STATE_INPUT_REQUIRED', 'choose', workflow.form);
    } else if (command === 'action') status('TASK_STATE_COMPLETED', 'accepted', [workflow.accepted]);
    else if (command === 'rpc') {
      const completed = new Promise(resolve => reverse.set(conversation, resolve));
      const forwarded = new Promise(resolve => forward.set(conversation, resolve));
      status('TASK_STATE_WORKING', 'calling renderer', [workflow.reverse]);
      await Promise.race([Promise.all([completed, forwarded]), sleep(10000).then(() => { throw Error('reverse timeout'); })]);
      status('TASK_STATE_COMPLETED', 'rpc done');
    } else if (command === 'wait') {
      status('TASK_STATE_WORKING', 'waiting');
      await new Promise(resolve => tasks.set(`${task}/cancel`, resolve));
    } else status('TASK_STATE_COMPLETED', 'done');
  },
  async cancelTask(taskId, bus) {
    bus.publish(AgentEvent.statusUpdate(TaskStatusUpdateEvent.fromJSON({taskId, contextId: tasks.get(taskId), status: {state: 'TASK_STATE_CANCELED'}})));
    tasks.get(`${taskId}/cancel`)?.();
  }
};
const card = AgentCard.fromJSON({name: 'Qt test executor', description: 'Deterministic interop fixture', version: '1',
  supportedInterfaces: [{url: `http://127.0.0.1:${port}/rpc`, protocolBinding: 'JSONRPC', protocolVersion: wire, ...(wire === '1.0' ? {tenant: 'qt-test'} : {})}],
  capabilities: {streaming: !args.includes('--non-streaming'), extensions: args.includes('--unadvertised') ? [] : [{uri}]},
  defaultInputModes: ['text/plain', 'application/a2ui+json'], defaultOutputModes: ['text/plain', 'application/a2ui+json'],
  skills: [{id: 'test', name: 'Test', description: 'Test', tags: ['test']}]});
const handler = new DefaultRequestHandler(card, new InMemoryTaskStore(), executor);
const legacyCompat = {enabled: wire === '0.3'};
const app = express();
app.use(express.json());
app.use('/.well-known/agent-card.json', agentCardHandler({agentCardProvider: handler, legacyCompat}));
app.use('/rpc', jsonRpcHandler({requestHandler: handler, userBuilder: UserBuilder.noAuthentication, legacyCompat}));
app.listen(port, '127.0.0.1');
