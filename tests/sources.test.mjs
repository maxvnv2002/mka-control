import test from 'node:test';
import assert from 'node:assert/strict';
import {startMockSource,startSSESource} from '../assets/sources.js';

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
