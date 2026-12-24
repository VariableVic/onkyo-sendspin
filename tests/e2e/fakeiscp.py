# the receiver's eISCP on the test machine's loopback: off, on input 02, volume 0x21; answers like the TX-8150 and logs commands
import asyncio, struct, sys
st = {'PWR': '00', 'SLI': '02', 'MVL': '21', 'AMT': '00'}
async def h(r, w):
    def say(c):
        m = f'!1{c}{st[c]}\x1a\r\n'.encode(); w.write(b'ISCP' + struct.pack('>IIB3x', 16, len(m), 1) + m)
    async def knob():
        await asyncio.sleep(16); st['MVL'] = '10'; say('MVL'); await asyncio.sleep(2); st['PWR'] = '00'; say('PWR')
    asyncio.create_task(knob())
    def raw(t):
        m = f'!1{t}\x1a\r\n'.encode(); w.write(b'ISCP' + struct.pack('>IIB3x', 16, len(m), 1) + m)
    async def menu():
        for wait in (8, 5): # before the music, and during it
            await asyncio.sleep(wait); raw('NLT0462000000000000FFFF00'); await asyncio.sleep(1)
            raw('NLTF331000000010110FFFF00Pandora'); raw('NCPX<?xml version="1.0"?><popup title="Pandora">')
    asyncio.create_task(menu())
    while True:
        a = await r.readexactly(16); m = (await r.readexactly(struct.unpack('>I', a[8:12])[0])).decode().strip()
        c, v = m[2:5], m[5:]
        if v != 'QSTN': st[c] = v; print('eiscp command', c, v, flush=True)
        say(c)
class Meta(asyncio.DatagramProtocol): # what would go to the display, without the time repeating
    n = 0
    def datagram_received(self, d, a):
        self.n += 1
        print('display', self.n, d.decode().replace('\n', ' | '), flush=True)
async def serve():
    s = await asyncio.start_server(h, '127.0.0.1', 60128)
    import os
    await asyncio.sleep(1)
    try: os.unlink('/tmp/avrmeta.sock')
    except FileNotFoundError: pass
    await asyncio.get_running_loop().create_datagram_endpoint(Meta, local_addr='/tmp/avrmeta.sock', family=__import__('socket').AF_UNIX)
    async with s: await s.serve_forever()
try: asyncio.run(asyncio.wait_for(serve(), 60))
except Exception: pass
