'use strict';
const $=id=>document.getElementById(id);
const bridge=window.chrome?.webview;
const post=(...values)=>{if(bridge)bridge.postMessage(values.map(v=>encodeURIComponent(String(v))).join('|'))};
let sharing=false, stopping=false, actionPending=false, addressKey='', monitorKey='', selectedAddress=-1;
const monitor=$('monitor-select'), quality=$('quality-select'), port=$('host-port'), password=$('host-password');
function icon(name,classes){const el=document.createElement('span');el.className='material-symbols-outlined '+classes;el.setAttribute('aria-hidden','true');el.textContent=name;return el}
function showAddresses(rows,index) {
 const key=JSON.stringify(rows);
 if(key!==addressKey){
  addressKey=key;$('address-list').replaceChildren();
  if(!rows.length){const li=document.createElement('li');li.className='p-gutter-md font-body text-body-sm text-light-on-surface-variant';li.textContent='No active IPv4 addresses found. Connect and refresh.';$('address-list').append(li)}
  rows.forEach((row,i)=>{
   const li=document.createElement('li');li.className='address-item px-gutter-md py-gutter-sm flex items-center justify-between gap-gutter-md cursor-pointer transition-colors duration-state-change';li.setAttribute('role','option');li.tabIndex=0;
   const left=document.createElement('div');left.className='flex items-center gap-gutter-sm min-w-0';
   const label=document.createElement('span');label.className='font-body text-body-md truncate';label.textContent=row.name;
   const name=row.name.toLowerCase(),symbol=name.includes('tailscale')?'vpn_lock':name.includes('wi-fi')||name.includes('wifi')?'wifi':'lan';
   left.append(icon(symbol,'text-body-md text-light-primary shrink-0'),label);
   const ip=document.createElement('span');ip.className='font-mono text-mono-md tabular-nums shrink-0';ip.textContent=row.ip;
   li.append(left,ip);li.addEventListener('click',()=>post('select-address',i));li.addEventListener('keydown',e=>{if(e.key==='Enter'||e.key===' '){e.preventDefault();post('select-address',i)}});
   $('address-list').append(li);
  });
 }
 selectedAddress=index;
 [...$('address-list').querySelectorAll('.address-item')].forEach((li,i)=>{
  li.setAttribute('aria-selected',String(i===index));
  li.classList.toggle('bg-light-secondary-container',i===index);li.classList.toggle('text-light-on-secondary-container',i===index);
  li.classList.toggle('text-light-on-surface',i!==index);li.classList.toggle('hover:bg-light-surface-container-low',i!==index);
 });
 $('copy-ip-btn').disabled=index<0;
}
function showMonitors(rows,index){
 const key=JSON.stringify(rows);if(key===monitorKey)return;monitorKey=key;monitor.replaceChildren();
 rows.forEach((name,i)=>{const o=document.createElement('option');o.value=String(i);o.textContent=name;monitor.append(o)});
 if(index>=0&&index<rows.length)monitor.value=String(index);
}
function applyState(state) {
 if(state.type!=='host')return;
 sharing=Boolean(state.running);stopping=Boolean(state.stopping);actionPending=false;
 $('host-subtitle').textContent=state.status;
 $('host-badge-text').textContent=stopping?'Stopping':state.connected?'Connected':sharing?'Sharing':'Ready';
 $('start-sharing-label').textContent=sharing?'Stop sharing':'Start sharing';
 $('start-sharing-btn').disabled=stopping||(!sharing&&!state.monitors.length);
 $('disconnect-viewer-btn').disabled=!state.disconnect;
 $('copy-ip-label').textContent=state.copyText;
 for(const field of [port,quality,password,monitor])field.disabled=sharing;
 if(state.initialize){port.value=state.port;quality.value=String(state.quality);}
 showAddresses(state.addresses,state.selectedAddress);showMonitors(state.monitors,state.selectedMonitor);
}
if(bridge)bridge.addEventListener('message',e=>applyState(e.data));
$('start-sharing-btn').addEventListener('click',()=>{if(stopping||actionPending)return;actionPending=true;$('start-sharing-btn').disabled=true;if(sharing)post('stop');else {post('start',port.value,quality.value,password.value,monitor.value);password.value=''}});
$('disconnect-viewer-btn').addEventListener('click',()=>post('disconnect'));
$('agent-chat').addEventListener('click',()=>post('chat'));
$('copy-ip-btn').addEventListener('click',()=>{if(selectedAddress>=0)post('copy',selectedAddress)});
$('refresh-ip-btn').addEventListener('click',()=>post('refresh'));
$('received-files-btn').addEventListener('click',()=>post('received'));
post('ready');
