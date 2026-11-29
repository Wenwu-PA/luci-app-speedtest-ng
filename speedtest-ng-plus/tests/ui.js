// SPDX-License-Identifier: GPL-3.0-only
// Deterministic DOM/RPC/clock fixture, no browser or network required.
const assert = require('node:assert/strict');
const fsNode = require('node:fs');
const source = fsNode.readFileSync(__dirname+'/../htdocs/luci-static/resources/view/speedtest-ng-plus/index.js','utf8');
const nodes=[];let now=0,seq=0,active=false,fail=false,starts=0,retryAfter=0,saved=null;
let state={mode:'vpn',status:'done',stage:'done',download_mbit:347.42,upload_mbit:162.9,live_mbit:162.9};
const timers=new Map(), frames=new Map();
function later(fn,delay){const id=++seq;timers.set(id,{fn,at:now+delay});return id;}
function clear(id){timers.delete(id);}
function raf(fn){const id=++seq;frames.set(id,fn);return id;}
function caf(id){frames.delete(id);}
async function advance(ms){
 const end=now+ms;
 while(now<end){
  now=Math.min(end,now+16);
  const work=[...frames];frames.clear();for(const [,f] of work)f(now);
  for(const [id,t] of [...timers])if(t.at<=now&&timers.has(id)){timers.delete(id);await t.fn();}
  await Promise.resolve();
 }
}
function E(tag,attrs,children){const n={tag,attrs,children:Array.isArray(children)?children:[],textContent:typeof children==='string'?children:'',style:{},isConnected:true,className:attrs.class||'',disabled:false,value:attrs.value||'',append(...x){this.children.push(...x)},replaceChildren(...x){this.children=x},addEventListener(name,fn){this[name]=fn;},checkValidity(){return true}};nodes.push(n);return n;}
const rpc={exec:async(_,args)=>{
 let value;
 switch(args[0]){
 case 'status':if(fail)throw Error('XHR timeout');value={busy:active,state,retry_after:retryAfter,forkop:true};break;
 case 'history':value=[{mode:'vpn',download_mbit:347.42,upload_mbit:162.9}];break;
 case 'start':starts++;active=true;state={mode:args[1],status:'running',stage:'download',live_mbit:0};value={ok:true};break;
 case 'stop':active=false;state={...state,status:'cancelled'};value={ok:true};break;
 case 'logs':value={log:''};break;
 case 'settings':saved=args.slice(1);retryAfter=0;value={ok:true};break;
 default:throw Error(args[0]);
 }
 return {code:0,stdout:JSON.stringify(value)};
}};
const view=new Function('view','fs','ui','uci','E','document','navigator','window','performance','setTimeout','clearTimeout','requestAnimationFrame','cancelAnimationFrame',source)({extend:x=>x},rpc,{}, {get:()=>null,load:async()=>null},E,{documentElement:{lang:'en'},hidden:false},{language:'en'},{matchMedia:()=>({matches:false})},{now:()=>now},later,clear,raf,caf);
(async()=>{
 view.render(await view.load());
 const speed=nodes.find(n=>n.attrs.class==='st-vector-number'),btn=x=>nodes.find(n=>n.tag==='button'&&n.textContent===x);
 assert.ok(nodes.some(n=>n.tag==='option'&&n.textContent==='PPCOM'));
 assert.ok(nodes.some(n=>n.tag==='option'&&n.textContent==='МТС · Санкт-Петербург · DIRECT'));
 assert.ok(nodes.some(n=>n.tag==='div'&&n.textContent==='Server'));
 assert.ok(nodes.some(n=>n.tag==='option'&&n.textContent==='Helsinki · Hetzner · VPN'));
 assert.ok(nodes.some(n=>n.tag==='option'&&n.textContent==='Prits · RU'));
 assert.ok(nodes.some(n=>n.tag==='option'&&n.textContent==='Rome · GARR · VPN'));
 assert.ok(nodes.some(n=>n.tag==='option'&&n.textContent==='Tokyo · A573 · VPN'));
 const vector=new Function(source.slice(source.indexOf('function vector'),source.indexOf('return view.extend'))+';return vector;')();
 for(let row=0;row<6;row++)for(let v of [0,1,10,250,499,500,1000]){
  const parts=vector(v,500,row);assert.equal(parts.join('').length,60);
  if(v===0)assert.equal(parts[4],'.'.repeat(60));
  assert.equal(parts[4].length,vector(v,500,0)[4].length,'all six rows share the same rectangular edge');
  assert.equal(parts[3].length,v>0?1:0);
 }
 assert.equal(speed.textContent,'0.00');
 assert.ok(nodes.some(n=>n.tag==='h2'&&n.textContent==='Speedtest by Wenwu'));
 await btn('Start').attrs.click();
 state.live_mbit=300;await advance(400);assert.ok(Number(speed.textContent)>0&&Number(speed.textContent)<300,'intermediate speed');await advance(1000);assert.equal(speed.textContent,'300.00');
 state={...state,stage:'upload',download_mbit:350,live_mbit:180};await advance(1300);assert.equal(speed.textContent,'180.00');
 fail=true;await advance(350);assert.equal(speed.textContent,'180.00');assert.ok(btn('Start').disabled);
 await btn('Start').attrs.click();assert.equal(starts,1);
 fail=false;await advance(350);
 active=false;state={...state,status:'done',stage:'done',upload_mbit:170,live_mbit:170};
 await advance(700);assert.equal(speed.textContent,'170.00');
 await advance(1700);assert.equal(speed.textContent,'0.00');
 assert.ok(nodes.some(n=>n.tag==='strong'&&n.textContent==='350.00 Mbit/s'));
 await advance(4500);assert.equal(speed.textContent,'0.00');
 await btn('Start').attrs.click();state={...state,backend:'iperf3',live_mbit:210};await advance(1300);assert.equal(speed.textContent,'210.00');
 assert.ok(nodes.some(n=>n.tag==='strong'&&n.textContent==='210.00 Mbit/s'));
 assert.ok(nodes.some(n=>n.textContent==='TCP RTT (under load)'));
 active=false;state={...state,status:'done',stage:'done',upload_mbit:210,ping_ms:7.5,jitter_ms:0.8,latency_type:'tcp_connect',jitter_type:'tcp_connect'};await advance(350);
 assert.ok(nodes.some(n=>n.textContent==='TCP connection time'));
 assert.ok(nodes.some(n=>n.textContent==='TCP connection jitter'));
 await btn('Start').attrs.click();state.live_mbit=275;await advance(1600);assert.equal(speed.textContent,'275.00');
 await btn('Stop').attrs.click();await advance(800);assert.equal(speed.textContent,'0.00');
 retryAfter=120;await advance(2200);assert.ok(btn('Start').disabled);await btn('Start').attrs.click();assert.equal(starts,3);
 retryAfter=0;await advance(2200);assert.ok(!btn('Start').disabled);
 const preset=nodes.find(n=>n.tag==='select'&&n.children.some(c=>c.textContent==='PPCOM'));
 const url=nodes.find(n=>n.attrs.type==='url');
 preset.value='0';preset.change();await btn('Save').attrs.click();
 assert.equal(saved.join('|'),'librespeed|https://speedtest.59telecom.ru/backend|17890||');
 const engine=nodes.find(n=>n.tag==='select'&&n.children.some(c=>c.textContent==='LibreSpeed'));
 const port=nodes.find(n=>n.attrs.type==='number');
 const pass=nodes.find(n=>n.attrs.type==='password');
 assert.ok(engine&&port&&pass,'manual settings must remain visible with Forkop');
 assert.equal(engine.value,'librespeed');assert.equal(url.value,'https://speedtest.59telecom.ru/backend');
 preset.value='custom';preset.change();url.value='';await btn('Save').attrs.click();
 assert.equal(saved[1],'https://speedtest.59telecom.ru/backend');
 preset.value='auto';preset.change();await btn('Save').attrs.click();
 port.value='12345';await btn('Save').attrs.click();
 assert.equal(saved.join('|'),'auto|https://speedtest.59telecom.ru/backend|12345||');
 preset.value=String(preset.children.find(c=>c.textContent==='МТС · Санкт-Петербург · DIRECT').attrs.value);preset.change();await btn('Save').attrs.click();
 assert.equal(saved.join('|'),'iperf3|iperf3://spbst.st.mtsws.net:3333|12345||');
 preset.value=String(preset.children.find(c=>c.textContent==='Швеция · Älvsjö · iPerf3 VPN').attrs.value);preset.change();await btn('Save').attrs.click();
 assert.equal(saved.join('|'),'iperf3|iperf3://iperf.fegis.nu:5201|12345||');
 console.log('PASS: six-row gauge, branding, live samples, RPC timeout, final hold/reset, idle polling, rapid restart, cancellation');
})().catch(e=>{console.error(e);process.exitCode=1;});
