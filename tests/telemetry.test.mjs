import test from 'node:test';
import assert from 'node:assert/strict';
import {readFile} from 'node:fs/promises';
import {normalizePacket, createTelemetryStore, trackSegments, telemetryCSV} from '../assets/telemetry.js';
import {config} from '../assets/config.js';
const packet=(id=1,data={},extra={})=>({version:1,session_id:'flight-1',packet_id:id,timestamp_ms:100000+id*2000,data,...extra});
const gps={fix:'3d',latitude_deg:56,longitude_deg:38};

test('optional, unknown and invalid measurements do not become zeros',()=>{
  const p=normalizePacket(packet(1,{battery_v:0,solar_v:'5',gyro_deg_s:{x:1,y:Infinity,z:NaN},future_sensor:10}));
  assert.equal(p.data.battery_v,0);
  assert.equal(p.data.solar_v,null);
  assert.deepEqual(p.data.gyro_deg_s,{x:1,y:null,z:null});
  assert.equal(p.data.accel_m_s2.x,null);
  assert.equal(p.data.gps.valid,false);
});
test('bad envelopes and unsupported versions are rejected',()=>{
  for(const raw of [null,[],packet(1,{}, {version:2}),packet(-1),packet(1,{}, {timestamp_ms:'123'}),packet(1,[],{}),packet(1,{}, {session_id:''})]){
    assert.throws(()=>normalizePacket(raw));
  }
});
test('GPS requires a fix and valid numeric coordinates, including valid zero',()=>{
  assert.equal(normalizePacket(packet(1,{gps:{...gps,latitude_deg:0,longitude_deg:0}})).data.gps.valid,true);
  for(const update of [{fix:'none'},{latitude_deg:91},{longitude_deg:null},{longitude_deg:'38'}]){
    assert.equal(normalizePacket(packet(1,{gps:{...gps,...update}})).data.gps.valid,false);
  }
});
test('bounded history deduplicates replays, rejects old packets, counts gaps',()=>{
  const s=createTelemetryStore(2);
  assert.equal(s.add(packet(1)),true);
  assert.equal(s.add(packet(1)),false);
  assert.equal(s.add(packet(3)),true);
  assert.equal(s.gaps,1);
  assert.equal(s.add(packet(4,{}, {timestamp_ms:1})),false);
  s.add(packet(4));
  assert.deepEqual(s.history.map(p=>p.packet_id),[3,4]);
});
test('a new session clears history and delayed old sessions cannot restore it',()=>{
  const s=createTelemetryStore(20);
  s.add(packet(9));s.add(packet(1,{}, {session_id:'flight-2'}));
  assert.equal(s.history.length,1);
  assert.equal(s.latest.session_id,'flight-2');
  assert.equal(s.add(packet(10)),false);
  assert.equal(s.latest.packet_id,1);
});
test('tracks split on missing IDs, time gaps and loss of GPS',()=>{
  const history=[packet(1,{gps}),packet(2,{gps}),packet(4,{gps}),packet(5,{}),packet(6,{gps}),packet(7,{gps},{timestamp_ms:150000})].map(normalizePacket);
  assert.deepEqual(trackSegments(history,10000).map(segment=>segment.length),[2,1,1,1]);
});
test('CSV exports the received measurements, missing cells and safe quoted strings',()=>{
  const csv=telemetryCSV([normalizePacket(packet(4,{battery_v:7.123},{session_id:'=unsafe,"id"'}))]);
  assert.match(csv,/"7.123"/);
  assert.match(csv,/"'=unsafe,""id"""/);
  assert.match(csv,/,"",/);
  assert.equal(csv.split('\r\n').length,2);
});
test('every separate mock packet satisfies the same web contract',async()=>{
  const fixture=JSON.parse(await readFile(new URL('../data/telemetry.mock.json',import.meta.url),'utf8'));
  const s=createTelemetryStore(1800);
  for(const raw of fixture.packets)assert.equal(s.add(raw),true);
  assert.equal(s.gaps,0);
  assert.equal(s.history.length,fixture.packets.length);
  assert.ok(s.latest.data.solar_v>0);
});
test('the demonstration route starts at KubSU and remains near the launch site',async()=>{
  const fixture=JSON.parse(await readFile(new URL('../data/telemetry.mock.json',import.meta.url),'utf8'));
  const start=fixture.packets[0].data.gps;
  assert.deepEqual([start.latitude_deg,start.longitude_deg],config.map.launch);
  assert.ok(Math.abs(start.latitude_deg-45.01944)<.001);
  assert.ok(Math.abs(start.longitude_deg-39.03083)<.001);
  for(const {data:{gps}} of fixture.packets){
    assert.ok(Math.abs(gps.latitude_deg-start.latitude_deg)<.1);
    assert.ok(Math.abs(gps.longitude_deg-start.longitude_deg)<.1);
  }
});

test('v2 fields preserve zero, independent battery validity and source identity', () => {
  const source = {spacecraft_id:1, session_id:7, packet_id:44, uptime_ms:0, protocol_version:2};
  const p = normalizePacket(packet(8, {
    gps:{...gps, fix:'2d', altitude_m:9}, compass_heading_deg:0,
    magnetometer_uT:{x:0, y:-12.5, z:48.2},
    batteries:{1:{voltage_v:0, percent:101}, 2:{percent:0}, 3:{voltage_v:3.817, percent:20}},
    transistors:{1:0, 2:1, 3:true},
  }, {source}));
  assert.deepEqual(p.source, source);
  assert.deepEqual(p.data.batteries, {
    1:{voltage_v:0,percent:null},2:{voltage_v:null,percent:0},3:{voltage_v:3.817,percent:20},
  });
  assert.deepEqual(p.data.transistors, {1:0,2:1,3:null});
  assert.equal(p.data.compass_heading_deg, 0);
  assert.deepEqual(p.data.magnetometer_uT, {x:0,y:-12.5,z:48.2});
  assert.equal(p.data.gps.altitude_m, null);
  assert.equal(normalizePacket(packet(1, {compass_heading_deg:360})).data.compass_heading_deg, null);
  const csv = telemetryCSV([p]);
  assert.match(csv, /source_packet_id/);
  assert.match(csv, /battery_3_voltage_v/);
  assert.match(csv, /transistor_3/);
  assert.match(csv, /"3\.817"/);
});

test('a change of onboard session splits a route within one station session', () => {
  const source = {spacecraft_id:1,session_id:7,packet_id:2,uptime_ms:1,protocol_version:2};
  const points = [packet(10,{gps},{source}),packet(11,{gps},{source:{...source,session_id:8}})].map(normalizePacket);
  assert.deepEqual(trackSegments(points,10000).map(segment=>segment.length),[1,1]);
});
