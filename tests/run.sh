#!/bin/bash
# usage: TEST_HOST=<Linux machine over ssh> tests/run.sh <receiver's /lib folder> [install] [shim] [display <real netapp>] [e2e]
# The machine needs python3, busybox, unshare and qemu-arm (QEMU=path). Build dist/ first. shim, display and e2e share a
# socket, so they run one after another. e2e also needs python with aiosendspin 14 and numpy here (PY=path).
set -e; U=$(cd "$1" && pwd); shift; cd "$(dirname "$0")/.."; : "${TEST_HOST:?say which machine}"; H=$TEST_HOST; QEMU=${QEMU:-qemu-arm}; B=$PWD/build/test; mkdir -p "$B"
CXX=${CXX:-arm-linux-gnueabi-g++}; A="-march=armv5te -mtune=arm926ej-s -mfloat-abi=soft -marm -Os -nostdlib -fno-stack-protector -U_FORTIFY_SOURCE -Wl,--hash-style=sysv -Wl,-z,norelro -Wl,--unresolved-symbols=ignore-all"
L="$U/libpthread-0.9.29.so $U/libdl-0.9.29.so $U/libuClibc-0.9.29.so $U/libgcc_s.so.1 $U/libstdc++.so.6.0.9"
pkg() { # stand-ins for netapp and Onkyo's sound library
	rm -rf "$B/pkg"; mkdir -p "$B/pkg/root"; cp -RL "$U" "$B/pkg/root/lib"; chmod +x "$B"/pkg/root/lib/*
	$CXX -x c++ -std=gnu++11 -fpermissive -w $A -no-pie -Wl,--dynamic-linker=/lib/ld-uClibc.so.0 -o "$B/pkg/netapp" tests/shim/fakeapp.c -x none $L
	$CXX -std=gnu++11 $A -fPIC -shared -fno-threadsafe-statics -Wl,-soname,libavrsnd.so -o "$B/pkg/libavrsnd.so" tests/shim/fakesnd.cpp $L
	cp dist/avrshim.so dist/sendspin-onkyo tests/shim/run.py tests/e2e/fakeiscp.py "$B/pkg/"
	ssh $H 'rm -rf /tmp/avrshim-test; mkdir /tmp/avrshim-test'; tar cf - -C "$B" pkg | ssh $H 'tar xf - -C /tmp/avrshim-test 2>/dev/null'
}
while [ $# -gt 0 ]; do case $1 in
	install)
		ssh $H 'rm -rf /tmp/sst; mkdir -p /tmp/sst/bin /tmp/sst/www'
		{ sed -n '/^PATH=/p;/^APP=/p;/^F=/p;/^D=/p;/^SOCK=/p;/^BB=/p;/^LOG=/p;/^reload()/,/^}/p' install/sendspin.init; echo reload; } > "$B/reload.sh"
		scp -q dist/avrshim.so dist/sendspin-onkyo dist/sendspin.init $H:/tmp/sst/www/; scp -q dist/install.sh "$B/reload.sh" $H:/tmp/sst/bin/; scp -q tests/install/test.sh $H:/tmp/sst/
		ssh $H 'cd /tmp/sst; cp www/avrshim.so www/orig.so; cp -L $(ls /lib*/*/libm.so.6 /lib*/libm.so.6 2>/dev/null | head -1) www/true.so; head -c 5000 /dev/urandom > www/broken.so
			b=$(command -v busybox || echo /usr/bin/busybox); cp $b bin/busybox; for a in $(bin/busybox --list); do [ $a = busybox ] || ln -sf busybox bin/$a; done
			cd www; python3 -m http.server 18098 --bind 127.0.0.1 >/dev/null 2>&1 & W=$!; sleep 1; cd /tmp/sst
			timeout 100 unshare -rm --pid --fork --mount-proc bash test.sh 2>&1 | grep -E "PASS|FAIL|error"; kill $W; cd /; rm -rf /tmp/sst' ;;
	shim) pkg; ssh $H "cd /tmp/avrshim-test/pkg; QEMU=$QEMU timeout 60 python3 run.py" || true ;;
	display) # Onkyo's real drawing code, in a copy of netapp that you supply
		D="$B/fltest"; rm -rf "$D"; mkdir -p "$D/root"; cp -RL "$U" "$D/root/lib"; chmod +x "$D"/root/lib/*
		python3 tests/display/fltest.py "$2" "$D/netapp"; chmod +x "$D/netapp"; SRC=$PWD/tests/display/fltest.cpp OUT=$D/fltest.so shim/build.sh "$U"; shift
		tar cf - -C "$B" fltest | ssh $H 'rm -rf /tmp/fltest; tar xf - -C /tmp 2>/dev/null; cd /tmp/fltest; timeout -s KILL 30 unshare -rn sh -c "ip link set lo up; exec \"\$@\"" x '$QEMU' -cpu arm926 -L root -E LD_LIBRARY_PATH=/lib -E LD_PRELOAD=$PWD/fltest.so ./netapp >out 2>&1
			tr -d "\0" <out | grep -aE "^(PASS|FAIL)|resolve"; rm -rf /tmp/fltest /tmp/avrmeta.sock /tmp/avrpcm.sock; rm -f /tmp/avr/display.log; rmdir /tmp/avr 2>/dev/null' || true ;;
	e2e) # alone with a normal and a very large clock error, joining a group, with -s, and a changed output delay
		pkg; mkdir -p "$B/e2e"; export QEMU
		e2e() { ${PY:-python3} tests/e2e/e2e.py $1 "$B/e2e" 44100:$2 $3 2>&1 | grep -E "^PASS|FAIL|ran dry|group|Lost sync|Error" || true; }
		export EXPECT GROUP DELAY; EXPECT=exact e2e 15 9; EXPECT=exact e2e 900 20; EXPECT=group GROUP=9 e2e 500 16; EXPECT=corrected e2e 100 9 -s; EXPECT=delay DELAY=5 e2e 15 9 ;;
esac; shift; done
