'use strict';
const $=id=>document.getElementById(id);
const bridge=window.chrome?.webview;
const post=(...args)=>{if(bridge)bridge.postMessage(args.map(v=>encodeURIComponent(String(v))).join('|'))};
const address=$('computer-address-input'),port=$('viewer-port'),password=$('viewer-password'),video=$('viewer-video');
let connecting=false;
function connect(){
 if(connecting)return;
 connecting=true;$('connect-btn').disabled=true;
 $('viewer-status').textContent='Starting a verified connection…';
 post('connect',address.value,port.value,password.value,video.value);password.value='';
}
if(bridge)bridge.addEventListener('message',({data:s})=>{
 if(s.type==='viewer'){
  if(s.initialize){address.value=s.address;port.value=String(s.port);video.value=s.video;
   if(!s.h264){video.value='jpeg';video.disabled=true;}
   const list=$('saved-computers');
   if(s.contacts.length){list.replaceChildren();list.className='w-full rounded border border-light-outline-variant bg-light-surface-container-lowest divide-y divide-light-surface-container overflow-hidden';
     s.contacts.forEach((c,i)=>{const button=document.createElement('button');button.type='button';button.className='w-full flex items-center justify-between gap-gutter-md p-gutter-md text-left hover:bg-light-surface-container-low';const label=document.createElement('span');label.className='font-body text-body-md truncate';label.textContent=c.name;const ip=document.createElement('span');ip.className='font-mono text-mono-md shrink-0';ip.textContent=c.address+':'+c.port;button.append(label,ip);button.addEventListener('click',()=>{address.value=c.address;port.value=String(c.port);password.value='';address.focus()});list.append(button)});
   }
  }
  $('viewer-status').textContent=s.status;
  connecting=false;$('connect-btn').disabled=false;
 }else if(s.type==='paste'){address.value=s.address;address.focus();if(s.status)$('viewer-status').textContent=s.status;}
});
$('connect-btn').addEventListener('click',connect);
$('paste-address-btn').addEventListener('click',()=>post('paste'));
for(const field of [address,port,password])field.addEventListener('keydown',e=>{if(e.key==='Enter'){e.preventDefault();connect()}});
post('ready');
