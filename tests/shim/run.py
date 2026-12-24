import subprocess as sp,os,socket,struct,time,sys,random,signal
D=os.path.dirname(os.path.abspath(__file__)); Q=os.environ.get('QEMU','qemu-arm'); SK='/tmp/avrpcm.sock'
def start(mode='',lib=D+'/libavrsnd.so',log='log'):
    for x in ('','.ring','.oss'):
        try: os.unlink(f'{D}/{log}{x}')
        except FileNotFoundError: pass
    if os.path.exists(SK): os.unlink(SK)
    p=sp.Popen([Q,'-cpu','arm926','-L',D+'/root','-E','LD_PRELOAD='+D+'/avrshim.so','-E','FAKE='+mode,'-E',f'FAKE_LOG={D}/{log}','-E','LD_LIBRARY_PATH=/lib',D+'/netapp',lib],stdout=sp.PIPE,stderr=sp.STDOUT,text=True)
    for _ in range(50):
        if os.path.exists(SK): break
        time.sleep(.1)
    time.sleep(.3); return p
def stop(p): alive=p.poll() is None; p.kill(); return alive,p.communicate()[0].strip()
def conn(rate,magic=b'OAP1'):
    c=socket.socket(socket.AF_UNIX); c.settimeout(8); c.connect(SK); c.sendall(magic+struct.pack('<I',rate)); return c,c.recv(1)
def rd(x):
    try: return open(f'{D}/log{x}','rb').read()
    except FileNotFoundError: return b''
bad=0
def check(n,ok,extra=''):
    global bad; bad+=not ok; print('PASS' if ok else 'FAIL',n,extra)
rnd=random.Random(1)
p=start(); allpcm=b''
for rate,size in ((44100,8192*20),(96000,8192*7+808),(192000,8)):
    pcm=rnd.randbytes(size); c,k=conn(rate)
    i=0
    while i<len(pcm): n=rnd.randint(1,9000); c.sendall(pcm[i:i+n]); i+=n
    c.close(); allpcm+=pcm; time.sleep(.8); check(f'play {rate}',k==b'K')
check('bit-perfect ring',rd('.ring')==allpcm,len(allpcm)); check('bit-perfect oss',rd('.oss')==allpcm)
c,k=conn(12345); check('bad rate refused',k==b'F'); c.close(); c,k=conn(44100,b'XXXX'); check('bad magic refused',k==b'F'); c.close()
c,k=conn(48000); c.sendall(bytes(8192)); time.sleep(3); L=rd('').decode().split('\n'); check('silent client is dropped after 2 s',L[-2]=='ring close'); c.close()
alive,out=stop(p); check('app alive',alive); print('  first session:',' | '.join(L[:L.index('ring close')+1])); print('  output:',out.replace('\n',' | ')); check('LD_PRELOAD not inherited','main: gone' in out)
p=start('busy'); c,k=conn(44100); check('busy refused, sinks untouched',k==b'B' and rd('')==b''); check('alive',stop(p)[0])
p=start('throw'); c,k=conn(44100); c.close(); time.sleep(.5); L=rd('').decode().split('\n'); check('exception survived + cleaned up',k==b'E' and 'oss mute 1' in L and 'ring close' in L); c,k=conn(44100); check('still answers',k==b'E'); check('alive',stop(p)[0])
p=start('steal'); c,k=conn(44100)
try:
    for _ in range(20): c.sendall(bytes(8192)); time.sleep(.02)
except OSError: pass
time.sleep(.5); L=rd('').decode().split('\n'); check('takeover: let go without closing',L[-2]=='stolen'); check('alive',stop(p)[0])
os.path.exists(SK) and os.unlink(SK); print('failures:',bad); sys.exit(bad>0)
