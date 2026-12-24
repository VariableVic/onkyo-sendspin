// avrshim.so - preloaded into netapp: takes PCM on /tmp/avrpcm.sock and plays it through Onkyo's own sinks,
// in the same order as Avr::Player::AirPlayPlayer (OpenPlayer / SoundThread / ClosePlayer).
// ("OAP2" instead of "OAP1": also get one byte 'a' back for every block of 1024 frames handed to the DSP.)
// Client: connect (SOCK_STREAM), send "OAP1" + rate (u32 LE), read one byte ('K' = playing, 'B' = busy,
// 'F' = bad rate, 'E' = error), then send S32_LE stereo at that rate, untouched, until closing.
// Everything is looked up at the first client, so without one this does nothing but wait in accept().
#include <dlfcn.h>
#include <errno.h>
#include <poll.h>
#include <stdarg.h>
#include <time.h>
#include <fcntl.h>
#include <pthread.h>
#include <sched.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <sys/un.h>
#include <unistd.h>

#define SOCK "/tmp/avrpcm.sock"
#define MUTE_US 250000 // second argument of ringio_sink::send_mute_control in AirPlayPlayer

struct pcm_format { uint16_t channels, bits; uint32_t rate; uint8_t a, b; };

static struct {
	void *(*rget)(); int (*ropened)(void *); int (*ropen)(void *, int, int); int (*rfmt)(void *, const pcm_format *);
	void (*rmute)(int, int, int, int); int (*rwrite)(void *, const char *, int); void (*rclose)(void *);
	void *(*oget)(); int (*oopened)(void *); int (*oopen)(void *, const char *, int, int); int (*ofmt)(void *, const pcm_format *);
	void (*omute)(int); int (*owrite)(void *, const char *, int); void (*oclose)(void *);
	int ready;
} S;

static void say(const char *m) { char b[256]; int n = snprintf(b, sizeof b, "[avrshim] %s\n", m); if (n > 0) (void)!write(2, b, n < (int)sizeof b ? n : (int)sizeof b - 1); }

// The library must already be in netapp: a second copy would have its own state next to netapp's.
static int resolve()
{
	if (S.ready) return 1;
	char line[512], path[256] = "";
	unsigned long lo = ~0ul, hi = 0;
	FILE *f = fopen("/proc/self/maps", "r");
	if (!f) return 0;
	while (fgets(line, sizeof line, f)) {
		unsigned long a, b; char p[256];
		if (!strstr(line, "/libavrsnd.so") || sscanf(line, "%lx-%lx %*s %*s %*s %*s %255s", &a, &b, p) != 3) continue;
		if (a < lo) lo = a;
		if (b > hi) hi = b;
		strcpy(path, p);
	}
	fclose(f);
	if (!path[0]) { say("libavrsnd.so is not loaded yet"); return 0; }
	void *h = dlopen(path, RTLD_LAZY);
	if (!h) { say("dlopen failed"); return 0; }
	struct { void **p; const char *n; } t[] = {
#define F(m, n) { (void **)&S.m, "_ZN" n }
		F(rget, "3avr5sound11ringio_sink11getInstanceEv"), F(ropened, "3avr5sound11ringio_sink7is_openEv"),
		F(ropen, "3avr5sound11ringio_sink9open_waitEii"), F(rfmt, "3avr5sound11ringio_sink14set_pcm_formatERKNS0_10pcm_formatE"),
		F(rmute, "3avr5sound11ringio_sink17send_mute_controlEbibb"), F(rwrite, "3avr5sound11ringio_sink5writeEPKci"),
		F(rclose, "3avr5sound11ringio_sink5closeEv"), F(oget, "3avr5sound8oss_sink11getInstanceEv"),
		F(oopened, "K3avr5sound8oss_sink7is_openEv"), F(oopen, "3avr5sound8oss_sink4openEPKcib"),
		F(ofmt, "3avr5sound8oss_sink14set_pcm_formatERKNS0_10pcm_formatE"), F(omute, "3avr5sound8oss_sink17send_mute_controlEb"),
		F(owrite, "3avr5sound8oss_sink5writeEPKci"), F(oclose, "3avr5sound8oss_sink5closeEv"),
	};
	for (unsigned i = 0; i < sizeof t / sizeof *t; i++) {
		unsigned long a = (unsigned long)(*t[i].p = dlsym(h, t[i].n));
		if (a < lo || a >= hi) { say("symbol missing or from a second copy:"); say(t[i].n); return 0; }
	}
	return S.ready = 1;
}

static int read_full(int fd, char *b, int n)
{
	int got = 0;
	while (got < n) {
		int r = recv(fd, b + got, n - got, 0);
		if (r < 0 && errno == EINTR) continue;
		if (r <= 0) break; // closed, or silent for longer than the receive timeout
		got += r;
	}
	return got;
}
static long us() { struct timeval t; gettimeofday(&t, 0); return t.tv_sec * 1000000L + t.tv_usec; }
static void realtime(bool on)
{
	struct sched_param p; // Onkyo's SoundThread uses the highest SCHED_RR priority; half of that is enough
	p.sched_priority = on ? 50 : 0;
	sched_setscheduler(0, on ? SCHED_RR : SCHED_OTHER, &p); // LinuxThreads: 0 = this thread
}
static void reply(int fd, char c) { send(fd, &c, 1, MSG_NOSIGNAL); }

static char buf[8192]; // 1024 frames, one period of the sound card

static void play(int c)
{
	static const uint32_t rates[] = { 44100, 48000, 88200, 96000, 176400, 192000 };
	struct { char magic[4]; uint32_t rate; } h;
	if (read_full(c, (char *)&h, sizeof h) != (int)sizeof h || memcmp(h.magic, "OAP", 3) || (h.magic[3] != '1' && h.magic[3] != '2')) return reply(c, 'F');
	bool acks = h.magic[3] == '2';
	unsigned i = 0;
	while (i < 6 && rates[i] != h.rate) i++;
	if (i == 6) return reply(c, 'F');
	if (!resolve()) return reply(c, 'E');

	void *r = 0, *o = 0;
	bool mine = false, ok = false;
	long wait = 0, omax = 0, rmax = 0, blocks = 0, odd = 0; // us, longest per block
	try {
		r = S.rget(); o = S.oget();
		if (!r || !o) return reply(c, 'E');
		if ((S.ropened(r) & 0xff) || (S.oopened(o) & 0xff)) return reply(c, 'B'); // an Onkyo player has them
		mine = true;
		pcm_format f = { 2, 32, h.rate, 1, 1 };
		S.oopen(o, "/dev/dsp", 0, 0);
		S.ofmt(o, &f);
		S.ropen(r, 2, 1);
		S.rfmt(r, &f);
		S.omute(0);
		S.rmute(0, MUTE_US, 0, 0);
		ok = true;
		say("playing");
		reply(c, 'K');
		realtime(true);
		for (;;) {
			long t0 = us();
			int n = read_full(c, buf, sizeof buf) & ~7;
			// closed underneath us: an Onkyo player took over, leave its state alone
			if (!(S.ropened(r) & 0xff) || !(S.oopened(o) & 0xff)) { mine = false; say("sinks were closed by netapp"); break; }
			long t1 = us(), t2 = t1, t3 = t1;
			if (n) { S.owrite(o, buf, n); t2 = us(); if (S.rwrite(r, buf, n) != n) odd++; t3 = us(); }
			if (acks) send(c, "a", 1, MSG_NOSIGNAL | MSG_DONTWAIT);
			if (n < (int)sizeof buf) break;
			if (t1 - t0 > wait) wait = t1 - t0;
			if (t2 - t1 > omax) omax = t2 - t1;
			if (t3 - t2 > rmax) rmax = t3 - t2;
			blocks++;
		}
	} catch (...) {
		say("Onkyo code threw an exception");
		if (!ok) reply(c, 'E');
	}
	realtime(false);
	if (ok) {
		char m[200];
		int n = snprintf(m, sizeof m, "%ld blocks of 1024 frames; longest wait for data %ld us, /dev/dsp write %ld us, DSP write %ld us; odd DSP results %ld\n", blocks, wait, omax, rmax, odd);
		send(c, m, n, MSG_NOSIGNAL);
		say(m);
	}
	if (!mine) return;
	try {
		S.omute(1);
		S.rmute(1, MUTE_US, 0, 0);
		if (S.oopened(o) & 0xff) S.oclose(o);
		if (S.ropened(r) & 0xff) S.rclose(r);
	} catch (...) { say("exception while closing"); }
	say("stopped");
}

static void *server(void *)
{
	int s = socket(AF_UNIX, SOCK_STREAM, 0);
	struct sockaddr_un a;
	memset(&a, 0, sizeof a);
	a.sun_family = AF_UNIX;
	strcpy(a.sun_path, SOCK);
	unlink(SOCK);
	if (s < 0 || bind(s, (struct sockaddr *)&a, sizeof a) < 0 || listen(s, 1) < 0) { say("cannot listen"); return 0; }
	chmod(SOCK, 0600);
	fcntl(s, F_SETFD, FD_CLOEXEC);
	say("listening on " SOCK);
	for (;;) {
		int c = accept(s, 0, 0);
		if (c < 0) { usleep(200000); continue; }
		fcntl(c, F_SETFD, FD_CLOEXEC);
		struct timeval t = { 2, 0 };
		setsockopt(c, SOL_SOCKET, SO_RCVTIMEO, &t, sizeof t);
		play(c);
		close(c);
	}
}

#include "fldisplay.h"

// The NET menu's text for Pandora is a constant in netapp: let avr::GetServiceNameString (used for that list only)
// point to our name. Only in this very netapp, and only when the text is where it should be. In RAM, not in the file.
static void name_menu_entry(const char *exe)
{
	const char **ref = (const char **)0x20e4b8, *old = (const char *)0x3537a8;
	int f = open(exe, O_RDONLY);
	if (f < 0) return;
	long size = lseek(f, 0, SEEK_END);
	close(f);
	if (size != 3868900) return;
	if (*ref != old || strcmp(old, "Pandora")) return;
	void *page = (void *)((uintptr_t)ref & ~4095u);
	if (mprotect(page, 4096, PROT_READ | PROT_WRITE | PROT_EXEC)) return;
	*ref = "Sendspin";
	fl_site = MAIN_LOOP_WAIT; // this netapp is the known one
	fl_patch();
	mprotect(page, 4096, PROT_READ | PROT_EXEC);
	say(*ref != old && !strcmp(*ref, "Sendspin") ? "NET menu: Pandora is now Sendspin" : "NET menu: not changed");
}

__attribute__((constructor)) static void init()
{
	unsetenv("LD_PRELOAD"); // not into the programs netapp starts
	char exe[256];
	int n = readlink("/proc/self/exe", exe, sizeof exe - 1);
	if (n <= 0) return;
	exe[n] = 0;
	const char *b = strrchr(exe, '/');
	if (!getenv("AVRSHIM_ANY") && strncmp(b ? b + 1 : exe, "netapp", 6)) return;
	name_menu_entry(exe);
	fl_open();
	sigset_t all, old;
	sigfillset(&all);
	pthread_sigmask(SIG_SETMASK, &all, &old); // netapp's signals stay with netapp's threads
	pthread_t t;
	if (pthread_create(&t, 0, server, 0) == 0) pthread_detach(t);
	pthread_sigmask(SIG_SETMASK, &old, 0);
}
