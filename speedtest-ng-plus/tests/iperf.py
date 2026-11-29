#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
# Deterministic offline test: real socat relay, controlled iPerf3 JSON client.
import json
import os
import pathlib
import socket
import socketserver
import ssl
import http.server
import shutil
import shlex
import subprocess
import sys
import tempfile
import threading
import time

BIN = sys.argv[1]
MTS = 'iperf3://spbst.st.mtsws.net:3333'
ER = 'iperf3://st.spb.ertelecom.ru:5203'
FAKE = r'''import json, os, socket, sys, time
args=sys.argv[1:]
if '--help' in args:
    print('--json-stream');sys.exit(0)
assert '-P' in args and args[args.index('-P')+1] in ('2','4','6')
assert '--json-stream' in args and '--get-server-output' in args
host=args[args.index('-c')+1];port=int(args[args.index('-p')+1])
assert host=='127.0.0.1', 'test must use the relay'
direction='download' if '-R' in args else 'upload'
def emit(event,data): print(json.dumps({'event':event,'data':data}),flush=True)
try:
    with socket.create_connection((host,port),timeout=3) as s:
        s.sendall(direction.encode()+b'\n')
        if s.makefile('rb').read(2)!=b'OK': raise OSError('rejected test')
except OSError as e:
    emit('error',{'error':str(e)});sys.exit(1)
emit('start',{})
emit('interval',{'sum':{'bytes':5000000,'bits_per_second':40000000}})
if os.getenv('FAKE_WAIT')=='1': time.sleep(15)
if not os.getenv('FAKE_NO_META'): emit('server_output_json',{'start':{'connected':[{'remote_host':'198.51.100.10'}]}})
emit('end',{'sum_received':{'bytes':50000000 if direction=='download' else 25000000,'seconds':2.0},
            'sum_sent':{'retransmits':3},
            'streams':[] if os.getenv('FAKE_NO_META') else [{'sender':{'mean_rtt':7000}},{'sender':{'mean_rtt':9000}}]})
'''

class Socks(socketserver.BaseRequestHandler):
    def handle(self):
        def read(n):
            data=b''
            while len(data)<n:
                chunk=self.request.recv(n-len(data))
                if not chunk: raise EOFError
                data+=chunk
            return data
        try:
            self.request.settimeout(5)
            version,n=read(2);assert version==5
            read(n);self.request.sendall(b'\x05\x00')
            version,cmd,_,kind=read(4);assert version==5 and cmd==1 and kind==3
            host=read(read(1)[0]).decode();port=int.from_bytes(read(2),'big')
            if host in ('speedtest.59telecom.ru','speed.cloudflare.com'):
                with socket.create_connection(('127.0.0.1',self.server.metadata_port)) as peer:
                    self.request.sendall(b'\x05\x00\x00\x01'+b'\x00'*6)
                    import select
                    while True:
                        ready,_,_=select.select([self.request,peer],[],[],3)
                        if not ready:return
                        for src in ready:
                            data=src.recv(65536)
                            if not data:return
                            (peer if src is self.request else self.request).sendall(data)
                return
            if self.server.reject_mts and host=='spbst.st.mtsws.net':
                self.server.targets.append((host,port))
                self.request.sendall(b'\x05\x05\x00\x01'+b'\x00'*6);return
            self.request.sendall(b'\x05\x00\x00\x01'+b'\x00'*6)
            direction=b''
            try:
                while not direction.endswith(b'\n'): direction+=read(1)
            except EOFError:
                if not direction:self.server.probes.append((host,port))
                return
            self.server.targets.append((host,port))
            self.server.directions.append(direction.strip().decode())
            if direction==b'upload\n' and self.server.reject_upload: return
            self.request.sendall(b'OK')
        except (OSError,EOFError): pass

class Server(socketserver.ThreadingTCPServer):
    daemon_threads=True
    allow_reuse_address=True

class Meta(http.server.BaseHTTPRequestHandler):
    protocol_version='HTTP/1.1'
    def log_message(self,*args):pass
    def do_GET(self):
        body=b'ip=198.51.100.10\ncolo=TEST\n' if self.path.startswith('/cdn-cgi/trace') else b'{"processedString":"198.51.100.10 - Test"}' if 'getIP' in self.path else b''
        self.send_response(200);self.send_header('Content-Length',str(len(body)));self.end_headers();self.wfile.write(body)

with tempfile.TemporaryDirectory() as tmp:
    d=pathlib.Path(tmp);runtime=d/'run';runtime.mkdir()
    fake=d/'iperf3';fake.write_text('#!'+sys.executable+'\n'+FAKE);fake.chmod(0o755)
    real_socat=shutil.which('socat');assert real_socat
    wrapper=d/'socat'
    wrapper.write_text('#!/bin/sh\n[ "$1" = --experimental ] || exit 98\nexec '+shlex.quote(real_socat)+' "$@"\n');wrapper.chmod(0o755)
    cert=d/'cert.pem';key=d/'key.pem'
    subprocess.run(['openssl','req','-x509','-newkey','rsa:2048','-nodes','-days','1','-subj','/CN=speedtest.59telecom.ru','-addext','subjectAltName=DNS:speedtest.59telecom.ru,DNS:speed.cloudflare.com','-keyout',str(key),'-out',str(cert)],stdout=subprocess.DEVNULL,stderr=subprocess.DEVNULL,check=True)
    meta=http.server.ThreadingHTTPServer(('127.0.0.1',0),Meta);meta.daemon_threads=True
    ctx=ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER);ctx.load_cert_chain(cert,key);meta.socket=ctx.wrap_socket(meta.socket,server_side=True)
    threading.Thread(target=meta.serve_forever,daemon=True).start()
    with Server(('127.0.0.1',0),Socks) as relay:
        relay.metadata_port=meta.server_port
        relay.targets=[];relay.directions=[];relay.probes=[];relay.reject_upload=False;relay.reject_mts=False
        threading.Thread(target=relay.serve_forever,daemon=True).start()
        env={**os.environ,'SSL_CERT_FILE':str(cert),'PATH':str(d)+os.pathsep+os.environ['PATH'],'SPEEDTEST_DIRECT_PORT':str(relay.server_address[1])}
        cmd=[BIN,'direct','iperf3',MTS,'17890',str(runtime),str(d/'history.json')]
        auto=[BIN,'direct','auto-direct','https://speedtest.59telecom.ru/backend','17890',str(runtime),str(d/'history.json')]
        def state(): return json.loads((runtime/'status.json').read_text())
        def run(args=cmd): return subprocess.run(args,env=env,timeout=30).returncode
        assert run()==0,state()
        s=state();assert s['backend']=='iperf3' and s['server']==MTS and s['route_transport']=='direct_socks_tcp',s
        assert s['download_mbit']==200 and s['upload_mbit']==100,s
        assert s['exit_ip']=='198.51.100.10' and s['exit_ip_source']=='iperf_server',s
        assert s['tcp_loaded_rtt_ms']==8 and s['latency_type']=='tcp_connect' and s['ping_ms']>0 and s['download_retransmits']==3 and s['jitter_type']=='tcp_connect' and s['tcp_connect_probes']==3,s
        end=time.monotonic()+1
        while len(relay.probes)<3 and time.monotonic()<end:time.sleep(.01)
        assert relay.probes==[('spbst.st.mtsws.net',3333)]*3,relay.probes
        assert relay.targets==[('spbst.st.mtsws.net',3333)]*2,relay.targets
        assert relay.directions==['download','upload'],relay.directions
        assert json.loads((d/'history.json').read_text())[-1]['server']==MTS
        env['FAKE_NO_META']='1';relay.targets.clear();relay.directions.clear()
        assert run()==0,state()
        s=state();assert s['exit_ip_source']=='direct_https' and s['latency_type']=='tcp_connect' and s['ping_ms']>=0 and s['jitter_ms']>=0,s
        del env['FAKE_NO_META']
        relay.reject_upload=True;relay.directions.clear()
        assert run()!=0 and state()['download_mbit']==200,state()
        assert relay.directions==['download','upload'],relay.directions
        relay.reject_upload=False
        # A busy/unreachable first server falls through only before data transfer.
        relay.reject_mts=True;relay.targets.clear();relay.directions.clear()
        assert run(auto)==0,state()
        assert state()['server']==ER,state()
        assert relay.targets==[('spbst.st.mtsws.net',3333),('st.spb.ertelecom.ru',5203),('st.spb.ertelecom.ru',5203)],relay.targets
        relay.reject_mts=False;relay.targets.clear()
        assert run(auto)==0,state()
        assert state()['server']==ER and relay.targets==[('st.spb.ertelecom.ru',5203)]*2,state()
        # VPN iPerf3 must use the VPN proxy rather than the configured DIRECT one.
        relay.targets.clear();relay.directions.clear()
        vpncmd=[BIN,'vpn','iperf3','iperf3://iperf.fegis.nu:5201',str(relay.server_address[1]),str(runtime),str(d/'history.json')]
        saved_direct=env['SPEEDTEST_DIRECT_PORT']
        with socket.socket() as unavailable:
            unavailable.bind(('127.0.0.1',0))
            env['SPEEDTEST_DIRECT_PORT']=str(unavailable.getsockname()[1])
            assert run(vpncmd)==0,state()
            env['SPEEDTEST_DIRECT_PORT']=saved_direct
        assert state()['mode']=='vpn' and state()['route_transport']=='vpn_socks_tcp' and state()['upload_mbit']==100,state()
        assert relay.directions==['download','upload'],relay.directions
        assert state()['latency_type']=='tcp_loaded' and state()['ping_ms']==8 and 'tcp_connect_probes' not in state(),state()
        assert ('iperf.fegis.nu',5201) in relay.targets,relay.targets
        env['SPEEDTEST_PROXY_AUTH']='test:secret'
        relay.targets.clear()
        assert run(vpncmd)!=0 and 'authenticated SOCKS' in state()['error'],state()
        assert not relay.targets,relay.targets
        del env['SPEEDTEST_PROXY_AUTH']
        # Cancellation propagates to the client and temporary relay process group.
        env['FAKE_WAIT']='1'
        proc=subprocess.Popen(cmd,env=env)
        try:
            end=time.monotonic()+5
            while time.monotonic()<end:
                if state().get('status')=='running' and state().get('live_mbit',0)>0: break
                time.sleep(.025)
            else: raise AssertionError(state())
            (runtime/'cancel').touch()
            assert proc.wait(5)!=0 and state()['status']=='cancelled',state()
        finally:
            if proc.poll() is None: proc.kill();proc.wait()
        (runtime/'cancel').unlink()
        relay.shutdown()
    meta.shutdown();meta.server_close()
print('PASS: iPerf3 receiver results, real SOCKS TCP relay, terminal upload failure, automatic fallback and last-success, live progress and cancellation')
