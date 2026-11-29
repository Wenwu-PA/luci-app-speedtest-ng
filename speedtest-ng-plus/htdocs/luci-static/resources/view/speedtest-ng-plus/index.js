'use strict';
'require view';
'require fs';
'require poll';
'require ui';
'require uci';

const helper = '/usr/share/speedtest-ng-plus/helper';
const lang = ((document.documentElement.lang || navigator.language || '').toLowerCase().startsWith('ru'));
const tr = (en, ru) => lang ? ru : en;
const call = (args) => fs.exec(helper, args).then(r => {
    let result; try { result = JSON.parse(r.stdout || '{}'); } catch(e) { throw new Error(r.stderr || 'Invalid response'); }
    if (r.code || result.error) throw new Error(result.error || r.stderr || 'RPC failed');
    return result;
});
const fmt = (n, unit) => typeof n === 'number' && isFinite(n) ? n.toFixed(2) + ' ' + unit : '—';
const el = (tag, attrs, children) => E(tag, attrs || {}, children == null ? [] : children);
const button = (label, fn, primary) => el('button', {'class': 'cbi-button '+(primary?'cbi-button-action':'cbi-button-neutral'), 'type':'button','click':fn}, label);
const text = (n,v) => { n.textContent = v; };
const stageNames = { route:tr('Route','Маршрут'), latency:tr('Latency','Задержка'), download:tr('Download','Загрузка'), upload:tr('Upload','Отдача'), done:tr('Complete','Готово') };

// ASCII gauge with interpolation in the browser only. No canvas or dependencies.
function gauge(speed, max) {
    const w=61,h=16,cx=30,cy=15,rx=29,ry=14,ratio=Math.max(0,Math.min(1,speed/max));
    const rows=[];
    for(let y=0;y<h;y++) {
        let line='';
        for(let x=0;x<w;x++) {
            const xx=(x-cx)/rx, yy=(cy-y)/ry, r=Math.sqrt(xx*xx+yy*yy), angle=(Math.PI-Math.atan2(yy,xx))/Math.PI;
            if(r>.89&&r<1.08)line+=ratio>0&&angle<=ratio?'#':'.';
            else line+=' ';
        }
        rows.push(line);
    }
    return rows.join('\n');
}
return view.extend({
    load:function(){return Promise.all([uci.load('speedtest-ng-plus'),call(['status']),call(['history'])]);},
    render:function(data){
        let selected='direct', busy=false, currentTab='test', lastHistory=data[2], lastState=data[1];
        const error=el('div',{'role':'alert','style':'margin:8px 0;color:var(--error-color,#d66)'},'');
        const speed=el('div',{'style':'font-size:2.4rem;font-weight:600;letter-spacing:-.04em'},'—');
        const arc=el('pre',{'style':'margin:0;background:none;border:0;color:var(--primary-color,#7898db);font:clamp(6px,1.1vw,13px)/1.05 monospace;white-space:pre;overflow:hidden;text-align:center'},gauge(0,500));
        const scale=el('div',{'style':'opacity:.65;font-size:.85rem'},'0 — 500 Mbit/s');
        const stage=el('div',{'style':'opacity:.75;margin:4px 0'},tr('Ready','Готов к тесту'));
        const route=el('div',{'style':'overflow-wrap:anywhere;opacity:.85'},'—');
        const rows=[['download_mbit',tr('Download','Загрузка'),'Mbit/s'],['upload_mbit',tr('Upload','Отдача'),'Mbit/s'],['ping_ms',tr('HTTP latency','HTTP-задержка'),'ms'],['jitter_ms',tr('Jitter','Джиттер'),'ms'],['failed_probes',tr('Failed HTTP probes','Ошибки HTTP-проб'),'']];
        const metrics=rows.map(([k,label,unit])=>{let n=el('strong',{'style':'font-size:1.2rem'},'—');return {k,unit,n,row:el('div',{'class':'st-metric'},[el('span',{},label),n])};});
        const modes=['direct','vpn'].map(m=>button(m.toUpperCase(),()=>{selected=m;syncButtons();},false));
        const start=button(tr('Start','Начать'),()=>{text(error,'');busy=true;syncButtons();call(['start',selected]).then(refresh).catch(e=>{busy=false;text(error,e.message);syncButtons();});},true);
        const stop=button(tr('Stop','Остановить'),()=>call(['stop']).catch(e=>text(error,e.message)),false);
        const table=el('div',{'class':'table'});
        function historyView(){
            const header=el('div',{'class':'tr table-titles'},[tr('Time','Время'),tr('Mode','Режим'),tr('Down','Загрузка'),tr('Up','Отдача'),tr('Latency','Задержка'),tr('Exit IP','Внешний IP')].map(x=>el('div',{'class':'th'},x)));
            const items=lastHistory.slice().reverse().slice(0,currentTab==='test'?5:50).map(r=>el('div',{'class':'tr'},[r.timestamp||'—',(r.mode||'').toUpperCase()+(r.status==='error'?' · '+tr('Failed','Ошибка'):r.warning?' · !':''),fmt(r.download_mbit,'Mbit/s'),fmt(r.upload_mbit,'Mbit/s'),fmt(r.ping_ms,'ms'),r.exit_ip||'—'].map(x=>el('div',{'class':'td'},x))));
            table.replaceChildren(header,...items);
        }
        function syncButtons(){modes.forEach((b,i)=>{b.disabled=busy;b.className='cbi-button '+(['direct','vpn'][i]===selected?'cbi-button-action':'cbi-button-neutral');});start.disabled=busy;stop.disabled=!busy;}
        let frame=0, displayed=0, target=0, gaugeMax=500, renderedArc='', lastFrame=0;
        const reduced=window.matchMedia('(prefers-reduced-motion: reduce)');
        function drawGauge(v){displayed=v;const a=gauge(v,gaugeMax);if(a!==renderedArc){text(arc,a);renderedArc=a;}text(speed,fmt(v,'Mbit/s'));}
        function animateGauge(v,max){if(v===target&&max===gaugeMax)return; if(frame)cancelAnimationFrame(frame);frame=0;target=v;gaugeMax=max;text(scale,'0 — '+max+' Mbit/s');if(reduced.matches||document.hidden||!arc.isConnected){drawGauge(v);return;}const from=displayed,t0=performance.now(),duration=550;lastFrame=0;function tick(now){frame=0;if(!arc.isConnected)return;const p=Math.min(1,(now-t0)/duration);if(p===1||now-lastFrame>=32){drawGauge(from+(v-from)*(1-Math.pow(1-p,3)));lastFrame=now;}if(p<1)frame=requestAnimationFrame(tick);}frame=requestAnimationFrame(tick);}
        function show(s){busy=!!s.busy;const r=s.state||{};let v=Number(r.live_mbit)||0;if(!busy&&r.status==='done')v=Number(r.download_mbit)||0;const peak=Math.max(v,Number(r.download_mbit)||0,Number(r.upload_mbit)||0);const max=Math.max(500,Math.ceil(peak/250)*250,busy?gaugeMax:500);animateGauge(v,max);text(stage,(r.mode?r.mode.toUpperCase()+' · ':'')+(stageNames[r.stage]||tr('Ready','Готов'))+(r.status==='cancelled'?' · '+tr('Cancelled','Отменено'):r.status==='error'?' · '+tr('Failed','Ошибка'):''));text(route,[r.server,r.location,r.exit_ip].filter(Boolean).join(' · ')||'—');metrics.forEach(x=>text(x.n,x.k==='failed_probes'?(typeof r.failed_probes==='number'?r.failed_probes+' / '+r.probe_count:'—'):fmt(r[x.k],x.unit)));if(r.error||r.warning)text(error,r.error||r.warning);else if(r.status==='running'||r.status==='done')text(error,'');syncButtons();}
        function refresh(){return call(['status']).then(s=>{const was=busy;lastState=s;show(s);if(was&&!busy)return call(['history']).then(h=>{lastHistory=h;historyView();});}).catch(e=>{busy=false;syncButtons();text(error,e.message);});}
        const test=el('div',{},[el('div',{'class':'st-controls'},modes),el('section',{'class':'cbi-section st-box'},[el('div',{'class':'st-layout'},[el('div',{'style':'text-align:center;min-width:0;padding:12px'},[arc,scale,stage,speed]),el('div',{},metrics.map(x=>x.row))]),el('div',{'class':'st-controls'},[start,stop]),el('div',{'class':'st-meta'},[el('strong',{},tr('Endpoint / route','Сервер / маршрут')),route])])]);
        const htitle=el('h3',{},tr('History','История'));
        const exportBtn=button(tr('Export JSON','Экспорт JSON'),()=>{const a=document.createElement('a'), url=URL.createObjectURL(new Blob([JSON.stringify(lastHistory,null,2)],{type:'application/json'}));a.href=url;a.download='speedtest-ng-plus.json';a.click();setTimeout(()=>URL.revokeObjectURL(url),1000);});
        const historyBlock=el('section',{'class':'cbi-section'},[htitle,table,exportBtn]);
        const settings=el('section',{'class':'cbi-section','style':'display:none'},[]);
        const cfg=(k,d)=>uci.get('speedtest-ng-plus','main',k)||d;
        const engine=el('select',{'class':'cbi-input-select'},[el('option',{'value':'auto'},tr('Automatic','Автоматически')),el('option',{'value':'cloudflare'},'Cloudflare'),el('option',{'value':'librespeed'},'LibreSpeed')]);engine.value=cfg('backend','auto');
        const base=el('input',{'class':'cbi-input-text','type':'url','value':cfg('base','https://speed.cloudflare.com')});
        engine.addEventListener('change',()=>{base.value=engine.value==='librespeed'?'':'https://speed.cloudflare.com';});
        const port=el('input',{'class':'cbi-input-text','type':'number','min':'1','max':'65535','value':cfg('proxy_port','17890')});
        const user=el('input',{'class':'cbi-input-text','value':cfg('proxy_user','')});
        const pass=el('input',{'class':'cbi-input-text','type':'password','value':cfg('proxy_password','')});
        // Credentials are saved only in UCI; never included in history or command arguments.
        const field=(label,input)=>el('div',{'class':'st-metric'},[el('label',{},label),input]);
        settings.append(field(tr('Engine','Движок'),engine),field(tr('HTTPS endpoint / LibreSpeed backend URL','HTTPS-адрес / backend LibreSpeed'),base),field(tr('Local SOCKS5 port','Локальный порт SOCKS5'),port),field(tr('Proxy username','Имя пользователя прокси'),user),field(tr('Proxy password','Пароль прокси'),pass),button(tr('Save','Сохранить'),()=>{if(busy){text(error,tr('Stop the test first','Сначала останови тест'));return;}if(!base.value.startsWith('https://')||!port.checkValidity()){text(error,'Invalid endpoint / port');return;}call(['settings',engine.value,base.value,port.value,user.value,pass.value]).then(()=>text(error,tr('Saved','Сохранено'))).catch(e=>text(error,e.message));},true));
        const tabs=['test','history','settings'].map((t,i)=>button([tr('Speed test','Тест скорости'),tr('History','История'),tr('Settings','Настройки')][i],()=>{currentTab=t;test.style.display=t==='test'?'':'none';settings.style.display=t==='settings'?'':'none';historyBlock.style.display=t==='settings'?'none':'';tabs.forEach((b,j)=>b.className='cbi-button '+(j===i?'cbi-button-action':'cbi-button-neutral'));historyView();},i===0));
        const style=el('style',{},'.st-controls{display:flex;gap:.5rem;flex-wrap:wrap;margin:12px 0}.st-box{border:1px solid var(--border-color,rgba(128,128,128,.25));padding:1rem;border-radius:4px}.st-layout{display:grid;grid-template-columns:minmax(0,1.3fr) minmax(0,1fr);gap:1.5rem;align-items:center}.st-metric{display:flex;align-items:center;justify-content:space-between;gap:1rem;padding:12px 0;border-bottom:1px solid var(--border-color,rgba(128,128,128,.25))}.st-meta{border-top:1px solid var(--border-color,rgba(128,128,128,.25));padding-top:12px}.st-metric input{max-width:55%}@media(max-width:780px){.st-layout{grid-template-columns:1fr}}');
        show(lastState);historyView();poll.add(refresh,1);
        return el('div',{},[style,el('h2',{},'Speedtest NG+'),el('div',{},tr('DIRECT and VPN network measurements','Измерение прямого подключения и VPN')),el('div',{'class':'st-controls'},tabs),error,test,historyBlock,settings]);
    },
    handleSaveApply:null,handleSave:null,handleReset:null
});
