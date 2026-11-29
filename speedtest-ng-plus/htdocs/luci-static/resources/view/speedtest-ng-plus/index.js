'use strict';
'require view';
'require fs';
'require ui';
'require uci';

const helper = '/usr/share/speedtest-ng-plus/helper';
const serverPresets = [{"name":"59Telecom","engine":"librespeed","url":"https://speedtest.59telecom.ru/backend"},{"name":"Prits · RU","engine":"librespeed","url":"https://st-mc.prits.ru/backend"},{"name":"Galsnet · RU","engine":"librespeed","url":"https://speedtest.galsnet.ru/backend"},{"name":"PPCOM","engine":"librespeed","url":"https://test.ppcom.ru/backend"},{"name":"Intercon","engine":"librespeed","url":"https://speedtest.intercon.ru/backend"},{"name":"Москва · HOSTKEY","engine":"librespeed","url":"https://spd-rudp.hostkey.ru"},{"name":"Helsinki · Hetzner · VPN","engine":"librespeed","url":"https://www.librespeed.fi/backend"},{"name":"Frankfurt · FS IT · VPN","engine":"librespeed","url":"https://speed.fs-it.systems/backend"},{"name":"Amsterdam · Clouvider · VPN","engine":"librespeed","url":"https://ams.speedtest.clouvider.net/backend"},{"name":"Prague · CESNET · VPN","engine":"librespeed","url":"https://speedtest.cesnet.cz/backend"},{"name":"Amsterdam · Sharktech · VPN","engine":"librespeed","url":"https://amsspeed.sharktech.net/backend"},{"name":"Prague · Turris · VPN","engine":"librespeed","url":"https://librespeed.turris.cz/backend"},{"name":"Frankfurt · Clouvider · VPN","engine":"librespeed","url":"https://fra.speedtest.clouvider.net/backend"},{"name":"London · Clouvider · VPN","engine":"librespeed","url":"https://lon.speedtest.clouvider.net/backend"},{"name":"Rome · GARR · VPN","engine":"librespeed","url":"https://st-be-rm2.infra.garr.it"},{"name":"Belgrade · SOX · VPN","engine":"librespeed","url":"https://speedtest1.sox.rs/librespeed/backend"},{"name":"Novi Sad · E-CAPS · VPN","engine":"librespeed","url":"https://speed1.e-caps.net/backend"},{"name":"Argalasti · Cosmote · VPN","engine":"librespeed","url":"https://argalasti.skoultsos.eu/backend"},{"name":"New York · Clouvider · VPN","engine":"librespeed","url":"https://nyc.speedtest.clouvider.net/backend"},{"name":"Detroit · RackGenius · VPN","engine":"librespeed","url":"https://librespeed-dtw.rackgenius.com/backend"},{"name":"Grand Rapids · RackGenius · VPN","engine":"librespeed","url":"https://mispeed.rackgenius.com/backend"},{"name":"Poznan · INEA · VPN","engine":"librespeed","url":"https://speedtest.kamilszczepanski.com"},{"name":"Atlanta · Clouvider · VPN","engine":"librespeed","url":"https://atl.speedtest.clouvider.net/backend"},{"name":"Chicago · Sharktech · VPN","engine":"librespeed","url":"https://chispeed.sharktech.net/backend"},{"name":"Denver · Sharktech · VPN","engine":"librespeed","url":"https://denspeed.sharktech.net/backend"},{"name":"Las Vegas · Sharktech · VPN","engine":"librespeed","url":"https://lasspeed.sharktech.net/backend"},{"name":"Los Angeles · Clouvider · VPN","engine":"librespeed","url":"https://la.speedtest.clouvider.net/backend"},{"name":"Los Angeles · Sharktech · VPN","engine":"librespeed","url":"https://laxspeed.sharktech.net/backend"},{"name":"Tokyo · A573 · VPN","engine":"librespeed","url":"https://librespeed.a573.net/backend"},{"name":"Cloudflare · VPN","engine":"cloudflare","url":"https://speed.cloudflare.com"},{"name":"МТС · Санкт-Петербург · DIRECT","engine":"iperf3","url":"iperf3://spbst.st.mtsws.net:3333"},{"name":"ЭР-Телеком · Санкт-Петербург · 5203 · DIRECT","engine":"iperf3","url":"iperf3://st.spb.ertelecom.ru:5203"},{"name":"ЭР-Телеком · Санкт-Петербург · 5204 · DIRECT","engine":"iperf3","url":"iperf3://st.spb.ertelecom.ru:5204"},{"name":"ЭР-Телеком · Санкт-Петербург · 5206 · DIRECT","engine":"iperf3","url":"iperf3://st.spb.ertelecom.ru:5206"},{"name":"ЭР-Телеком · Санкт-Петербург · 5209 · DIRECT","engine":"iperf3","url":"iperf3://st.spb.ertelecom.ru:5209"},{"name":"Швеция · Älvsjö · iPerf3 VPN","engine":"iperf3","url":"iperf3://iperf.fegis.nu:5201"},{"name":"Варшава · HOSTKEY · iPerf3 VPN","engine":"iperf3","url":"iperf3://spd-plsrv.hostkey.com:5201"},{"name":"Франкфурт · Clouvider · iPerf3 VPN","engine":"iperf3","url":"iperf3://fra.speedtest.clouvider.net:5201"},{"name":"Амстердам · Clouvider · iPerf3 VPN","engine":"iperf3","url":"iperf3://ams.speedtest.clouvider.net:5201"},{"name":"Вена · Alwyzon · iPerf3 VPN","engine":"iperf3","url":"iperf3://iperf3-vie-at.alwyzon.net:5201"}];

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
const stageNames = { route:tr('Preparing','Подготовка'), latency:tr('Latency test','Тест задержки'), download:tr('Download test','Тест загрузки'), upload:tr('Upload test','Тест отдачи'), metadata:tr('Network details','Сетевые данные'), done:tr('Complete','Готово') };

// Vector: rectangular six-row ASCII beam. No canvas, fonts or external assets.
function vector(speed, max, row) {
    const n=60, ratio=Math.max(0,Math.min(1,speed/Math.max(1,max)));
    const lit=Math.ceil(n*ratio);
    const hot=lit>0?1:0, warm=Math.min(3,lit-hot);
    const fade=Math.min(4,lit-hot-warm);
    const glyph=row===0||row===5?':':row===1||row===4?'=':'#';
    return [glyph.repeat(fade),glyph.repeat(lit-hot-warm-fade),'+'.repeat(warm),
        '*'.repeat(hot),'.'.repeat(n-lit)];
}
return view.extend({
    load:function(){return Promise.all([uci.load('speedtest-ng-plus'),call(['status']),call(['history'])]);},
    render:function(data){
        let selected=data[1].state?.mode==='vpn'?'vpn':'direct', busy=false, currentTab='test', lastHistory=data[2], lastState=data[1];
        const error=el('div',{'role':'alert','style':'margin:8px 0;color:var(--error-color,#d66)'},'');
        const speed=el('div',{'class':'st-vector-number'},'0.00');
        const unit=el('div',{'class':'st-vector-unit'},tr('Mbit/s','Мбит/с'));
        const cells=Array.from({length:6},()=>['tail','fill','warm','head','track'].map(c=>el('span',{'class':'st-vector-'+c})));
        const arc=el('div',{'class':'st-vector-grid','aria-hidden':'true'},cells.map(row=>el('div',{'class':'st-vector-row'},row)));
        const ticks=Array.from({length:6},(_,i)=>el('span',{},String(i*100)));
        const scale=el('div',{'class':'st-vector-scale','aria-hidden':'true'},ticks);
        const vectorBox=el('div',{'class':'st-vector-box'},[arc,scale]);
        const connectionNotice=el('div',{'role':'status','style':'margin:8px 0;color:var(--error-color,#d66)'},'');
        let pending=false, unknown=false, inFlight=null, historyDirty=false, pendingAction='', root=null, timer=0, retryAfter=0;
        const cooldownNotice=el('div',{'role':'status','style':'margin:8px 0;color:var(--error-color,#d66)'},'');
        const browserLog=[]; const logText=el('pre',{'style':'white-space:pre-wrap;overflow-wrap:anywhere;max-height:360px;overflow:auto'},'');
        let routerLog='',lastLogged='';
        function diagnostic(source,message){const key=source+': '+message;if(key===lastLogged)return;lastLogged=key;browserLog.push(new Date().toISOString()+' ['+source+'] '+message);if(browserLog.length>60)browserLog.shift();renderLog();}
        function renderLog(){text(logText,[routerLog,browserLog.join('\n')].filter(Boolean).join('\n')||tr('No errors recorded','Ошибок нет'));}
        async function loadLogs(){try{const r=await call(['logs']);routerLog=typeof r.log==='string'?r.log:'';renderLog();}catch(e){diagnostic('logs',e.message);}}
        const stage=el('div',{'class':'st-vector-stage'},tr('Ready','Готов к тесту'));
        const route=el('div',{'style':'overflow-wrap:anywhere;opacity:.85'},'—');
        const rows=[['download_mbit',tr('Download','Загрузка'),'Mbit/s'],['upload_mbit',tr('Upload','Отдача'),'Mbit/s'],['ping_ms',tr('HTTP latency','HTTP-задержка'),'ms'],['jitter_ms',tr('Jitter','Джиттер'),'ms'],['failed_probes',tr('Failed HTTP probes','Ошибки HTTP-проб'),'']];
        const metrics=rows.map(([k,label,unit])=>{let n=el('strong',{'style':'font-size:1.2rem'},'—');const l=el('span',{},label);return {k,unit,n,label:l,defaultLabel:label,row:el('div',{'class':'st-metric'},[l,n])};});
        const modes=['direct','vpn'].map(m=>button(m.toUpperCase(),()=>{selected=m;updateCooldown(lastState);syncButtons();},false));
        const start=button(tr('Start','Начать'),()=>command('start'),true);
        const stop=button(tr('Stop','Остановить'),()=>command('stop'),false);
        // A lost RPC response does not mean the test stopped. Never retry a start
        // automatically; read actual backend state before unlocking the controls.
        async function command(action){
            if(pending||(action==='start'&&(busy||unknown||retryAfter>0)))return;
            pending=true;pendingAction=action;syncButtons();text(error,'');
            if(action==='start'){historyDirty=true;show({busy:true,state:{mode:selected,status:'running',stage:'route',live_mbit:0}});clearTimeout(timer);schedule();}
            try {
                if(inFlight)await inFlight;
                await call(action==='start'?[action,selected]:[action]);
            } catch(e) {unknown=true;diagnostic(action,e.message);text(connectionNotice,tr('Request interrupted; checking test state. ','Запрос прерван; проверяем состояние теста. ')+e.message);}
            finally {pending=false;pendingAction='';syncButtons();await refresh();}
        }
        const table=el('div',{'class':'table'});
        function historyView(){
            const header=el('div',{'class':'tr table-titles'},[tr('Time','Время'),tr('Mode','Режим'),tr('Down','Загрузка'),tr('Up','Отдача'),tr('Latency','Задержка'),tr('Exit IP','Внешний IP'),tr('Server','Сервер')].map(x=>el('div',{'class':'th'},x)));
            const items=lastHistory.slice().reverse().slice(0,currentTab==='test'?5:50).map(r=>el('div',{'class':'tr'},[r.timestamp||'—',(r.mode||'').toUpperCase()+(r.status==='error'?' · '+tr('Failed','Ошибка'):r.warning?' · !':''),fmt(r.download_mbit,'Mbit/s'),fmt(r.upload_mbit,'Mbit/s'),fmt(r.ping_ms,'ms')+(typeof r.ping_ms==='number'?(r.latency_type==='tcp_loaded'?' · TCP':r.latency_type==='http_aux'?' · HTTP*':r.latency_type==='tcp_connect'?' · TCP connect':''):''),r.exit_ip||'—',r.server?(r.backend==='iperf3'?'iPerf3 · ':'')+r.server.replace(/^[a-z0-9]+:\/\//,'').replace(/\/backend\/?$/,''):'—'].map(x=>el('div',{'class':'td'},x))));
            table.replaceChildren(header,...items);
        }
        function syncButtons(){const locked=busy||pending||unknown;modes.forEach((b,i)=>{b.disabled=locked;b.className='cbi-button '+(['direct','vpn'][i]===selected?'cbi-button-action':'cbi-button-neutral');});start.disabled=locked||retryAfter>0;stop.disabled=pending||(!busy&&!unknown);}
        let liveMetric=null;
        let frame=0, displayed=0, target=-1, gaugeMax=500, lastFrame=0, resetTimer=0, resetGeneration=0;
        const reduced=window.matchMedia('(prefers-reduced-motion: reduce)');
        function drawGauge(v){
            displayed=v;
            const position=60*Math.max(0,Math.min(1,v/gaugeMax));
            const fraction=position>0?position-Math.ceil(position)+1:0;
            const opacity=(.22+.78*fraction).toFixed(3);
            for(let y=0;y<cells.length;y++){
                const parts=vector(v,gaugeMax,y);
                cells[y].forEach((n,i)=>{if(n.textContent!==parts[i])text(n,parts[i]);});
                if(cells[y][3].style.opacity!==opacity)cells[y][3].style.opacity=opacity;
            }
            const value=v.toFixed(2);if(speed.textContent!==value)text(speed,value);
            if(busy&&liveMetric){const formatted=fmt(v,'Mbit/s');if(liveMetric.n.textContent!==formatted)text(liveMetric.n,formatted);}
        }
        function animateGauge(v,max,duration=320){if(v===target&&max===gaugeMax)return; if(frame)cancelAnimationFrame(frame);frame=0;target=v;gaugeMax=max;ticks.forEach((n,i)=>text(n,String(Math.round(max*i/5))));if(reduced.matches||document.hidden||!arc.isConnected){drawGauge(v);return;}const from=displayed,t0=performance.now();lastFrame=0;function tick(now){frame=0;if(!arc.isConnected)return;const p=Math.min(1,(now-t0)/duration);if(p===1||now-lastFrame>=15){drawGauge(from+(v-from)*(1-Math.pow(1-p,2)));lastFrame=now;}if(p<1)frame=requestAnimationFrame(tick);}frame=requestAnimationFrame(tick);}
        function cancelReset(){clearTimeout(resetTimer);resetTimer=0;resetGeneration++;}
        function updateGauge(r,wasBusy){
            const v=Math.max(0,Number(r.live_mbit)||0);
            const peak=Math.max(v,Number(r.download_mbit)||0,Number(r.upload_mbit)||0);
            const max=Math.max(500,Math.ceil(peak/250)*250,busy?gaugeMax:500);
            if(busy){
                cancelReset();
                animateGauge(v,max,900);
            }else if(wasBusy){
                cancelReset();
                const generation=resetGeneration;
                // Keep the final measured upload visible briefly, then return to idle.
                // Subsequent idle polls must not replay the final result or restart the timer.
                if(r.status==='done'){
                    target=-1; // Do not retain a slower live interpolation on completion.
                    animateGauge(Math.max(0,Number(r.upload_mbit)||v),max);
                    resetTimer=setTimeout(()=>{
                        resetTimer=0;
                        if(generation===resetGeneration&&!busy&&arc.isConnected)
                            animateGauge(0,gaugeMax,650);
                    },1000);
                }else animateGauge(0,max,650);
            }else if(target<0){
                // Loading an already finished test should show an idle gauge.
                animateGauge(0,500);
            }
        }
        function updateCooldown(s){
            retryAfter=Math.max(0,Number(s['retry_after_'+selected]??s.retry_after)||0);
            text(cooldownNotice,retryAfter>0?tr('Server rate limit (HTTP 429). Selected server(s) paused for ','Сервер ограничил запросы (HTTP 429). Выбранный сервер или все операторы на паузе ещё ')+retryAfter+tr(' s.',' сек.'):'');
        }
        function show(s){
            const wasBusy=busy;busy=!!s.busy;const r=s.state||{};
            updateCooldown(s);
            liveMetric=busy&&r.status==='running'?metrics.find(x=>x.k===r.stage+'_mbit')||null:null;
            updateGauge(r,wasBusy);
            text(stage,(r.mode?r.mode.toUpperCase()+' · ':'')+(r.status==='error'?tr('Failed','Ошибка'):r.status==='cancelled'?tr('Cancelled','Отменено'):(stageNames[r.stage]||tr('Ready','Готов'))));
            text(route,[r.backend==='iperf3'?'iPerf3':null,r.server,r.location,r.exit_ip,r.backend==='iperf3'&&!r.exit_ip?tr('Public IP unavailable','Внешний IP недоступен'):null,r.metadata_server?tr('Network details: ','Сетевые данные: ')+r.metadata_server.replace(/^https:\/\//,''):null,typeof r.upload_client_mbit==='number'?tr('Client upload estimate: ','Отправлено клиентом (оценка): ')+fmt(r.upload_client_mbit,'Mbit/s'):null].filter(Boolean).join(' · ')||'—');
            const tcp=r.backend==='iperf3';
            metrics.forEach(x=>{
                let label=x.defaultLabel,value;
                if(x.k==='upload_mbit'&&typeof r.upload_confirmed_mbit==='number')label=tr('Upload (confirmed)','Отдача (подтверждённая)');
                if(tcp&&x.k==='ping_ms')label=r.latency_type==='tcp_connect'?tr('TCP connection time','Время TCP-подключения'):r.latency_type==='http_aux'?tr('HTTP latency (auxiliary)','HTTP-задержка (доп. сервер)'):tr('TCP RTT (under load)','TCP RTT (под нагрузкой)');
                if(tcp&&x.k==='jitter_ms')label=r.jitter_type==='tcp_connect'?tr('TCP connection jitter','Джиттер TCP-подключения'):r.jitter_type==='http_aux'?tr('HTTP jitter (auxiliary)','HTTP-джиттер (доп. сервер)'):tr('Jitter (unavailable)','Джиттер (недоступен)');
                if(tcp&&x.k==='failed_probes'){label=tr('TCP retransmissions (download)','TCP-повторы (загрузка)');value=typeof r.download_retransmits==='number'?String(r.download_retransmits):'—';}
                else if(x.k==='failed_probes')value=typeof r.failed_probes==='number'?r.failed_probes+' / '+r.probe_count:'—';
                else {
                    const live=busy&&r.status==='running'&&((r.stage==='download'&&x.k==='download_mbit')||(r.stage==='upload'&&x.k==='upload_mbit'));
                    value=fmt(live?displayed:r[x.k],x.unit);
                }
                text(x.label,label);text(x.n,value);
            });
            if(r.error||r.warning){text(error,r.error||r.warning);diagnostic(r.stage||'engine',r.error||r.warning);}
            else if(r.status==='running'||r.status==='done')text(error,'');
            syncButtons();
        }
        function refresh(){
            if(inFlight)return inFlight;
            inFlight=call(['status']).then(async s=>{
                if(typeof s.busy!=='boolean')throw new Error('Invalid test state');
                const was=busy;unknown=false;text(connectionNotice,'');lastState=s;
                if(!(pendingAction==='start'&&!s.busy))show(s);
                if(was||busy)historyDirty=true;
                if(!busy&&!pending&&historyDirty){
                    try{lastHistory=await call(['history']);historyView();historyDirty=false;if(currentTab==='logs')await loadLogs();}
                    catch(e){diagnostic('history',e.message);text(connectionNotice,tr('History refresh failed. ','История временно недоступна. ')+e.message);}
                }
            }).catch(e=>{unknown=true;diagnostic('status',e.message);syncButtons();text(connectionNotice,tr('Connection interrupted; retrying… ','Связь прервана; повторяем запрос… ')+e.message);})
            .finally(()=>{inFlight=null;});
            return inFlight;
        }
        function schedule(){clearTimeout(timer);if(!root||!root.isConnected)return;timer=setTimeout(async()=>{if(!root.isConnected)return;await refresh();schedule();},document.hidden?3000:(busy||pending||unknown?250:2000));}
        const test=el('div',{},[el('div',{'class':'st-controls'},modes),el('section',{'class':'cbi-section st-box'},[el('div',{'class':'st-layout'},[el('div',{'style':'text-align:center;min-width:0;padding:12px'},[stage,speed,unit,vectorBox]),el('div',{},metrics.map(x=>x.row))]),el('div',{'class':'st-controls'},[start,stop]),el('div',{'class':'st-meta'},[el('strong',{},tr('Endpoint / route','Сервер / маршрут')),route])])]);
        const htitle=el('h3',{},tr('History','История'));
        const exportBtn=button(tr('Export JSON','Экспорт JSON'),()=>{const a=document.createElement('a'), url=URL.createObjectURL(new Blob([JSON.stringify(lastHistory,null,2)],{type:'application/json'}));a.href=url;a.download='speedtest-by-wenwu.json';a.click();setTimeout(()=>URL.revokeObjectURL(url),1000);});
        const historyBlock=el('section',{'class':'cbi-section'},[htitle,table,exportBtn]);
        const settings=el('section',{'class':'cbi-section','style':'display:none'},[]);
        const cfg=(k,d)=>uci.get('speedtest-ng-plus','main',k)||d;
        const engine=el('select',{'class':'cbi-input-select'},[el('option',{'value':'auto'},tr('Automatic','Автоматически')),el('option',{'value':'cloudflare'},'Cloudflare'),el('option',{'value':'librespeed'},'LibreSpeed'),el('option',{'value':'iperf3'},'iPerf3')]);engine.value=cfg('backend','auto');
        let configuredBase=cfg('base',serverPresets[0].url);
        if(!engine.value)engine.value='auto';
        if(engine.value==='auto')configuredBase=serverPresets[0].url;
        const base=el('input',{'class':'cbi-input-text','type':'url','autocomplete':'off','value':configuredBase});
        const preset=el('select',{'class':'cbi-input-select'},[
            el('option',{'value':'auto'},tr('Automatic','Автоматически')),
            ...serverPresets.map((s,i)=>el('option',{'value':String(i)},s.name)),
            el('option',{'value':'custom'},tr('Custom HTTPS backend','Свой HTTPS-сервер'))
        ]);
        function syncPreset(){
            const i=serverPresets.findIndex(s=>s.engine===engine.value&&s.url===base.value.replace(/\/+$/,''));
            preset.value=engine.value==='auto'?'auto':i<0?'custom':String(i);
        }
        syncPreset();
        preset.addEventListener('change',()=>{
            if(preset.value==='auto'){engine.value='auto';base.value=serverPresets[0].url;}
            else if(preset.value!=='custom'){const s=serverPresets[Number(preset.value)];if(s){engine.value=s.engine;base.value=s.url;}}
            else if(engine.value!=='librespeed'){engine.value='librespeed';base.value='';}
        });
        engine.addEventListener('change',()=>{base.value=engine.value==='librespeed'?'':engine.value==='cloudflare'?'https://speed.cloudflare.com':engine.value==='iperf3'?serverPresets.find(s=>s.engine==='iperf3').url:serverPresets[0].url;syncPreset();});
        base.addEventListener('input',syncPreset);
        const port=el('input',{'class':'cbi-input-text','type':'number','min':'1','max':'65535','value':cfg('proxy_port','17890')});
        const user=el('input',{'class':'cbi-input-text','autocomplete':'off','value':cfg('proxy_user','')});
        const pass=el('input',{'class':'cbi-input-text','type':'password','autocomplete':'new-password','value':cfg('proxy_password','')});
        const field=(label,input)=>el('div',{'class':'st-metric'},[el('label',{},label),input]);
        const settingsNotice=el('div',{'role':'status','style':'margin:10px 0'},'');
        const saveSettings=button(tr('Save','Сохранить'),async()=>{
            if(busy||pending||unknown){text(settingsNotice,tr('Stop the test first','Сначала останови тест'));return;}
            const url=engine.value==='librespeed'||engine.value==='iperf3'?base.value.trim():engine.value==='cloudflare'?'https://speed.cloudflare.com':serverPresets[0].url;
            if(!(engine.value==='iperf3'?serverPresets.some(s=>s.engine==='iperf3'&&s.url===url):/^https:\/\/[^\s/?#@]+(?:\/[^\s?#@]*)?$/.test(url))||!port.checkValidity()){text(settingsNotice,tr('Enter a valid HTTPS backend and port','Укажи корректный HTTPS-адрес и порт'));return;}
            pending=true;syncButtons();saveSettings.disabled=true;
            try{
                await call(['settings',engine.value,url,port.value,user.value,pass.value]);
                await refresh();
                text(settingsNotice,tr('Saved','Сохранено'));
            }catch(e){diagnostic('settings',e.message);text(settingsNotice,e.message);}
            finally{pending=false;saveSettings.disabled=false;syncButtons();}
        },true);
        settings.append(field(tr('Test server','Сервер измерения'),preset),field(tr('Engine','Движок'),engine),field(tr('HTTPS / iPerf3 endpoint','Адрес HTTPS / iPerf3'),base),field(tr('Local SOCKS5 port','Локальный порт SOCKS5'),port),field(tr('Proxy username','Имя пользователя прокси'),user),field(tr('Proxy password','Пароль прокси'),pass),saveSettings,settingsNotice);
        const logs=el('section',{'class':'cbi-section','style':'display:none'},[el('h3',{},tr('Error log','Журнал ошибок')),el('p',{},tr('Router errors (until reboot) and browser errors (this session).','Ошибки роутера до перезагрузки и ошибки текущей сессии браузера.')),button(tr('Refresh','Обновить'),loadLogs),logText]);
        const tabs=['test','history','settings','logs'].map((t,i)=>button([tr('Speed test','Тест скорости'),tr('History','История'),tr('Settings','Настройки'),tr('Errors','Ошибки')][i],()=>{currentTab=t;test.style.display=t==='test'?'':'none';settings.style.display=t==='settings'?'':'none';logs.style.display=t==='logs'?'':'none';historyBlock.style.display=t==='test'||t==='history'?'':'none';if(t==='logs')loadLogs();tabs.forEach((b,j)=>b.className='cbi-button '+(j===i?'cbi-button-action':'cbi-button-neutral'));historyView();},i===0));
        const style=el('style',{},'.st-controls{display:flex;gap:.5rem;flex-wrap:wrap;margin:12px 0}.st-box{border:1px solid var(--border-color,rgba(128,128,128,.25));padding:1rem;border-radius:4px}.st-layout{display:grid;grid-template-columns:minmax(0,1.3fr) minmax(0,1fr);gap:1.5rem;align-items:center}.st-metric{display:flex;align-items:center;justify-content:space-between;gap:1rem;padding:12px 0;border-bottom:1px solid var(--border-color,rgba(128,128,128,.25))}.st-meta{border-top:1px solid var(--border-color,rgba(128,128,128,.25));padding-top:12px}.st-metric input{max-width:55%}.st-vector-stage{font-size:.8rem;opacity:.72;letter-spacing:.035em;margin:4px 0 10px}.st-vector-number{font-size:clamp(2.5rem,5vw,3.5rem);font-weight:650;line-height:1.05;letter-spacing:-.055em;font-variant-numeric:tabular-nums}.st-vector-unit{opacity:.65;font-size:.8rem;margin:8px 0 24px}.st-vector-box{container-type:inline-size;width:100%;max-width:440px;margin:0 auto;padding-bottom:12px}.st-vector-grid{font-family:monospace;font-size:clamp(5px,1vw,12px);font-size:clamp(5px,2.5cqw,12px);line-height:1;letter-spacing:0;width:60ch;margin:auto;white-space:pre;font-weight:600;text-align:left}.st-vector-row{height:1em;white-space:pre}.st-vector-tail,.st-vector-fill,.st-vector-warm{color:var(--primary-color,#729fcb)}.st-vector-tail{opacity:.48}.st-vector-warm{opacity:.83}.st-vector-head{color:inherit;font-weight:900;text-shadow:0 0 .45em currentColor}.st-vector-track{opacity:.15}.st-vector-scale{display:flex;justify-content:space-between;opacity:.65;font-size:.72rem;font-variant-numeric:tabular-nums;margin:10px auto 0;width:92%;border-top:1px solid var(--border-color,rgba(128,128,128,.22));padding-top:8px}@media(max-width:780px){.st-layout{grid-template-columns:1fr}}');
        show(lastState);historyView();renderLog();
        root=el('div',{},[style,el('h2',{},'Speedtest by Wenwu'),el('div',{},tr('DIRECT and VPN network measurements','Измерение прямого подключения и VPN')),el('div',{'class':'st-controls'},tabs),connectionNotice,cooldownNotice,error,test,historyBlock,settings,logs]);
        timer=setTimeout(schedule,0);return root;
    },
    handleSaveApply:null,handleSave:null,handleReset:null
});
