import {config} from './config.js?v=kubsu-sites-1';
import {createTelemetryStore, telemetryCSV} from './telemetry.js?v=real-data-2';
import {startMockSource, startSSESource} from './sources.js?v=transmission-1';
import {createTelemetryMap} from './map.js?v=route-clear-1';

const icons = {
  satellite:'<path d="m9 9 6-6 6 6-6 6zM3 15l6-6 6 6-6 6zM5 5l3 3m8 8 3 3M9 15l6-6M4 9a5 5 0 0 0 5-5M2 11a9 9 0 0 0 9-9"/>',
  activity:'<path d="M2 12h4l3-8 6 16 3-8h4"/>',
  settings:'<path d="M4 7h16M4 17h16"/><circle cx="9" cy="7" r="3"/><circle cx="15" cy="17" r="3"/>',
  arrowup:'<path d="M12 20V4m-6 6 6-6 6 6"/>',
  download:'<path d="M12 3v12m-5-5 5 5 5-5M4 15v5h16v-5"/>',
  stop:'<rect x="6" y="6" width="12" height="12" rx="1"/>',
  play:'<path d="m7 4 13 8-13 8z"/>',
  plus:'<path d="M12 5v14M5 12h14"/>',
  minus:'<path d="M5 12h14"/>',
  compass:'<path d="m12 3 6 17-6-4-6 4zM12 3v13"/>',
  target:'<circle cx="12" cy="12" r="6"/><path d="M12 2v4m0 12v4M2 12h4m12 0h4"/>',
  close:'<path d="m6 6 12 12M18 6 6 18"/>',
  globe:'<circle cx="12" cy="12" r="9"/><ellipse cx="12" cy="12" rx="4" ry="9"/><path d="M3 12h18"/>',
};
const icon = (name, extra='') => `<svg viewBox="0 0 24 24" class="icon ${extra}" aria-hidden="true">${icons[name] || icons.activity}</svg>`;
const hydrateIcons = (root=document) => root.querySelectorAll('[data-icon]').forEach(el => { el.innerHTML = icon(el.dataset.icon); });
hydrateIcons();


const requestedSource = new URLSearchParams(location.search).get('source');
const mode = requestedSource === 'sse' || requestedSource === 'mock' ? requestedSource : config.source;
const store = createTelemetryStore(config.maxHistory);
const state = {transmission:'unknown', commandPending:false, commandTarget:null, commandError:false, connection:'connecting', invalid:0, visible:[]};
let sourceController;
const map = createTelemetryMap(config);
const theme = getComputedStyle(document.body);
const palette = ['--chart-x','--chart-y','--chart-z'].map(token => theme.getPropertyValue(token).trim());
const format = (value, digits=1) => value == null ? '—' : value.toLocaleString('ru-RU', {minimumFractionDigits:digits, maximumFractionDigits:digits});
const packetPlurals = new Intl.PluralRules('ru-RU');
const packetCount = count => `${format(count,0)} ${{one:'пакет',few:'пакета',many:'пакетов',other:'пакета'}[packetPlurals.select(count)]}`;
const chartTime = timestamp => new Date(timestamp).toLocaleTimeString('ru-RU');
const chartDefinitions = {
  gyro:{name:'Угловая скорость',unit:'°/с',precision:3,labels:['Ось X','Ось Y','Ось Z'],read:p=>Object.values(p.data.gyro_deg_s),fallback:[-.6,.6]},
  accel:{name:'Ускорение',unit:'м/с²',precision:3,labels:['Ось X','Ось Y','Ось Z'],read:p=>Object.values(p.data.accel_m_s2),fallback:[-1,11]},
  voltage:{name:'Напряжение батареи',unit:'В',precision:2,labels:['Батарея'],read:p=>[p.data.battery_v],fallback:[0,10]},
  solar:{name:'Напряжение солнечных панелей',unit:'В',precision:2,labels:['Солнечные панели'],read:p=>[p.data.solar_v],fallback:[0,10]},
  signal:{name:'Уровень сигнала',unit:'dBm',precision:1,labels:['RSSI'],read:p=>[p.data.radio.rssi_dbm],fallback:[-120,-90]},
};
const chartNames = Object.fromEntries(Object.entries(chartDefinitions).map(([key,value])=>[key,value.name]));
const chartModels = new WeakMap();
function hideChartPoint(el){
  const model=chartModels.get(el);
  if(!model || !model.samples.length)return;
  model.tooltip.hidden=true;
  model.cursor.setAttribute('hidden','');
  el.removeAttribute('aria-describedby');
}

function showChartPoint(el,index,pointerY){
  const model=chartModels.get(el);
  if(!model || !model.samples.length)return;
  const {samples,type,left,top,w,h,width,height,tooltip,cursor,colors}=model;
  index=Math.max(0,Math.min(samples.length-1,index));
  const sample=samples[index];
  const x=left+w*(sample.time-model.start)/(model.end-model.start);
  cursor.querySelector('line').setAttribute('x1',x);
  cursor.querySelector('line').setAttribute('x2',x);
  cursor.querySelectorAll('circle').forEach((dot,s)=>{
    dot.setAttribute('cx',x);
    dot.setAttribute('cy',sample.points[s].y ?? 0);
    dot.style.display=sample.points[s].value===null?'none':'';
  });
  cursor.removeAttribute('hidden');
  const {unit,precision,labels}=chartDefinitions[type];
  tooltip.innerHTML=`<time class="mono" datetime="${new Date(sample.time).toISOString()}">${chartTime(sample.time)}</time>${sample.points.map((point,s)=>{
    const value=format(point.value,precision);
    return `<div class="chart-tooltip-row"><span class="chart-tooltip-label"><i style="background:${colors[s]}" aria-hidden="true"></i>${labels[s]}</span><span class="mono">${value} <span class="muted">${unit}</span></span></div>`;
  }).join('')}`;
  tooltip.hidden=false;
  tooltip.setAttribute('aria-live',document.activeElement===el?'polite':'off');
  el.setAttribute('aria-describedby',tooltip.id);
  model.index=index;

  const svgRect=model.svg.getBoundingClientRect(),wrapRect=el.getBoundingClientRect();
  const panelRect=el.closest('.chart-panel').getBoundingClientRect();
  const anchorX=svgRect.left-wrapRect.left+x/width*svgRect.width;
  const anchorY=pointerY===undefined?svgRect.top-wrapRect.top+(top+h/2)/height*svgRect.height:pointerY-wrapRect.top;
  const tooltipWidth=tooltip.offsetWidth,tooltipHeight=tooltip.offsetHeight;
  const preferredX=anchorX+12+tooltipWidth>el.clientWidth-8?anchorX-tooltipWidth-12:anchorX+12;
  tooltip.style.left=`${Math.max(8,Math.min(el.clientWidth-tooltipWidth-8,preferredX))}px`;
  tooltip.style.top=`${Math.max(panelRect.top-wrapRect.top+8,Math.min(panelRect.bottom-wrapRect.top-tooltipHeight-8,anchorY-tooltipHeight-12))}px`;
}

function inspectChartPointer(el,event){
  const model=chartModels.get(el);
  if(!model || !model.samples.length)return;
  const rect=model.svg.getBoundingClientRect();
  const x=(event.clientX-rect.left)*model.width/rect.width;
  const y=(event.clientY-rect.top)*model.height/rect.height;
  if(x<model.left||x>model.left+model.w||y<model.top||y>model.top+model.h){
    hideChartPoint(el);
    return;
  }
  const time=model.start+(x-model.left)/model.w*(model.end-model.start);
  const index=model.samples.reduce((best,sample,i)=>Math.abs(sample.time-time)<Math.abs(model.samples[best].time-time)?i:best,0);
  showChartPoint(el,index,event.clientY);
}

document.querySelectorAll('[data-chart]').forEach((el,index)=>{
  el.tabIndex=0;
  el.setAttribute('role','group');
  el.setAttribute('aria-label',`${chartNames[el.dataset.chart]}. Просмотр точек стрелками влево и вправо.`);
  el.dataset.tooltipId=`chart-tooltip-${index}`;
  el.addEventListener('pointermove',event=>inspectChartPointer(el,event));
  el.addEventListener('pointerdown',event=>inspectChartPointer(el,event));
  el.addEventListener('pointerleave',event=>{if(event.pointerType!=='touch')hideChartPoint(el);});
  el.addEventListener('pointercancel',()=>hideChartPoint(el));
  el.addEventListener('focus',()=>{
    const model=chartModels.get(el);
    if(model)showChartPoint(el,model.index??model.samples.length-1);
  });
  el.addEventListener('blur',()=>hideChartPoint(el));
  el.addEventListener('keydown',event=>{
    const model=chartModels.get(el);
    if(!model?.samples.length)return;
    if(event.key==='Escape'){
      hideChartPoint(el);
      event.stopPropagation();
    } else if(['ArrowLeft','ArrowRight','Home','End'].includes(event.key)){
      event.preventDefault();
      const index=event.key==='Home'?0:event.key==='End'?model.samples.length-1:(model.index??model.samples.length-1)+(event.key==='ArrowLeft'?-1:1);
      showChartPoint(el,index);
    }
  });
});
document.addEventListener('pointerdown',event=>{
  document.querySelectorAll('[data-chart]').forEach(el=>{if(!el.contains(event.target))hideChartPoint(el);});
});
document.addEventListener('keydown',event=>{
  if(event.key==='Escape')document.querySelectorAll('[data-chart]').forEach(hideChartPoint);
});
window.addEventListener('scroll',()=>document.querySelectorAll('[data-chart]').forEach(el=>{
  // Keyboard focus can itself scroll the chart into view. Keep its inspection open.
  const model=chartModels.get(el);
  if(document.activeElement===el&&model&&!model.tooltip.hidden)showChartPoint(el,model.index);
  else hideChartPoint(el);
}),{passive:true});

function renderChart(el){
  const type=el.dataset.chart, definition=chartDefinitions[type];
  const style=getComputedStyle(el);
  const width=el.clientWidth-parseFloat(style.paddingLeft)-parseFloat(style.paddingRight)||600,height=el.clientHeight||180;
  const fontSize=parseFloat(getComputedStyle(document.documentElement).fontSize)*.6875;
  const packets=state.visible.slice(-config.maxChartPoints);
  const values=packets.flatMap(definition.read).filter(value=>value!==null);
  let min=values.length?Math.min(...values):definition.fallback[0];
  let max=values.length?Math.max(...values):definition.fallback[1];
  const padding=Math.max((max-min)*.15, .05);
  min-=padding;max+=padding;
  const tickDigits=type==='signal'?0:max-min<.5?2:1;
  const labelLength=Math.max(...Array.from({length:5},(_,i)=>format(max-(max-min)*i/4,tickDigits).length));
  const left=Math.max(46,labelLength*fontSize*.64+12),right=10,top=fontSize+2,bottom=fontSize+18,w=Math.max(1,width-left-right),h=height-top-bottom;
  const start=packets[0]?.timestamp_ms??Date.now();
  const end=Math.max(start+1000,packets.at(-1)?.timestamp_ms??start+1000);
  const colors=definition.labels.map((_,s)=>palette[type==='voltage'?1:type==='signal'||type==='solar'?2:s]);
  const samples=packets.map(p=>({time:p.timestamp_ms,id:p.packet_id,
    points:definition.read(p).map(value=>({value,y:value===null?null:top+h*(1-(value-min)/(max-min))}))}));
  let grid='',paths='';
  for(let i=0;i<=4;i++){
    const y=top+h*i/4,value=max-(max-min)*i/4;
    grid+=`<line class="chart-grid" x1="${left}" y1="${y}" x2="${width-right}" y2="${y}"/>`;
    if(values.length)grid+=`<text x="${left-9}" y="${y+4}" text-anchor="end">${format(value,tickDigits)}</text>`;
  }
  const timeLabelWidth=(end-start<120000?8:5)*fontSize*.64;
  const timeTicks=w<timeLabelWidth*2+12?0:width<360||w<timeLabelWidth*5?2:4;
  for(let i=0;values.length&&i<=timeTicks;i++){
    const x=timeTicks?left+w*i/timeTicks:left+w;
    const options={hour:'2-digit',minute:'2-digit',...(end-start<120000?{second:'2-digit'}:{})};
    const time=new Date(timeTicks?start+(end-start)*i/timeTicks:end).toLocaleTimeString('ru-RU',options);
    grid+=`<text x="${x}" y="${height-6}" text-anchor="${i===timeTicks?'end':i===0?'start':'middle'}">${time}</text>`;
  }
  for(let s=0;s<definition.labels.length;s++){
    let d='',connected=false;
    samples.forEach((sample,i)=>{
      const y=sample.points[s].y;
      if(y===null){connected=false;return;}
      const previous=samples[i-1];
      if(previous&&(sample.time-previous.time>config.gapAfterMs||sample.id!==previous.id+1))connected=false;
      const x=left+w*(sample.time-start)/(end-start);
      const next=samples[i+1];
      if(!connected&&(!next||next.points[s].y===null||next.time-sample.time>config.gapAfterMs||next.id!==sample.id+1)){
        paths+=`<circle cx="${x}" cy="${y}" r="2" fill="${colors[s]}"/>`;
      }
      d+=`${connected?'L':'M'}${x.toFixed(2)} ${y.toFixed(2)} `; connected=true;
    });
    const dash=['','6 3','2 3'][s];
    paths+=`<path d="${d}" fill="none" stroke="${colors[s]}" stroke-width="1.65" stroke-dasharray="${dash}" stroke-linecap="round" stroke-linejoin="round"/>`;
  }
  const previousModel=chartModels.get(el);
  const selectedTime=previousModel?.samples[previousModel.index]?.time;
  const wasVisible=previousModel&&!previousModel.tooltip.hidden;
  const inspection=`<g class="chart-cursor" hidden aria-hidden="true"><line y1="${top}" y2="${top+h}"/>${colors.map(color=>`<circle r="3" fill="var(--surface)" stroke="${color}" stroke-width="1.8"/>`).join('')}</g>`;
  const empty=!values.length?`<rect x="${left}" y="${top+h/2-14}" width="${w}" height="28" fill="var(--surface)"/><text x="${left+w/2}" y="${top+h/2+4}" text-anchor="middle">${packets.length?'Нет измерений':'Ожидание данных'}</text>`:'';
  el.tabIndex=values.length?0:-1;
  el.removeAttribute('aria-describedby');
  el.innerHTML=`<svg class="telemetry-chart" viewBox="0 0 ${width} ${height}" role="img" aria-label="${definition.name}. ${values.length?`Пакетов: ${packets.length}`:packets.length?'Нет измерений':'Ожидание данных'}">${grid}${paths}${empty}${inspection}</svg><div class="chart-tooltip" id="${el.dataset.tooltipId}" role="tooltip" hidden></div>`;
  chartModels.set(el,{type,left,top,w,h,width,height,start,end,samples,colors,svg:el.querySelector('svg'),cursor:el.querySelector('.chart-cursor'),tooltip:el.querySelector('.chart-tooltip')});
  if(wasVisible&&samples.length){
    const index=samples.reduce((best,sample,i)=>Math.abs(sample.time-selectedTime)<Math.abs(samples[best].time-selectedTime)?i:best,0);
    showChartPoint(el,index);
  }
}
function renderAllCharts(){document.querySelectorAll('[data-chart]').forEach(renderChart);}
new ResizeObserver(renderAllCharts).observe(document.querySelector('main'));

const setText=(name,value)=>document.querySelectorAll(`[data-value="${name}"]`).forEach(el=>{el.textContent=value;});
function renderReadings(packet){
  const d=packet?.data,gps=d?.gps;
  const directions=['север','северо-восток','восток','юго-восток','юг','юго-запад','запад','северо-запад'];
  setText('coordinates',gps?.valid?`${format(gps.latitude_deg,5)}; ${format(gps.longitude_deg,5)}`:'—');
  setText('speed',format(gps?.speed_m_s));
  setText('course',format(gps?.course_deg));
  setText('direction',gps?.course_deg!=null?`(${directions[Math.round(gps.course_deg/45)%8]})`:'');
  setText('altitude',format(gps?.altitude_m,0));
  setText('vertical',format(gps?.vertical_speed_m_s));
  setText('satellites',format(gps?.satellites,0));
  setText('accuracy',format(gps?.accuracy_m));
  for(const key of ['battery_v','solar_v','temperature_c','battery_percent'])setText(key,format(d?.[key],key==='battery_percent'?0:2));
  setText('rssi_dbm',format(d?.radio.rssi_dbm,0));
  setText('snr_db',format(d?.radio.snr_db));
  document.querySelector('[data-battery-bar]').style.width=`${d?.battery_percent??0}%`;
  document.querySelector('[data-battery-bar]').parentElement.hidden=d?.battery_percent==null;
}
function renderView(){
  state.visible=store.history.slice();
  renderReadings(state.visible.at(-1));
  map.render(state.visible);
  renderAllCharts();
  renderStatus();
}
let renderTimer;
function scheduleRender(){
  if(renderTimer)return;
  renderTimer=setTimeout(()=>{renderTimer=null;renderView();},250);
}
function renderTransmission(){
  const button=document.querySelector('[data-transmission]');
  const stopped=state.transmission==='stopped';
  const available=Boolean(sourceController?.setTransmissionEnabled)&&state.connection!=='ended';
  const pending=state.commandPending;
  const stopping=state.commandTarget==='stopped';
  const label=pending?(stopping?'Остановка…':'Возобновление…'):state.commandError?(stopping?'Повторить остановку':'Повторить возобновление'):stopped?'Возобновить передачу':'Остановить передачу';
  button.dataset.state=pending?'pending':state.commandError?'error':available?state.transmission:'unknown';
  button.disabled=!available||pending;
  button.setAttribute('aria-busy',String(pending));
  button.setAttribute('aria-label',label);
  button.title=!available?'Управление МКА недоступно':pending?'Ожидание подтверждения МКА':state.commandError?'Команда не подтверждена. Повторите отправку.':stopped?'Передача остановлена; данные накапливаются на МКА':'Передача включена';
  if(button.dataset.label!==label){
    button.innerHTML=icon(pending?'activity':stopped?'play':'stop')+`<span>${label}</span>`;
    button.dataset.label=label;
  }
}
function renderStatus(){
  const latest=store.latest;
  const age=latest?Math.max(0,Math.floor((Date.now()-latest.timestamp_ms)/1000)):null;
  const stale=age!==null&&age*1000>config.staleAfterMs;
  const labels={connecting:'Подключение…',reconnecting:'Переподключение…',closed:'Соединение закрыто · обновите страницу',error:'Ошибка загрузки · обновите страницу',ended:'Нет новых данных'};
  let label=labels[state.connection]||(latest?(stale?'Нет свежих пакетов':'Приём данных'):'Ожидание телеметрии');
  if(state.transmission==='stopped'&&state.connection==='connected')label='Передача остановлена';
  document.querySelector('[data-stream-label]').textContent=label;
  document.querySelector('.reception-status').classList.toggle('is-attention',state.transmission==='stopped'||stale||state.connection!=='connected'||!latest);
  const warning=document.querySelector('[data-data-warning]');
  warning.textContent=state.invalid?`Отклонено некорректных пакетов: ${state.invalid}`:'';
  warning.hidden=!state.invalid;
  document.querySelector('[data-export]').disabled=!store.history.length;
  const positionPacket=[...state.visible].reverse().find(p=>p.data.gps.valid);
  const gpsStale=positionPacket&&(!state.visible.at(-1)?.data.gps.valid||Date.now()-positionPacket.timestamp_ms>config.staleAfterMs);
  document.querySelector('[data-gps-age-label]').textContent=gpsStale?'Последняя позиция':'Позиция';
  setText('gps-age',positionPacket?`${Math.max(0,Math.floor((Date.now()-positionPacket.timestamp_ms)/1000))} с назад`:'Нет данных');
  document.querySelector('[data-value="gps-age"]').classList.toggle('is-stale',Boolean(gpsStale));
  const gpsLegend=document.querySelector('[data-map-gps]');
  gpsLegend.classList.toggle('is-current',Boolean(positionPacket&&!gpsStale));
  gpsLegend.classList.toggle('is-stale',Boolean(gpsStale));
  document.querySelector('[data-map-gps-label]').textContent=positionPacket?(gpsStale?'GPS устарел':'GPS'):'Нет GPS';
  map.refresh();
  renderTransmission();
}
function toast(message){
  let el=document.querySelector('.toast');
  if(!el){el=document.createElement('div');el.className='toast';el.setAttribute('role','status');document.body.append(el);}
  el.textContent=message;el.hidden=false;clearTimeout(toast.timer);toast.timer=setTimeout(()=>el.hidden=true,4000);
}
function downloadCSV(){
  const history=store.history.slice();
  if(!history.length)return;
  const url=URL.createObjectURL(new Blob(['\uFEFF'+telemetryCSV(history)],{type:'text/csv;charset=utf-8'}));
  const a=document.createElement('a');a.href=url;a.download=`mka-${mode}-${new Date().toISOString().slice(0,10)}.csv`;a.click();
  setTimeout(()=>URL.revokeObjectURL(url),1000);
  toast(`CSV: ${packetCount(history.length)}`);
}
document.querySelector('[data-export]').addEventListener('click',downloadCSV);
document.querySelector('[data-transmission]').addEventListener('click',async()=>{
  if(state.commandPending||!sourceController?.setTransmissionEnabled||state.connection==='ended')return;
  const enabled=state.commandError?state.commandTarget==='transmitting':state.transmission==='stopped';
  state.commandTarget=enabled?'transmitting':'stopped';
  state.commandPending=true;state.commandError=false;renderTransmission();
  try{
    const confirmed=await sourceController.setTransmissionEnabled(enabled);
    if(!['transmitting','stopped'].includes(confirmed))throw new Error('Команда не подтверждена');
    state.transmission=confirmed;
  }catch{state.commandError=true;}
  finally{state.commandPending=false;renderStatus();}
});
renderView();renderStatus();
const handlers={
  packet(raw){
    try{if(store.add(raw)){scheduleRender();renderStatus();}}
    catch{handlers.invalid();}
  },
  status(value){state.connection=value;renderStatus();},
  transmission(value){state.transmission=value;renderStatus();},
  invalid(){state.invalid++;renderStatus();},
};
try{
  sourceController=mode==='mock'?await startMockSource(config,handlers):startSSESource(config,handlers);
}catch{state.connection='error';renderStatus();}
renderStatus();
setInterval(renderStatus,1000);
window.addEventListener('pagehide',()=>sourceController?.stop());
window.addEventListener('pageshow',event=>{if(event.persisted)location.reload();});
