# makes the netapp copy: libraries we do not have left out, the step to the SPI chip skipped. usage: fltest.py <netapp> <out>
import struct,sys
d=bytearray(open(sys.argv[1],'rb').read()); ph=struct.unpack('<I',d[28:32])[0]
seg=[struct.unpack('<8I',d[ph+32*i:ph+32*i+32]) for i in range(struct.unpack('<H',d[44:46])[0])]
off=lambda v:next(o+v-va for t,o,va,p,fs,*r in seg if t==1 and va<=v<va+fs)
dy=next(s for s in seg if s[0]==2); ent=[struct.unpack('<2I',d[dy[1]+8*i:dy[1]+8*i+8]) for i in range(dy[4]//8)]
so=off(dict(ent)[5]); keep={b'libpthread.so.0',b'ld-uClibc.so.0',b'libdl.so.0',b'libstdc++.so.6',b'libgcc_s.so.1',b'libc.so.0',b'libm.so.0'}
for i,(t,v) in enumerate(ent):
    if t==1 and bytes(d[so+v:d.index(0,so+v)]) not in keep: struct.pack_into('<I',d,dy[1]+8*i,0x6ffffef0)
a=0x257d04; assert struct.unpack('<I',d[off(a):off(a)+4])[0]>>24==0xeb
struct.pack_into('<I',d,off(a),0xea000000|((0x257d78-a-8)//4)); open(sys.argv[2],'wb').write(d)
