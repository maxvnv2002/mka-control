import test from 'node:test';
import assert from 'node:assert/strict';
import {createCommandController, normalizeCommand, reconcile} from '../assets/commands.js';
import {config} from '../assets/config.js';

const reported = (status = 'queued', update = {}) => ({
  command_id: 4, station_session_id: 17, command: 'SET_TRANSISTOR',
  channel: 1, requested_state: 1, attempts: status === 'queued' ? 0 : 1,
  status, ...update,
});
const ack = update => reported('executed', {spacecraft_session_id: 7, ack_id: 100, actual_state: 1, ...update});
const next = () => new Promise(resolve => setImmediate(resolve));

function model(request) {
  let time = 0;
  const controller = createCommandController(config, () => {}, request, () => time);
  controller.setStation(9, 17);
  return {controller, tick(at, sse) {time = at; controller.tick(sse);}};
}

test('202 reserves one channel and only its matching ACK confirms a request', async () => {
  const calls = [];
  let respond;
  const {controller} = model((...args) => {calls.push(args); return new Promise(resolve => {respond = resolve;});});
  const sending = controller.send(1, 1);
  assert.equal(controller.status(1).status, 'submitting');
  assert.equal(await controller.send(1, 1), false);
  assert.equal(calls.length, 1);
  const [url, options, , expected] = calls[0];
  assert.equal(url, '/api/commands');
  assert.equal(expected, 202);
  assert.equal(options.method, 'POST');
  assert.equal(options.headers['X-MKA-Command'], '1');
  assert.deepEqual(JSON.parse(options.body), {command:'SET_TRANSISTOR', channel:1, state:1});
  respond(reported());
  assert.equal(await sending, true);
  assert.equal(controller.status(1).status, 'queued');
  assert.equal(controller.status(1).actual, null);
  assert.equal(controller.busy(2), false);
  controller.ingest(reported('sent'));
  assert.equal(controller.status(1).status, 'sent');
  controller.ingest(reported('awaiting_ack'));
  controller.ingest(ack({station_session_id:18}));
  assert.equal(controller.status(1).status, 'awaiting_ack');
  controller.ingest(ack());
  assert.equal(controller.status(1).actual, 1);
  assert.equal(controller.busy(1), false);
  controller.ingest(reported('awaiting_ack'));
  assert.equal(controller.status(1).status, 'executed');
});

test('SSE may confirm before the POST response and old transitions cannot overwrite it', async () => {
  let respond;
  const {controller} = model(() => new Promise(resolve => {respond = resolve;}));
  const pending = controller.send(1, 1);
  controller.ingest(ack());
  respond(reported());
  await pending;
  assert.equal(controller.status(1).status, 'executed');
  assert.equal(controller.busy(1), false);
});

test('retries advance without changing the command identity', async () => {
  const {controller} = model(async () => reported());
  await controller.send(1, 1);
  controller.ingest(reported('awaiting_ack'));
  controller.ingest(reported('queued', {attempts:1, reason:'ack_timeout'}));
  controller.ingest(reported('sent', {attempts:1}));
  assert.equal(controller.status(1).status, 'queued');
  controller.ingest(reported('awaiting_ack', {attempts:2}));
  controller.ingest(reported('rejected', {attempts:2, spacecraft_session_id:7, ack_id:101}));
  assert.equal(controller.status(1).status, 'rejected');
  assert.equal(controller.status(1).actual, null);
  assert.equal(controller.pending, 0);
});

test('bounded GET fallback reconciles a disconnected stream and stops after ACK', async () => {
  const calls = [];
  const {controller, tick} = model(async (url, options) => {
    calls.push(url);
    return options.method === 'POST' ? reported() : ack();
  });
  await controller.send(1, 1);
  tick(1900, false);
  assert.equal(calls.length, 1);
  tick(2000, false);
  await next();
  assert.equal(controller.status(1).status, 'executed');
  tick(18000, true);
  tick(20000, false);
  assert.deepEqual(calls, ['/api/commands','/api/commands/4?station_session_id=17']);
});

test('failed polling is finite and timeout does not imply a hardware state', async () => {
  let gets = 0;
  const {controller, tick} = model(async (_, options) => {
    if (options.method === 'POST') return reported();
    gets++;
    throw new Error('offline');
  });
  await controller.send(1, 1);
  for (let time = 2000; time <= 26000; time += 2000) {
    tick(time, false);
    await next();
  }
  assert.equal(gets, 6);
  tick(28000, false);
  assert.equal(controller.status(1).status, 'timeout');
  assert.equal(controller.status(1).actual, null);
  assert.equal(controller.pending, 0);
});

test('ambiguous errors and invalid success responses do not re-POST or report success', async () => {
  for (const [request, expected, busy] of [
    [async () => {throw new Error('network');}, 'unknown', true],
    [async () => reported('executed'), 'unknown', true],
    [async () => {throw Object.assign(new Error('unarmed'), {status:503, reason:'radio_unavailable'});}, 'error', false],
  ]) {
    let calls = 0;
    const {controller, tick} = model(async () => {calls++; return request();});
    assert.equal(await controller.send(1, 1), false);
    assert.equal(controller.status(1).status, expected);
    assert.equal(controller.busy(1), busy);
    tick(5000, false);
    assert.equal(calls, 1);
  }
  assert.equal(normalizeCommand(ack({actual_state:0})).status, 'mismatch');
  assert.equal(normalizeCommand(ack({actual_state:'1'})), null);
});

test('station reboot invalidates old commands and a new station may reuse the ID', async () => {
  let session = 17;
  const {controller} = model(async () => reported('queued', {station_session_id:session}));
  await controller.send(1, 1);
  session = 18;
  controller.setStation(10, session);
  assert.equal(controller.status(1).reason, 'station_changed');
  await controller.send(1, 1);
  controller.ingest(ack());
  assert.equal(controller.status(1).status, 'queued');
  controller.ingest(ack({station_session_id:18}));
  assert.equal(controller.status(1).status, 'executed');
  assert.equal(controller.journal.length, 2);
});

test('replayed active command is restored without a new POST', async () => {
  let polls = 0;
  const {controller, tick} = model(async (_, options) => {
    assert.equal(options.method, undefined);
    polls++;
    return ack();
  });
  controller.ingest(reported('awaiting_ack'));
  assert.equal(controller.busy(1), true);
  assert.equal(await controller.send(1, 1), false);
  tick(2000, false);
  await next();
  assert.equal(polls, 1);
  assert.equal(controller.status(1).status, 'executed');
});

test('ACK is reconciled only against later telemetry from the same onboard session', () => {
  const accepted = normalizeCommand(ack());
  const sample = (id, value, session = 7) => ({
    source:{session_id:session, packet_id:id}, data:{transistors:{1:value}},
  });
  assert.deepEqual(reconcile(1, sample(99, 0), accepted, true), {reported:0, confirmed:1, comparison:'waiting'});
  assert.equal(reconcile(1, sample(101, 1), accepted, true).comparison, 'matched');
  assert.deepEqual(reconcile(1, sample(101, 0), accepted, true), {reported:0, confirmed:0, comparison:'different'});
  assert.deepEqual(reconcile(1, sample(2, 0, 8), accepted, true), {reported:0, confirmed:0, comparison:null});
  assert.equal(reconcile(1, sample(99, 0), accepted, false).confirmed, null);
});
