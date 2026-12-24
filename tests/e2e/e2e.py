"""End to end: aiosendspin server (as in Music Assistant) on this computer -> encrypted -> sendspin-onkyo and avrshim,
both ARM in qemu on $TEST_HOST -> fake sound library whose clock is FAKE_PPM off. Compares every sample."""
import os, asyncio, re, subprocess, sys
import numpy as np
from aiosendspin.server import SendspinServer
from aiosendspin.server.audio import AudioFormat
from aiosendspin.noise.keys import Identity
from aiosendspin.noise.trust_store import InMemoryServerPairingStore
from aiosendspin.noise.pairing import PairingAttempt
from aiosendspin.models.types import PairMethod, PairingCodeFormat, AudioCodec
import os; BIN = os.environ.get('BIN', 'sendspin-onkyo'); PPM = sys.argv[1]; OUT = sys.argv[2]; PORT = 18927; HOST = os.environ['TEST_HOST']; QEMU = os.environ.get('QEMU', 'qemu-arm')
PARTS = [(int(r), int(s)) for r, s in (x.split(':') for x in sys.argv[3].split(','))]; V = '-v' if '-v' in sys.argv else ''
R = f'''cd /tmp/avrshim-test/pkg; Q={QEMU}; rm -f /tmp/avrpcm.sock log*; mkdir -p state
timeout 75 $Q -cpu arm926 -L root -E LD_PRELOAD=$PWD/avrshim.so -E FAKE= -E FAKE_PPM={PPM} -E FAKE_BUF={os.environ.get("BUF", "65536")} -E FAKE_BURST={os.environ.get("BURST", "80")} -E FAKE_LOG=$PWD/log -E LD_LIBRARY_PATH=/lib ./netapp $PWD/libavrsnd.so >shim.out 2>&1 &
N=$!; python3 fakeiscp.py & I=$!; sleep 1; $Q -cpu arm926 ./{BIN} {V} -p -d $PWD/state -u ws://127.0.0.1:{PORT}/sendspin 2>&1 & C=$!
(while kill -0 $C 2>/dev/null; do sleep 5; done) & read x; grep VmHWM /proc/$C/status; awk '{{print "cpu seconds", ($14+$15)/100}}' /proc/$C/stat; kill $C; sleep 1; kill $N $I; cat shim.out | grep avrshim; echo END'''
async def main():
    loop = asyncio.get_running_loop()
    srv = SendspinServer(loop, Identity.generate(), 'test', pairing_store=InMemoryServerPairingStore())
    await srv.start_server(PORT, '127.0.0.1', discover_clients=False)
    p = await asyncio.create_subprocess_exec('ssh', '-R', f'{PORT}:127.0.0.1:{PORT}', HOST, R, stdin=subprocess.PIPE, stdout=subprocess.PIPE)
    code = loop.create_future(); end = asyncio.Event()
    async def read():
        async for l in p.stdout:
            l = l.decode().rstrip()
            if m := re.search(r'pairing code: (\S+)', l): code.set_result(m[1]); l = 'pairing code: (received)'
            if l: print('   |', l, flush=True)
            if l == 'END': end.set()
    asyncio.create_task(read())
    for _ in range(200):
        if srv.connected_clients: break
        await asyncio.sleep(.1)
    cl = srv.connected_clients[0]
    async def give(): return await code
    await asyncio.wait_for(srv.initiate_pairing(cl.client_id, PairingAttempt(PairMethod.DYNAMIC_PAIRING_CODE, give, PairingCodeFormat.DIGITS)), 20)
    print('paired:', cl.is_paired); await asyncio.sleep(2); cl = srv.connected_clients[0]
    role = cl.roles_by_family('player')[0]; print('volume from receiver:', role.get_player_volume(), 'muted', role.get_player_muted())
    from aiosendspin.models.types import MediaCommand
    pressed = asyncio.Event()
    cl.group.add_event_listener(lambda g, e: (print('server event:', type(e).__name__), pressed.set()) if type(e).__name__ == 'ControllerPlayEvent' else print('PASS server event:', type(e).__name__) if type(e).__name__ == 'ControllerPauseEvent' else None)
    cl.group.group_role('controller').set_supported_commands([MediaCommand.PLAY, MediaCommand.PAUSE])
    try: await asyncio.wait_for(pressed.wait(), 10); print('PASS menu entry asks the server to play')
    except asyncio.TimeoutError: print('FAIL no play command from the menu entry')
    from aiosendspin.server.roles.metadata.state import Metadata
    cl.group.group_role('metadata').set_metadata(Metadata(title='Sunrise', artist='Simply Red', album='Home', track=2, track_progress=80000, track_duration=199000, playback_speed=1000))
    rng = np.random.default_rng(1)
    for rate, secs in PARTS:
        n = rate * secs; t = np.arange(n) / rate
        x = np.stack([np.sin(2*np.pi*f*t) * 3e6 for f in (440, 623)], 1) + rng.normal(0, 60000, (n, 2)); x = x.astype('<i4'); x[0] = 4242421
        pcm = np.frombuffer(x.tobytes(), 'u1').reshape(-1, 4)[:, :3].tobytes()
        np.save(f'{OUT}/src{rate}.npy', (x << 8).astype('<i4'))
        for r in cl.roles_by_family('player'): r.set_preferred_format(AudioFormat(rate, 24, 2), AudioCodec.FLAC)
        st = cl.group.start_stream(); role = cl.roles_by_family('player')[0]; loop.call_later(1, role.set_volume, 40); loop.call_later(2, role.set_mute, True); loop.call_later(3, role.set_mute, False); step = rate // 10 * 6
        for i in range(0, len(pcm), step):
            st.prepare_audio(pcm[i:i+step], AudioFormat(rate, 24, 2)); await st.commit_audio(); await st.sleep_to_limit_buffer(4_000_000)
        loop.call_later(4, cl.group.group_role('metadata').set_metadata, Metadata(title='Jóga', artist='Björk', track_progress=0, track_duration=305000, playback_speed=1000))
        await asyncio.sleep(5.5); st.stop(); print('volume after knob:', role.get_player_volume()); await asyncio.sleep(1)
    await srv.close(); p.stdin.write(b'\n'); await p.stdin.drain(); await asyncio.wait_for(end.wait(), 10)
asyncio.run(asyncio.wait_for(main(), 95))
subprocess.run(['scp', '-q', HOST + ':/tmp/avrshim-test/pkg/log*', OUT], check=True)
got = np.fromfile(f'{OUT}/log.ring', '<i4').reshape(-1, 2); bad = 0
for rate, _ in PARTS:
    src = np.load(f'{OUT}/src{rate}.npy'); at = np.flatnonzero((got[:, 0] == src[2000, 0]) & (got[:, 1] == src[2000, 1]))
    if not len(at): print(rate, 'NOT FOUND'); bad = 1; continue
    a = at[0] - 2000; lead = 0
    while lead < 2000 and (a + lead < 0 or not (got[a+lead] == src[lead]).all()): lead += 1
    g = got[a+lead:a+len(src)]; s = src[lead:lead+len(g)]; diff = np.flatnonzero((g != s).any(1))
    ok = len(diff) == 0 and len(g) == len(src) - lead; bad += not ok
    print('PASS' if ok else 'FAIL', rate, 'Hz: frames', len(src), 'missing at start', lead, 'compared', len(g), 'first difference', diff[:1])
print(open(f'{OUT}/log').read()); sys.exit(bad)
