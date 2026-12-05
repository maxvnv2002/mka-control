import test from 'node:test';
import assert from 'node:assert/strict';
import {startMockSource,startSSESource,watchStation} from '../assets/sources.js';

async function playback(t,count=6){
  const fixture={initial_packets:2,interval_ms:2000,packets:Array.from({length:count},(_,i)=>({
    version:1,session_id:'buffered-flight',packet_id:i+1,timestamp_ms:10000+i*2000,data:{battery_v:8-i*.01},
  }))};
  let tick;
  t.mock.method(globalThis,'fetch',async()=>({ok:true,json:async()=>fixture}));
  t.mock.method(globalThis,'setInterval',callback=>{tick=callback;return 1;});
  t.mock.method(globalThis,'clearInterval',()=>{});
  const packets=[],statuses=[],transmission=[];
  const controller=await startMockSource({mockUrl:'/fixture'},{
    packet:p=>packets.push(p),status:value=>statuses.push(value),transmission:value=>transmission.push(value),
  });
  return {controller,packets,statuses,transmission,tick:()=>tick()};
}

test('stop transmission buffers readings and resume delivers them once in order',async t=>{
  const p=await playback(t);
  assert.deepEqual(p.packets.map(v=>v.packet_id),[1,2]);
  assert.equal(p.transmission.at(-1),'transmitting');
  assert.equal(await p.controller.setTransmissionEnabled(false),'stopped');
  p.tick();p.tick();p.tick();
  assert.deepEqual(p.packets.map(v=>v.packet_id),[1,2]);
  assert.equal(await p.controller.setTransmissionEnabled(true),'transmitting');
  assert.deepEqual(p.packets.map(v=>v.packet_id),[1,2,3,4,5]);
  for(let i=1;i<p.packets.length;i++)assert.equal(p.packets[i].timestamp_ms-p.packets[i-1].timestamp_ms,2000);
  await p.controller.setTransmissionEnabled(true);
  assert.equal(p.packets.length,5);
  p.tick();p.tick();
  assert.deepEqual(p.packets.map(v=>v.packet_id),[1,2,3,4,5,6]);
  assert.equal(p.statuses.at(-1),'ended');
  p.controller.stop();
});

test('a stopped source can deliver its final buffered records after sampling ends',async t=>{
  const p=await playback(t,4);
  await p.controller.setTransmissionEnabled(false);
  p.tick();p.tick();p.tick();
  assert.equal(p.packets.length,2);
  assert.equal(p.statuses.at(-1),'connected');
  await p.controller.setTransmissionEnabled(true);
  assert.deepEqual(p.packets.map(v=>v.packet_id),[1,2,3,4]);
  assert.equal(p.statuses.at(-1),'ended');
  p.controller.stop();
});

test('a disposed source rejects commands',async t=>{
  const p=await playback(t);
  p.controller.stop();
  await assert.rejects(p.controller.setTransmissionEnabled(false),/недоступно/);
});

test('SSE has no pretend transmission control until a command API is connected',t=>{
  const previous=globalThis.EventSource;
  let source;
  globalThis.EventSource=class{
    constructor(url){this.url=url;source=this;}
    addEventListener(){}
    close(){this.closed=true;}
  };
  t.after(()=>{if(previous===undefined)delete globalThis.EventSource;else globalThis.EventSource=previous;});
  const controller=startSSESource({sseUrl:'/events'},{packet(){},status(){},invalid(){}});
  assert.equal(source.url,'/events');
  assert.equal(controller.setTransmissionEnabled,undefined);
  controller.stop();
  assert.equal(source.closed,true);
});

test('SSE sends browser UTC when the station requests it and keeps replay in the packet handler', async t => {
  let events;
  t.mock.method(Date, 'now', () => 1794312000000);
  const fetch = t.mock.method(globalThis, 'fetch', async () => ({ok: true}));
  const previous = globalThis.EventSource;
  globalThis.EventSource = class {
    constructor() { events = new Map(); }
    addEventListener(name, listener) { events.set(name, listener); }
    close() {}
  };
  t.after(() => {
    if (previous === undefined) delete globalThis.EventSource;
    else globalThis.EventSource = previous;
  });
  const clocks = [], packets = [];
  let gaps = 0;
  const controller = startSSESource({sseUrl:'/events', stationTimeUrl:'/api/station/time'}, {
    packet: packet => packets.push(packet),
    clock: synced => clocks.push(synced),
    historyGap: () => { gaps++; },
  });
  t.after(() => controller.stop());
  assert.equal(fetch.mock.callCount(), 0);
  events.get('station_clock')({data:'{"synchronized":false}'});
  assert.equal(fetch.mock.callCount(), 1);
  const [url, options] = fetch.mock.calls[0].arguments;
  assert.equal(url, '/api/station/time?unix_ms=1794312000000');
  assert.equal(options.method, 'POST');
  assert.equal(options.headers['X-MKA-Clock'], '1');
  await new Promise(resolve => setImmediate(resolve));
  assert.deepEqual(clocks, [false]);

  events.get('history_gap')({data:'{"reason":"cursor_outside_history"}'});
  events.get('telemetry')({data:'{"packet_id":42}'});
  assert.equal(gaps, 1);
  assert.deepEqual(packets, [{packet_id:42}]);
  events.get('station_clock')({data:'{"synchronized":true}'});
  assert.deepEqual(clocks, [false, true]);
  assert.equal(fetch.mock.callCount(), 1);
});

test('command_status and power_status share the existing SSE and handlers are cleaned up', t => {
  let source;
  const events = new Map(), values = [];
  const previous = globalThis.EventSource;
  globalThis.EventSource = class {
    constructor() { source = this; }
    addEventListener(name, listener) { events.set(name, listener); }
    removeEventListener(name, listener) {
      assert.equal(events.get(name), listener);
      events.delete(name);
    }
    close() { this.closed = true; }
  };
  t.after(() => {
    if (previous === undefined) delete globalThis.EventSource;
    else globalThis.EventSource = previous;
  });
  let powerUpdates = 0;
  const control = startSSESource({sseUrl:'/api/telemetry/events'}, {
    command:value=>values.push(value), power:()=>powerUpdates++,
  });
  events.get('command_status')({data:'{invalid'});
  events.get('command_status')({data:'{"command_id":3,"station_session_id":19,"status":"sent"}'});
  assert.deepEqual(values, [{command_id:3,station_session_id:19,status:'sent'}]);
  events.get('power_status')({data:'{"station":{"phase":"applied","confirmed_dbm":21}}'});
  assert.equal(powerUpdates, 1);
  control.stop();
  assert.equal(events.size, 0);
  assert.equal(source.closed, true);
});

test('a failed station probe clears current status and requests a fresh snapshot after recovery', async t => {
  const timers = [];
  const originalSetTimeout = globalThis.setTimeout;
  t.mock.method(globalThis, 'setTimeout', (callback, delay, ...args) => {
    if (delay === 5000) {
      timers.push(callback);
      return undefined;
    }
    return originalSetTimeout(callback, delay, ...args);
  });
  const station = {boot_id:7, radio:{}};
  const snapshots = [], statuses = [];
  let online = true, packet = 0;
  t.mock.method(globalThis, 'fetch', async url => {
    if (!online) throw new TypeError('Network unavailable');
    return {ok:true,json:async()=>url === '/status' ? station : {packet_id:++packet}};
  });
  const observer = watchStation({stationStatusUrl:'/status', latestUrl:'/latest', stationPollMs:5000}, {
    station:value=>statuses.push(value), snapshot:value=>snapshots.push(value),
  });
  t.after(() => observer.stop());
  const settle = () => new Promise(resolve => setImmediate(resolve));
  await settle();
  assert.deepEqual(snapshots,[{packet_id:1}]);
  online = false;
  timers.shift()();
  await settle();
  assert.equal(statuses.at(-1),null);
  online = true;
  timers.shift()();
  await settle();
  assert.deepEqual(statuses,[station,null,station]);
  assert.deepEqual(snapshots,[{packet_id:1},{packet_id:2}]);
});
