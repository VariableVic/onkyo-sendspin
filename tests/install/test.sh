#!/bin/bash
# In a private namespace (unshare -rm): install, boot, and the failure cases, with stand-ins for netapp and the player.
set -u; PATH=$PATH:/usr/sbin:/sbin; R=/tmp/sst/r; W=/tmp/sst/www
rm -rf $R; mkdir -p $R/{bin,etc/init.d,etc/rc.d/rcS.d,opt/onkyo/avr/bin,var/opt/onkyo/avr/spotify,tmp,proc,dev,lib,lib64,usr,root}
mount --rbind /proc $R/proc; mount --rbind /dev $R/dev; mount --rbind /usr $R/usr; mount --rbind /lib $R/lib; [ -d /lib64 ] && mount --rbind /lib64 $R/lib64
mount -t tmpfs none $R/tmp; mount -t tmpfs none $R/var/opt/onkyo/avr/spotify; mount --rbind /tmp/sst/bin $R/bin
printf '#!/bin/sh\necho "netapp preload=$LD_PRELOAD args=$*" >> /tmp/netapp.log\n[ -f /tmp/crash ] && exit 1\nexec /bin/sleep 1000\n' > $R/opt/onkyo/avr/bin/netapp; chmod 755 $R/opt/onkyo/avr/bin/netapp; truncate -s 3868900 $R/opt/onkyo/avr/bin/netapp
mkdir -p $R/opt/onkyo/avr/etc/pfsInfo; for l in eng dut; do printf 'A=1\nCMN_LIST_TEXT_PANDORA=Pandora\nB=2\n' > $R/opt/onkyo/avr/etc/pfsInfo/netapp_mongon_$l.properties; done
IN() { chroot $R /bin/sh -c "export PATH=/bin:/usr/bin; $1"; }
ok() { if eval "$2"; then echo "PASS $1"; else echo "FAIL $1"; fi; }
APP=/opt/onkyo/avr/bin/netapp; F=$R/var/opt/onkyo/avr/spotify/sendspin
I='WEB=http://127.0.0.1:18098 SERVER=10.0.0.2 MAC=00:11:22:33:44:55 NAME="My Onkyo" sh /bin/install.sh'
none() { [[ ! -e $F && ! -e $R/etc/init.d/sendspin && ! -L $R/etc/rc.d/rcS.d/S06sendspin ]]; }
out=$(IN 'WEB=http://127.0.0.1:18098 sh /bin/install.sh' 2>&1); ok "no server: refuses, writes nothing" '[[ $out == *"where Music Assistant is"* ]] && none'
out=$(IN 'SERVER=10.0.0.2 sh /bin/install.sh' 2>&1); ok "no download address: refuses" '[[ $out == *"where to download"* ]] && none'
out=$(IN "WEB=http://127.0.0.1:18098 SERVER='x\$(id)' sh /bin/install.sh" 2>&1); ok "odd characters: refuses" '[[ $out == *"odd characters"* ]] && none'
truncate -s 3868901 $R/opt/onkyo/avr/bin/netapp; out=$(IN "$I" 2>&1); ok "unknown firmware: refuses" '[[ $out == *"not known"* ]] && none'; truncate -s 3868900 $R/opt/onkyo/avr/bin/netapp
echo x >> $W/avrshim.so; out=$(IN "$I" 2>&1); ok "damaged download: refuses, writes nothing" '[[ $out == *damaged* && ! -e $F && ! -e $R/etc/rc.d/rcS.d/S06sendspin ]]'
cp $W/orig.so $W/avrshim.so
IN "TIGHT=yes $I" >/dev/null 2>&1; ok "TIGHT=1 starts the player with -s" 'grep -q "^TIGHT=.1.$" $F/config && [[ $(TIGHT=1; MAC=; NAME=n; F=echo; SERVER=x; eval "$(grep "^player()" /tmp/sst/www/sendspin.init | sed "s,\$F/sendspin-onkyo,echo,")"; player) == "-s -n n"* ]]'
out=$(IN "$I" 2>&1); ok "installs" 'grep -q SERVER=.ws://10.0.0.2:8927/sendspin. $F/config && grep -q "NAME=.My Onkyo." $F/config && [[ $out == *"sendspin pair"* && $out == *INSTALLED* && -L $R/etc/rc.d/rcS.d/S06sendspin ]]' ; [[ $out == *INSTALLED* ]] || echo "$out"
echo KEY1 > $F/sendspin.json; out=$(IN 'WEB=http://127.0.0.1:18098 sh /bin/install.sh' 2>&1 ); ok "update keeps key and settings" '[[ $out == *INSTALLED* && $(cat $F/sendspin.json) == KEY1 ]] && grep -q "My Onkyo" $F/config'
# stand-ins: a library that loads, a player that logs
cp $W/true.so $F/avrshim.so; printf '#!/bin/sh\necho "player $*"\nexec /bin/sleep 1000\n' > $F/sendspin-onkyo; chmod 755 $F/sendspin-onkyo
boot() { chroot $R /bin/busybox umount $APP 2>/dev/null; chroot $R /bin/busybox umount /tmp/avr/netapp 2>/dev/null; umount $R/opt/onkyo/avr/etc/pfsInfo/*.properties 2>/dev/null; pkill -f "S06sendspin run"; pkill -f "sleep (1000|120|300|30)$"; rm -rf $R/tmp/*; IN '/etc/rc.d/rcS.d/S06sendspin start'; }
app() { IN "$APP $* >/dev/null 2>&1 & echo \$! > /tmp/n.pid"; sleep 0.5; }
boot; ok "boot: wrapper mounted, netapp kept" 'grep -q " $R$APP " /proc/mounts && grep -q "exec /tmp/avr/netapp" $R$APP'
ok "boot: menu entry renamed, rest kept" '[[ $(cat $R/opt/onkyo/avr/etc/pfsInfo/netapp_mongon_dut.properties | tr "\n" " ") == "A=1 CMN_LIST_TEXT_PANDORA=Sendspin B=2 " ]]'
ok "boot: counts an unproven start" '[[ $(cat $F/tries) == 1 ]]'
sleep 1; ok "player waits for the socket" '! grep -q "^player" $R/tmp/avr/player.log 2>/dev/null'
app -d 1; ok "netapp gets library and arguments" 'grep -q "preload=/var/opt/onkyo/avr/spotify/sendspin/avrshim.so args=-d 1" $R/tmp/netapp.log'
python3 -c "import socket;s=socket.socket(socket.AF_UNIX);s.bind('$R/tmp/avrpcm.sock')"; sleep 3; ok "player starts with key folder and server" 'grep -q "player -a 00:11:22:33:44:55 -n My Onkyo -d /var/opt/onkyo/avr/spotify/sendspin -u ws://10.0.0.2" $R/tmp/avr/player.log'
IN '/etc/init.d/sendspin start' | grep -q "already active"; ok "second start does nothing" '[[ $? == 0 ]]'
( sleep 7; python3 -c "import socket;s=socket.socket(socket.AF_UNIX);s.bind('$R/tmp/avrpcm.sock')" ) &
o=$(IN 'killall() { echo "killall $*" >> /tmp/kills; }; . /bin/reload.sh'); ok "reload: stops the player, restarts netapp, releases the hold" '[[ $o == *"netapp restarted"* && ! -e $R/tmp/avr/hold ]] && grep -q "killall netapp" $R/tmp/kills'
touch $R/tmp/crash; for i in 1 2 3 4; do app; done; ok "restarting netapp: plain after 3 quick restarts" '[[ $(tail -1 $R/tmp/netapp.log) == "netapp preload= args=" ]]'
cp $W/broken.so $F/avrshim.so; boot; app; ok "library that does not load: netapp starts plain or untouched" 'grep -q "^netapp" $R/tmp/netapp.log'
cp $W/true.so $F/avrshim.so; echo 3 > $F/tries; boot; ok "3 unproven starts: left alone" '! grep -q " $R$APP " /proc/mounts'
IN '/etc/init.d/sendspin on' >/dev/null; boot; ok "on: active again" 'grep -q " $R$APP " /proc/mounts'
IN '/etc/init.d/sendspin off' >/dev/null; boot; ok "off: menu says Pandora again" 'grep -q =Pandora $R/opt/onkyo/avr/etc/pfsInfo/netapp_mongon_eng.properties'; ok "off: left alone" '! grep -q " $R$APP " /proc/mounts'
rm -rf $F; boot; ok "files wiped (factory reset): left alone" '! grep -q " $R$APP " /proc/mounts'
umount $R/opt/onkyo/avr/bin/netapp 2>/dev/null; rm -f $R/tmp/avrpcm.sock; IN "$I" >/dev/null 2>&1; printf '#!/bin/sh\necho "player $*"\n' > $F/sendspin-onkyo; mkdir -p $R/tmp/avr; ok "pair: not before it is active" '[[ $(IN "/etc/init.d/sendspin pair") == *"power cycle first"* ]]'
python3 -c "import socket;s=socket.socket(socket.AF_UNIX);s.bind('$R/tmp/avrpcm.sock')"; o=$(IN '/etc/init.d/sendspin pair' 2>&1); ok "pair: player with -p, hold released" '[[ $o == *"-u ws://10.0.0.2:8927/sendspin -p"* && ! -e $R/tmp/avr/hold ]]'
IN '/etc/init.d/sendspin uninstall' >/dev/null 2>&1; ok "uninstall: nothing left" none; boot; ok "uninstall: netapp plain" '! grep -q " $R$APP " /proc/mounts'
