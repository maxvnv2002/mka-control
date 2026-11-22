import test from 'node:test';
import assert from 'node:assert/strict';
import {readFile} from 'node:fs/promises';
import {buildMockTelemetry,MOCK_SEED} from '../scripts/generate-mock.mjs';

const fixture=JSON.parse(await readFile(new URL('../data/telemetry.mock.json',import.meta.url),'utf8'));
const data=fixture.packets.map(p=>p.data);
const mean=values=>values.reduce((sum,value)=>sum+value,0)/values.length;
function correlation(a,b){
  const ma=mean(a),mb=mean(b);
  return a.reduce((sum,value,i)=>sum+(value-ma)*(b[i]-mb),0)/Math.sqrt(
    a.reduce((sum,value)=>sum+(value-ma)**2,0)*b.reduce((sum,value)=>sum+(value-mb)**2,0));
}

test('mock regeneration is reproducible and preserves the route and packet timeline',()=>{
  const before=structuredClone(fixture);
  assert.deepEqual(buildMockTelemetry(fixture),fixture);
  const alternate=buildMockTelemetry(fixture,MOCK_SEED+1);
  assert.deepEqual(fixture,before,'generation must not mutate its input');
  assert.notDeepEqual(alternate.packets.map(p=>p.data),data,'another seed must change measurements');
  const routeAndTime=({data:{gps},...envelope})=>({...envelope,gps});
  assert.deepEqual(alternate.packets.map(routeAndTime),fixture.packets.map(routeAndTime));
});

test('the low-dynamics example stays within its documented physical envelope',()=>{
  const inRange=(value,min,max)=>Number.isFinite(value)&&value>=min&&value<=max;
  for(const d of data){
    assert.ok(inRange(d.battery_v,7.5,8.4));
    assert.ok(inRange(d.solar_v,3,6.5));
    assert.ok(inRange(d.battery_percent,0,100));
    assert.ok(inRange(d.temperature_c,15,35));
    assert.ok(inRange(d.radio.rssi_dbm,-125,-40));
    assert.ok(inRange(d.radio.snr_db,-15,15));
    for(const value of Object.values(d.gyro_deg_s))assert.ok(inRange(value,-10,10));
    assert.ok(inRange(Math.hypot(...Object.values(d.accel_m_s2)),9,10.5));
  }
  const gravitySamples=data.filter(d=>Math.abs(Math.hypot(...Object.values(d.accel_m_s2))-9.80665)<.2);
  assert.ok(gravitySamples.length/data.length>.95,'quiet accelerometer measurements should include about 1 g');
});

test('load transients recover in voltage while stored battery charge decreases',()=>{
  for(let i=1;i<data.length;i++)assert.ok(data[i].battery_percent<=data[i-1].battery_percent);
  const consumed=data[0].battery_percent-data.at(-1).battery_percent;
  assert.ok(consumed>.5&&consumed<5,'a short example should consume a small part of the pack');
  for(const [before,dip,recovered] of [[20,26,33],[60,65,70],[98,105,113]]){
    assert.ok(data[before].battery_v-data[dip].battery_v>.025,'load produces a visible voltage sag');
    assert.ok(data[recovered].battery_v-data[dip].battery_v>.025,'voltage recovers after the load');
    assert.ok(data[recovered].battery_percent<=data[before].battery_percent,'recovery must not create charge');
  }
});

test('accelerometer changes follow the same attitude changes as the gyroscope',()=>{
  const dx=data.slice(1).map((d,i)=>d.accel_m_s2.x-data[i].accel_m_s2.x);
  const dy=data.slice(1).map((d,i)=>d.accel_m_s2.y-data[i].accel_m_s2.y);
  assert.ok(correlation(data.slice(1).map(d=>d.gyro_deg_s.x),dy)>.6);
  assert.ok(correlation(data.slice(1).map(d=>-d.gyro_deg_s.y),dx)>.6);
});

test('both initial and complete chart histories avoid a repeating waveform',()=>{
  const series={
    battery:d=>d.battery_v,solar:d=>d.solar_v,rssi:d=>d.radio.rssi_dbm,
    ...Object.fromEntries(['x','y','z'].flatMap(axis=>[
      [`gyro ${axis}`,d=>d.gyro_deg_s[axis]],[`accel ${axis}`,d=>d.accel_m_s2[axis]],
    ])),
  };
  // A repeated sine remains strongly correlated at its period, even after
  // taking differences to remove a slow discharge or distance trend.
  for(const count of [fixture.initial_packets,data.length]){
    for(const [name,get] of Object.entries(series)){
      const values=data.slice(0,count).map(get);
      const delta=values.slice(1).map((value,i)=>value-values[i]);
      for(let lag=6;lag<=Math.min(60,Math.floor(delta.length/2));lag++){
        const similarity=correlation(delta.slice(lag),delta.slice(0,-lag));
        assert.ok(similarity<.7,`${name}: repeating changes at lag ${lag} in ${count} samples`);
      }
    }
  }
});
