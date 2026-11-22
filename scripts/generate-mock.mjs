import {readFile,writeFile} from 'node:fs/promises';
import {resolve} from 'node:path';
import {fileURLToPath,pathToFileURL} from 'node:url';

export const MOCK_SEED=0x4d4b4132;
const clamp=(value,min,max)=>Math.max(min,Math.min(max,value));
const quantize=(value,step)=>Number((Math.round(value/step)*step).toFixed(6));
function randomStream(seed){
  let state=seed>>>0;
  const uniform=()=>{
    state+=0x6d2b79f5;
    let value=state;
    value=Math.imul(value^(value>>>15),value|1);
    value^=value+Math.imul(value^(value>>>7),value|61);
    return ((value^(value>>>14))>>>0)/4294967296;
  };
  const normal=(sigma=1)=>{
    let value=-6;
    for(let i=0;i<12;i++)value+=uniform();
    return value*sigma;
  };
  return {uniform,normal};
}
// Irregular events, in packet indices. These are scenario inputs, not periodic drivers.
function eventLevel(index,events){
  return Math.max(0,...events.map(([start,end,level])=>{
    if(index<start||index>end)return 0;
    return level*Math.min(1,(index-start+1)/2,(end-index+1)/3);
  }));
}
function openCircuitVoltage(soc){
  // Illustrative 2S lithium-ion pack, not a calibration curve for a real battery.
  const curve=[[0,6],[.05,6.8],[.1,7],[.2,7.25],[.5,7.6],[.7,7.88],[.8,8.04],[.9,8.22],[1,8.4]];
  const upper=curve.findIndex(point=>point[0]>=soc);
  if(upper<=0)return curve[0][1];
  const [a,b]=[curve[upper-1],curve[upper]];
  return a[1]+(b[1]-a[1])*(soc-a[0])/(b[0]-a[0]);
}

export function buildMockTelemetry(template,seed=MOCK_SEED){
  const fixture=structuredClone(template);
  const power=randomStream(seed^0x31),imu=randomStream(seed^0x72),radio=randomStream(seed^0xb4);
  const origin=fixture.packets[0].data.gps;
  const radians=Math.PI/180;
  const loads=[[24,29,.22],[63,66,.28],[101,108,.19],[157,161,.25],[230,234,.3],[293,297,.24]];
  const shadows=[[32,46,.55],[79,89,.8],[146,171,.65],[241,258,.85],[304,324,.5]];
  const obstructions=[[48,53,5],[94,101,8],[169,175,6],[221,235,7],[319,323,9]];
  const disturbances=[[26,28,.7],[76,78,.45],[111,113,.9],[185,186,.65],[254,257,.5],[330,332,.8]];
  let soc=.89,polarization=.012,solar=5.66,powerDrift=0,temperature=23.1;
  let roll=3,pitch=-2,targetRoll=3,targetPitch=-2,nextAttitudeChange=20,yawRate=0;
  let shadowing=0,noiseFloor=-117.5;
  for(let i=0;i<fixture.packets.length;i++){
    const packet=fixture.packets[i],d=packet.data;
    const dt=i?(packet.timestamp_ms-fixture.packets[i-1].timestamp_ms)/1000:fixture.interval_ms/1000;
    const shadow=eventLevel(i,shadows),extraLoad=eventLevel(i,loads);
    powerDrift=.96*powerDrift+power.normal(.003);
    const panelTarget=5.66-.78*shadow+powerDrift-.035*extraLoad;
    solar+=(panelTarget-solar)*.4;
    d.solar_v=quantize(clamp(solar+power.normal(.014),0,6.1),.01);
    const chargeCurrent=clamp(.045*(1-.85*shadow)+power.normal(.002),0,.06);
    const loadCurrent=.14+extraLoad+power.normal(.006);
    const netCurrent=loadCurrent-chargeCurrent;
    soc=clamp(soc-netCurrent*dt/(3600*1.2),0,1);
    polarization+=(netCurrent*.09-polarization)*(1-Math.exp(-dt/18));
    d.battery_v=quantize(openCircuitVoltage(soc)-netCurrent*.2-polarization+power.normal(.002),.002);
    d.battery_percent=quantize(soc*100,.1);
    temperature+=(23+loadCurrent*13-temperature)*(1-Math.exp(-dt/180));
    d.temperature_c=quantize(temperature+power.normal(.025),.1);

    if(i>=nextAttitudeChange){
      targetRoll=clamp(imu.normal(8),-18,18);
      targetPitch=clamp(imu.normal(6),-14,14);
      nextAttitudeChange=i+18+Math.floor(imu.uniform()*32);
    }
    const rollRate=clamp((targetRoll-roll)*.18+imu.normal(.035),-7,7);
    const pitchRate=clamp((targetPitch-pitch)*.18+imu.normal(.035),-7,7);
    roll+=rollRate*dt;pitch+=pitchRate*dt;
    yawRate=.93*yawRate+imu.normal(.055);
    d.gyro_deg_s={
      x:quantize(rollRate+.09+(temperature-23)*.006+imu.normal(.025),.01),
      y:quantize(pitchRate-.055+imu.normal(.025),.01),
      z:quantize(yawRate+.13+imu.normal(.03),.01),
    };
    const disturbance=eventLevel(i,disturbances);
    const r=roll*radians,p=pitch*radians,g=9.80665;
    // Raw accelerometer includes gravity, rotated by the same attitude as the gyro.
    d.accel_m_s2={
      x:quantize(-g*Math.sin(p)+imu.normal(.035)+disturbance*imu.normal(.3),.001),
      y:quantize(g*Math.sin(r)*Math.cos(p)+imu.normal(.035)+disturbance*imu.normal(.3),.001),
      z:quantize(g*Math.cos(r)*Math.cos(p)+imu.normal(.045)+disturbance*imu.normal(.65),.001),
    };

    const gps=d.gps;
    const north=(gps.latitude_deg-origin.latitude_deg)*radians*6371000;
    const east=(gps.longitude_deg-origin.longitude_deg)*radians*6371000*Math.cos(origin.latitude_deg*radians);
    const up=gps.altitude_m-origin.altitude_m;
    const distance=Math.max(20,Math.hypot(north,east,up));
    shadowing=.88*shadowing+radio.normal(.85);
    noiseFloor=-117.5+.7*(noiseFloor+117.5)+radio.normal(.45);
    const fade=eventLevel(i,obstructions);
    const rssi=-67-18.5*Math.log10(distance/20)+shadowing-fade+radio.normal(.65);
    const interference=eventLevel(i,[[67,73,3],[192,198,5],[278,286,4]]);
    d.radio={
      rssi_dbm:quantize(clamp(rssi,-125,-40),1),
      snr_db:quantize(clamp(rssi-noiseFloor-interference+radio.normal(.4),-15,12),.25),
    };
  }
  fixture.description='Synthetic low-dynamics educational flight from KubSU. Seeded noise, load transients, irregular shadowing and coherent IMU attitude; not recorded flight data or hardware calibration.';
  fixture.seed=seed;
  return fixture;
}

if(process.argv[1]&&pathToFileURL(resolve(process.argv[1])).href===import.meta.url){
  const path=fileURLToPath(new URL('../data/telemetry.mock.json',import.meta.url));
  const fixture=buildMockTelemetry(JSON.parse(await readFile(path,'utf8')));
  await writeFile(path,JSON.stringify(fixture)+'\n');
  console.log(`Updated ${fixture.packets.length} synthetic packets (seed ${fixture.seed}).`);
}
