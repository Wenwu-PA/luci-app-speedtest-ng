#!/usr/bin/env python3
"""Offline TLS fixtures + SOCKS5 relay. No public network or router needed."""
import concurrent.futures, http.server, json, os, pathlib, select, socket, socketserver, ssl, struct, subprocess, sys, tempfile, threading, time
BIN = os.path.abspath(sys.argv[1])
class Endpoint(http.server.BaseHTTPRequestHandler):
    protocol_version = 'HTTP/1.1'
    def log_message(self, *args): pass
    def respond(self, body=b''):
        self.send_response(200); self.send_header('Content-Length',str(len(body))); self.end_headers(); self.wfile.write(body)
    def do_GET(self):
        self.server.get_count+=1
        if self.server.rate_limit and (self.path.startswith('/__down?bytes=50000000') or '/garbage' in self.path):
            self.send_response(429); self.send_header('Retry-After','180'); self.send_header('Content-Length','0'); self.end_headers(); return
        if self.path.startswith('/backend-servers/servers.php'):
            self.respond(json.dumps(getattr(self.server,'catalog',[])).encode())
        elif self.path.startswith('/cdn-cgi/trace'):
            self.respond(f'ip={self.server.ip}\ncolo=TEST\n'.encode())
        elif '/getIP' in self.path:
            self.respond(json.dumps({'processedString':self.server.ip+' - Test ISP'}).encode())
        elif self.path.startswith('/__down?bytes=50000000') or '/garbage' in self.path:
            if getattr(self.server,'fail_download',False):
                self.send_response(503); self.send_header('Content-Length','0'); self.end_headers(); return
            self.server.download_requests+=1
            size=32*1048576 if 'ckSize=32&' in self.path else 100*1048576 if 'ckSize=100&' in self.path else 50000000
            self.send_response(200); self.send_header('Content-Length',str(size)); self.end_headers()
            with self.server.upload_lock:
                self.server.active_downloads+=1
                self.server.peak_downloads=max(self.server.peak_downloads,self.server.active_downloads)
            try:
                time.sleep(.36)
                buf=b'x'*65536; rem=size
                while rem:
                    n=min(rem,len(buf)); self.wfile.write(buf[:n]); rem-=n
                    if self.server.slow: time.sleep(.005)
                    if getattr(self.server,'slow_vpn',False): time.sleep(.05)
            except (BrokenPipeError, ConnectionResetError, ssl.SSLError): pass
            finally:
                with self.server.upload_lock: self.server.active_downloads-=1
        else: self.respond()
    def handle_expect_100(self):
        if self.command=='POST' and int(self.headers.get('Content-Length','0'))>getattr(self.server,'max_post',640000000):
            self.server.rejected_posts+=1
            self.send_response(413); self.send_header('Content-Length','0'); self.send_header('Connection','close'); self.end_headers()
            self.close_connection=True
            return False
        return super().handle_expect_100()
    def do_POST(self):
        with self.server.upload_lock:
            self.server.active_uploads+=1
            self.server.peak_uploads=max(self.server.peak_uploads,self.server.active_uploads)
        try:
            rem=int(self.headers['Content-Length'])
            if rem>getattr(self.server,'max_post',640000000):
                self.server.rejected_posts+=1
                self.send_response(413); self.send_header('Content-Length','0'); self.send_header('Connection','close'); self.end_headers()
                self.close_connection=True
                return
            if getattr(self.server,'fail_upload',False):
                self.send_response(503); self.send_header('Content-Length','0'); self.send_header('Connection','close'); self.end_headers()
                self.close_connection=True
                return
            # Make overlapping requests observable, without changing their bytes.
            time.sleep(.36)
            while rem:
                b=self.rfile.read(min(rem,65536))
                if not b: break
                rem-=len(b)
            with self.server.upload_lock:
                drop=getattr(self.server,'drop_upload_responses',0)>0
                if drop:self.server.drop_upload_responses-=1
            if drop:
                self.close_connection=True
                return
            if getattr(self.server,'upload_response_delay',0):time.sleep(self.server.upload_response_delay)
            self.respond()
        finally:
            with self.server.upload_lock: self.server.active_uploads-=1
class QuietHTTP(http.server.ThreadingHTTPServer):
    def handle_error(self, request, client_address):
        if isinstance(sys.exc_info()[1], (ssl.SSLError, BrokenPipeError, ConnectionResetError)): return
        super().handle_error(request, client_address)
class Relay(socketserver.ThreadingTCPServer):
    allow_reuse_address=True; daemon_threads=True
class Socks(socketserver.BaseRequestHandler):
    def handle(self):
        def read(n):
            b=b''
            while len(b)<n:
                v=self.request.recv(n-len(b))
                if not v: raise EOFError
                b+=v
            return b
        try:
            ver,n=read(2); read(n); assert ver==5
            self.request.sendall(b'\x05\x00'); ver,cmd,_,kind=read(4); assert ver==5 and cmd==1
            host=None
            if kind==3: host=read(read(1)[0]).decode('ascii')
            elif kind==1: read(4)
            elif kind==4: read(16)
            else: raise ValueError('bad address type')
            read(2)
            if getattr(self.server,'stall_upload_connects',0):
                status=json.loads(self.server.status_path.read_text())
                if status.get('stage')=='upload':
                    with self.server.stall_lock:
                        stall=self.server.stall_upload_connects>0
                        if stall:
                            self.server.stall_upload_connects-=1
                            self.server.downloads_at_stall=self.server.endpoint.download_requests
                    if stall:
                        time.sleep(9)
                        return
            with socket.create_connection(('127.0.0.1',getattr(self.server,'targets',{}).get(host,self.server.target))) as peer:
                self.request.sendall(b'\x05\x00\x00\x01'+b'\x00'*6)
                while True:
                    ready,_,_=select.select([self.request,peer],[],[],5)
                    if not ready: return
                    for src in ready:
                        b=src.recv(65536)
                        if not b: return
                        (peer if src is self.request else self.request).sendall(b)
        except (OSError, EOFError, AssertionError): pass

def start(server): threading.Thread(target=server.serve_forever,daemon=True).start();return server
with tempfile.TemporaryDirectory() as tmp:
    d=pathlib.Path(tmp); key=d/'key.pem'; cert=d/'cert.pem'
    subprocess.run(['openssl','req','-x509','-newkey','rsa:2048','-nodes','-days','1','-subj','/CN=localhost','-addext','subjectAltName=DNS:localhost,DNS:speedtest.59telecom.ru,DNS:st-mc.prits.ru,DNS:speedtest.galsnet.ru,DNS:test.ppcom.ru,DNS:speedtest.intercon.ru,DNS:spd-rudp.hostkey.ru,DNS:www.librespeed.fi,DNS:speed.fs-it.systems,DNS:ams.speedtest.clouvider.net,DNS:speedtest.cesnet.cz,DNS:amsspeed.sharktech.net,DNS:librespeed.turris.cz,DNS:fra.speedtest.clouvider.net,DNS:speed.cloudflare.com,DNS:librespeed.org,DNS:catalog.example.test','-keyout',str(key),'-out',str(cert)],stdout=subprocess.DEVNULL,stderr=subprocess.DEVNULL,check=True)
    ctx=ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER);ctx.load_cert_chain(cert,key)
    def endpoint(ip):
        s=QuietHTTP(('127.0.0.1',0),Endpoint);s.daemon_threads=True;s.ip=ip;s.slow=False;s.rate_limit=False;s.get_count=0;s.download_requests=0;s.rejected_posts=0;s.upload_lock=threading.Lock();s.active_uploads=0;s.peak_uploads=0;s.active_downloads=0;s.peak_downloads=0;s.socket=ctx.wrap_socket(s.socket,server_side=True);return start(s)
    direct=endpoint('198.51.100.10'); vpn=endpoint('203.0.113.20'); socks=Relay(('127.0.0.1',0),Socks);socks.target=vpn.server_port;start(socks)
    runtime=d/'run';runtime.mkdir(); history=d/'history.json'; env={**os.environ,'SSL_CERT_FILE':str(cert)}
    def command(mode,engine='cloudflare',port=None):return [BIN,mode,engine,f'https://localhost:{direct.server_port}',str(port or socks.server_address[1]),str(runtime),str(history)]
    def run(mode,engine='cloudflare',port=None):
        r=subprocess.run(['/usr/bin/time','-f','%M','-o',str(d/'rss')]+command(mode,engine,port),env=env,timeout=180);return r.returncode
    def state():return json.loads((runtime/'status.json').read_text())
    assert run('compare')==0, state()
    records=json.loads(history.read_text()); assert len(records)==2
    assert [r['exit_ip'] for r in records]==['198.51.100.10','203.0.113.20']
    assert all(50000000<=r['download_bytes']<=800000000 and (r['download_bytes']%50000000==0 or r.get('download_window_limited')==1) and 16000000<=r['upload_bytes']<=640000000 and r['upload_bytes']%1000000==0 and r['download_mbit']>0 and r['upload_mbit']>0 for r in records)
    assert all(r['target_seconds']==10 and r['download_seconds']>0 and r['upload_seconds']>0 for r in records)
    assert [r['download_streams'] for r in records]==[4,6],records
    assert [r['upload_streams'] for r in records]==[4,4],records
    assert [r['upload_initial_chunk_bytes'] for r in records]==[16000000,4000000],records
    assert all(r['upload_bytes']<=r['upload_attempted_bytes']<=640000000 for r in records)
    assert direct.peak_downloads>=2 and vpn.peak_downloads>=2
    assert 2<=records[1]['download_peak_streams']<=6 and 1<=records[1]['upload_peak_streams']<=4,records
    assert direct.peak_uploads>=2 and vpn.peak_uploads>=2
    for r in records:
        for phase in ('download','upload'):
            assert abs(r[phase+'_mbit']-r[phase+'_bytes']*8/r[phase+'_seconds']/1e6)<1e-6
    print('PASS: real parallel DIRECT and staggered VPN download, parallel uploads, stream metadata and byte accounting')
    print('Peak host RSS for comparison:',(d/'rss').read_text().strip(),'KiB')
    assert run('vpn','librespeed')==0 and state()['exit_ip']=='203.0.113.20'
    print('PASS: LibreSpeed JSON exit IP and transfers')
    # SOCKS endpoint exists, but exits through same server as direct.
    socks.target=direct.server_port
    assert run('compare')==0 and 'Same exit IP' in state()['warning']
    print('PASS: same-IP warning')
    direct_socks=Relay(('127.0.0.1',0),Socks);direct_socks.target=direct.server_port;start(direct_socks)
    socks.target=vpn.server_port
    env['SPEEDTEST_DIRECT_PORT']=str(direct_socks.server_address[1])
    assert run('direct')==0 and state()['exit_ip']=='198.51.100.10'
    assert run('vpn')==0 and state()['exit_ip']=='203.0.113.20'
    print('PASS: explicit DIRECT and VPN local SOCKS routes')
    direct_socks.shutdown();direct_socks.server_close()
    assert run('direct')!=0 and state()['status']=='error'
    print('PASS: unavailable DIRECT proxy fails closed')
    del env['SPEEDTEST_DIRECT_PORT']

    with socket.socket() as unavailable:
        unavailable.bind(('127.0.0.1',0)); unavailable_port=unavailable.getsockname()[1]
        assert run('vpn',port=unavailable_port)!=0 and state()['status']=='error'
        assert '(curl ' in state()['error'], state()
    print('PASS: unavailable proxy fails closed')
    direct.rate_limit=True
    assert run('direct')!=0 and 'HTTP 429' in state()['error'],state()
    until=int((runtime/'cooldown-custom').read_text())
    assert until>=int(time.time())+178
    before=direct.get_count
    assert run('direct')!=0 and 'HTTP 429' in state()['error']
    assert direct.get_count==before, 'cooldown must prevent any HTTP requests'
    assert run('vpn')!=0 and 'HTTP 429' in state()['error']
    (runtime/'cooldown-custom').unlink()
    # End the injected server-side 429 before testing another operator's cooldown.
    # The fixture now rejects LibreSpeed downloads as well as Cloudflare downloads.
    direct.rate_limit=False
    # A different provider's cooldown must not prevent a healthy local/custom endpoint.
    (runtime/'cooldown-cloudflare').write_text(str(int(time.time())+180))
    assert run('direct','librespeed')==0, state()
    assert (runtime/'cooldown-cloudflare').exists()
    assert not (runtime/'cooldown-custom').exists()
    (runtime/'cooldown-cloudflare').unlink()
    print('PASS: HTTP 429 respects Retry-After and stops requests across routes')
    # The shared Russian catalog starts a real test immediately; no throughput preflight.
    auto_socks=Relay(('127.0.0.1',0),Socks)
    auto_socks.target=vpn.server_port
    auto_socks.targets={'speedtest.59telecom.ru':direct.server_port,'st-mc.prits.ru':vpn.server_port}
    start(auto_socks);env['SPEEDTEST_DIRECT_PORT']=str(auto_socks.server_address[1])
    before=vpn.get_count
    assert run('direct','auto')==0,state()
    assert state()['server']=='https://speedtest.59telecom.ru/backend',state()
    assert vpn.get_count==before,'fallback contacted without a real failure'
    # 413 reduces POST size within the same upload phase, without a second download.
    direct.max_post=2000000
    before=vpn.get_count
    old_rejections=direct.rejected_posts
    assert run('direct','auto')==0,state()
    assert state()['server']=='https://speedtest.59telecom.ru/backend',state()
    assert state()['upload_chunk_bytes']<=2000000 and direct.rejected_posts>old_rejections,state()
    assert 0<state()['upload_bytes']<=state()['upload_attempted_bytes']<=640000000,state()
    assert vpn.get_count==before,'413 contacted another endpoint'
    direct.max_post=640000000
    # A terminal upload failure must keep completed download and not restart on fallback.
    direct.fail_upload=True
    before=vpn.get_count
    assert run('direct','auto')!=0,state()
    assert state()['server']=='https://speedtest.59telecom.ru/backend' and state()['download_mbit']>0,state()
    assert vpn.get_count==before,'upload failure restarted on another endpoint'
    direct.fail_upload=False
    print('PASS: adaptive POST size and no second download on upload failure')
    direct.fail_download=True
    assert run('direct','auto')==0,state()
    assert state()['server']=='https://st-mc.prits.ru/backend',state()
    direct.fail_download=False
    (runtime/'last-success-direct').unlink(missing_ok=True)
    direct.rate_limit=True
    (runtime/'cooldown').write_text(str(int(time.time())+180))
    (runtime/'cooldown-auto').write_text(str(int(time.time())+180))
    assert run('direct','auto')==0,state()
    assert state()['server']=='https://st-mc.prits.ru/backend',state()
    assert (runtime/'cooldown-59telecom').exists()
    before=direct.get_count
    assert run('direct','auto')==0,state()
    assert direct.get_count==before,'automatic selection contacted rate-limited operator'
    vpn.catalog=[{'server':'https://www.librespeed.fi/','dlURL':'backend/garbage.php','ulURL':'backend/empty.php','pingURL':'backend/empty.php','getIpURL':'backend/getIP.php'},{'server':'https://catalog.example.test/','dlURL':'special/garbage.php','ulURL':'post/empty.php','pingURL':'latency/empty.php','getIpURL':'who/getIP.php'}]
    auto_socks.targets['www.librespeed.fi']=vpn.server_port
    auto_socks.targets['speed.fs-it.systems']=vpn.server_port
    assert run('vpn','auto',port=auto_socks.server_address[1])==0,state()
    assert state()['server']=='https://speed.cloudflare.com',state()
    assert json.loads((runtime/'vpn-catalog.json').read_text())==vpn.catalog
    (runtime/'cooldown-cloudflare').write_text(str(int(time.time())+180))
    assert run('vpn','auto',port=auto_socks.server_address[1])==0,state()
    assert state()['server']=='https://www.librespeed.fi/backend',state()
    (runtime/'cooldown-helsinki').write_text(str(int(time.time())+180))
    assert run('vpn','auto',port=auto_socks.server_address[1])==0,state()
    assert state()['server']=='https://speed.fs-it.systems/backend',state()
    (runtime/'cooldown-helsinki').unlink()
    (runtime/'cooldown-cloudflare').unlink()
    assert run('vpn','auto',port=auto_socks.server_address[1])==0,state()
    assert state()['server']=='https://speed.fs-it.systems/backend',state()
    (runtime/'last-success-vpn-v2').write_text(f'{int(time.time())} librespeed https://catalog.example.test/special')
    assert run('vpn','auto',port=auto_socks.server_address[1])==0,state()
    assert state()['server']=='https://catalog.example.test/special',state()
    # A failed preferred endpoint is moved behind healthy candidates on the next run.
    key=14695981039346656037
    for byte in b'https://catalog.example.test/special':
        key=((key^byte)*1099511628211)&((1<<64)-1)
    (runtime/f'vpn-degraded-{key}').write_text(str(int(time.time())+300))
    assert run('vpn','auto',port=auto_socks.server_address[1])==0,state()
    assert state()['server']=='https://speed.cloudflare.com',state()
    (runtime/'last-success-vpn-v2').write_text(f'{int(time.time())} iperf3 iperf3://iperf.fegis.nu:5201')
    assert run('vpn','auto-vpn',port=auto_socks.server_address[1])==0,state()
    assert state()['server']=='https://speed.cloudflare.com' and state()['backend']=='cloudflare',state()
    print('PASS: automatic VPN prefers HTTPS despite cached iPerf3; dynamic catalog and fallback')
    del env['SPEEDTEST_DIRECT_PORT']
    (runtime/'cooldown-auto').unlink()
    (runtime/'cooldown').unlink()
    (runtime/'cooldown-59telecom').unlink()
    direct.rate_limit=False
    auto_socks.shutdown();auto_socks.server_close()
    vpn.slow_vpn=True
    before=vpn.download_requests
    assert run('vpn','librespeed')==0,state()
    limited=state();assert limited['download_window_limited']==1 and 0<limited['download_bytes']<100000000 and 9.8<=limited['download_seconds']<=11.5 and limited['upload_mbit']>0,limited
    assert 1<=vpn.download_requests-before<=8
    assert abs(limited['download_mbit']-limited['download_bytes']*8/limited['download_seconds']/1e6)<1e-6
    vpn.slow_vpn=False
    print('PASS: timed VPN download counts actual partial HTTP bytes and proceeds to upload')
    vpn.upload_response_delay=2.7
    assert run('vpn','librespeed')==0,state()
    tuned=state();assert tuned['upload_initial_chunk_bytes']==4000000 and 1000000<=tuned['upload_chunk_bytes']<=16000000,tuned
    assert abs(tuned['upload_mbit']-tuned['upload_bytes']*8/tuned['upload_seconds']/1e6)<1e-6,tuned
    assert 0<tuned['upload_bytes']<=tuned['upload_attempted_bytes']<=640000000,tuned
    vpn.upload_response_delay=0
    print('PASS: VPN upload adapts to slow acknowledged POSTs without altering byte accounting')
    vpn.drop_upload_responses=1
    assert run('vpn','librespeed')==0,state()
    recovered=state();assert recovered['upload_stream_errors']>=1 and recovered['upload_mbit']>0,recovered
    assert recovered['upload_bytes']<recovered['upload_attempted_bytes']<=640000000,recovered
    assert recovered['upload_client_bytes']>=recovered['upload_bytes'] and recovered['upload_unconfirmed_bytes']>0,recovered
    assert recovered['upload_client_mbit']>=recovered['upload_confirmed_mbit'],recovered
    assert recovered['upload_stream_reductions']>=1,recovered
    assert abs(recovered['upload_mbit']-recovered['upload_bytes']*8/recovered['upload_seconds']/1e6)<1e-6,recovered
    print('PASS: one failed VPN upload stream does not invalidate acknowledged parallel requests')
    socks.status_path=runtime/'status.json';socks.stall_lock=threading.Lock();socks.endpoint=vpn
    socks.stall_upload_connects=2
    assert run('vpn','librespeed')==0,state()
    recovered=state();assert socks.stall_upload_connects==0 and recovered['upload_stream_errors']>=2 and recovered['upload_stream_reductions']>=1,recovered
    assert recovered['upload_mbit']>0 and recovered['upload_bytes']<=recovered['upload_attempted_bytes']<=640000000,recovered
    assert recovered['upload_seconds']<=23 and vpn.download_requests==socks.downloads_at_stall,recovered
    print('PASS: two initial VPN SOCKS connect timeouts recover within the same upload phase')
    direct.slow=True
    p=subprocess.Popen(command('direct'),env=env)
    try:
        end=time.monotonic()+10
        while time.monotonic()<end:
            if state().get('stage')=='download' and state().get('status')=='running' and state().get('live_mbit',0)>0: break
            time.sleep(.02)
        else: raise AssertionError('download did not publish a live speed sample')
        (runtime/'cancel').touch(); assert p.wait(10)!=0 and state()['status']=='cancelled'
    finally:
        if p.poll() is None:p.kill();p.wait()
    print('PASS: real live speed sample before completion and cancellation')
    (runtime/'cancel').unlink()
    (runtime/'status.json').unlink()
    # The launch RPC must return before a deliberately slow transfer finishes.
    args=command('direct')
    proc=subprocess.run([args[0],'--detach',*args[1:]],env=env,timeout=3)
    assert proc.returncode==0
    end=time.monotonic()+10
    while time.monotonic()<end:
        try:
            s=state()
            if s.get('stage')=='download' and s.get('status')=='running' and s.get('live_mbit',0)>0: break
        except FileNotFoundError: pass
        time.sleep(.05)
    else: raise AssertionError('detached worker did not publish live samples')
    (runtime/'cancel').touch()
    end=time.monotonic()+10
    while time.monotonic()<end:
        if state().get('status')=='cancelled':break
        time.sleep(.05)
    else: raise AssertionError('detached worker did not cancel')
    print('PASS: detached launch returns immediately; live progress and cancellation')
    for server in (direct,vpn,socks):server.shutdown();server.server_close()
