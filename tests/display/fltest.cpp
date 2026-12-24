#include <sys/stat.h>
#include <fcntl.h>
// Preloaded into a copy of the real netapp (see fltest.py): draws through fldisplay.h with Onkyo's own code and prints the
// bytes that would go to the display. Sends its texts the way the player does, to a thread waiting in epoll_wait.
#include "../../shim/avrshim.cpp"
static uint8_t core[0x1000], services[5] = {0x0e, 4, 0x0a, 0x12, 0x18}; static void *context() { return core; }
// stands in for the receiver's libiconv, which the test copy lacks: UTF-8 to UCS-2, and says what was asked for
static bool big; 
extern "C" void *libiconv_open(const char *to, const char *from) { static int n; if (n++ < 3) printf("iconv %s -> %s\n", from, to); big = !strstr(to, "LE"); return (void *)1; }
extern "C" int libiconv_close(void *) { return 0; }
extern "C" size_t libiconv(void *, char **in, size_t *il, char **out, size_t *ol)
{
	while (in && *in && *il) {
		unsigned char *p = (unsigned char *)*in; unsigned c = *p, k = c < 128 ? 1 : c < 0xe0 ? 2 : c < 0xf0 ? 3 : 4;
		if (k > *il) { errno = EINVAL; return -1; }
		if (*ol < 2) { errno = E2BIG; return -1; }
		c = k == 1 ? c : k == 2 ? (c & 31) << 6 | (p[1] & 63) : (c & 15) << 12 | (p[1] & 63) << 6 | (p[2] & 63);
		(*out)[!big] = c >> 8; (*out)[big] = c; *out += 2; *ol -= 2; *in += k; *il -= k;
	}
	return 0;
}
static void packet(const char *what)
{
	unsigned char *(*get)(int); *(void **)&get = dlsym(RTLD_DEFAULT, "_ZN3Avr8ViewInfo2FL9FLMakeCom7GetInstEh");
	unsigned char **v = (unsigned char **)get(0);
	printf("== %s: %d bytes\n", what, (int)(v[4] - v[3]));
	for (unsigned char *p = v[3]; p < v[4]; p++) printf("%02x%s", *p, (p - v[3]) % 32 == 31 ? "\n" : " ");
	printf("\n   |");
	for (unsigned char *p = v[3]; p < v[4]; p++) putchar(*p >= 32 && *p < 127 ? *p : '.');
	printf("|\n"); fflush(stdout);
}
static void put(const char *m, int n = -1)
{
	int s = socket(AF_UNIX, SOCK_DGRAM, 0); sockaddr_un a; memset(&a, 0, sizeof a); a.sun_family = AF_UNIX; strcpy(a.sun_path, META);
	sendto(s, m, n < 0 ? strlen(m) : n, 0, (sockaddr *)&a, sizeof a); close(s);
}
static bool has(const char *t)
{
	unsigned char *(*get)(int); *(void **)&get = dlsym(RTLD_DEFAULT, "_ZN3Avr8ViewInfo2FL9FLMakeCom7GetInstEh");
	unsigned char **v = (unsigned char **)get(0); return memmem(v[3], v[4] - v[3], t, strlen(t)) != 0;
}
static void check(const char *what, bool ok) { printf("%s: %s\n", ok ? "PASS" : "FAIL", what); fflush(stdout); }
static void pump() { fl_receive(); }
#define TOUCH(f) close(open(f, O_WRONLY | O_CREAT, 0644))
static long rss() { FILE *f = fopen("/proc/self/status", "r"); char l[99]; long k = 0; while (fgets(l, 99, f)) sscanf(l, "VmRSS: %ld", &k); fclose(f); return k; }
static unsigned char loop_[4096] __attribute__((aligned(8)));
static void *feeder(void *) // while the main thread is in netapp's own main loop
{
	usleep(500000); put("0 65 219 3 2\nLater\nMain loop\nX"); usleep(900000); packet("drawn from netapp's main loop"); check("title there", has("Later")); core[0x9ec] = 1; usleep(400000); check("main loop: cursor on Pandora, name shown", has("Sendspin")); core[0x9ec] = 2; usleep(400000); check("main loop: name gone", !has("Sendspin")); usleep(7800000); put("0 65 219 3 2\nLater\nMain loop\nX"); usleep(400000); check("track back 8 s after browsing", has("Later")); usleep(3700000); check("player gone: menu back by itself", !has("Later"));
	void **q = (void **)(loop_ + 0x54), **first = q + 2, **last = q + 6; // queue of keys
	void (*key)(void *, const void *); *(void **)&key = dlsym(RTLD_DEFAULT, "_ZN3avr12message_loop8send_keyERK8KeyEvent");
	static int k[16]; timeval a, b; int n = 0, slow = 0;
	for (; n < 40; n++) { gettimeofday(&a, 0); key(loop_, k); do { usleep(1000); gettimeofday(&b, 0); } while (*first != *last && b.tv_sec - a.tv_sec < 3); long ms = (b.tv_sec - a.tv_sec) * 1000L + (b.tv_usec - a.tv_usec) / 1000; if (ms > 100) slow++; if (n % 4 == 0) put("0 66 219 3 2\nLater\nMain loop\nX"); usleep(20000); }
	printf("%s: netapp's own work, %d keys, %d slow, queue %s\n", !slow && *first == *last ? "PASS" : "FAIL", n, slow, *first == *last ? "empty" : "stuck");
	long r0 = rss(); clock_t c0 = clock(); usleep(3000000); long ms = (clock() - c0) * 1000L / CLOCKS_PER_SEC;
	printf("%s: waiting costs %ld ms cpu in 3 s\n", ms < 150 ? "PASS" : "FAIL", ms); (void)r0;
	FILE *f = fopen("/tmp/avr/display.log", "r"); char l[200]; while (f && fgets(l, 200, f)) printf("log: %s", l);
	unlink("/tmp/avr/display.log"); unlink(META); printf("done\n"); fflush(stdout); kill(getpid(), SIGKILL); return 0;
}
static uint8_t down[16] = {0, 1, 1};
static uint8_t k1[16] = {1, 20, 1}, k2[16] = {1, 83, 1};
struct fltest { fltest() {
	void (*active)(void *, bool); *(void **)&active = dlsym(RTLD_DEFAULT, "_ZN3Avr8ViewInfo2FL9FLCommand6ActiveEb");
	mkdir("/tmp/avr", 0755); if (fl_fd < 0) { unlink(META); fl_open(); } if (!fl_find()) _exit(1);
	active(FL.inst(1), true);
	*(uint8_t **)(core + 0x9e0) = services; *(uint8_t **)(core + 0x9e4) = services + 5; core[0x9ec] = 0; FL.context = context; fl_moved();
	((unsigned char *)FL.inst(1))[0x14] = 14; // columns; netapp learns these from the display
	put("0 5 219 3 1\nEvery Breath You Take\nThe Police\nSynchronicity"); pump(); packet("playing");
	put("0 0 0 0 2\nBj\xc3\xb6rk \xe2\x80\x93 J\xc3\xb3ga \xe6\x97\xa5\xe6\x9c\xac\nSigur R\xc3\xb3s\n"); pump(); packet("accents, no album, no length");
	char big[1300]; int n = snprintf(big, sizeof big, "0 0 9 1 3\n"); memset(big + n, 'x', 1200); strcpy(big + n + 1200, "\nA\nB"); put(big); pump(); packet("very long title");
	put("garbage"); put("0 1\n"); put("9 9 9 9 9\na\nb\nc"); put("0 0 0 0 4\nno artist line"); put("\0\0\0", 3); pump(); printf("bad input survived\n");
	{ // netapp's menu and the track
		void *fl = FL.inst(1); int (*top)(void *, const fl_top *) = (int (*)(void *, const fl_top *))0x250e98; // through the patched entry
		put("0 5 219 3 7\nGuarded\nA\nB"); pump(); check("track is shown", has("Guarded"));
		fl_top m; memset(&m, 0, sizeof m); FL.text(&m.dov); m.kind = 1; m.status = 2;
		usleep(300000); check("menu kept away while playing", top(fl, &m) == 1 && has("Guarded"));
		{ // the title keeps scrolling: netapp wants its menu, the next second comes, and the position stays
			void (*upd)(void *); *(void **)&upd = dlsym(RTLD_DEFAULT, "_ZN3Avr8ViewInfo2FL9FLCommand15SetScreenUpdateEv");
			int *dov = (int *)((char *)fl + 0x94); unsigned char *v = *(unsigned char **)((char *)fl + 0x64); int *inf = (int *)(v + 0x24);
			put("0 5 219 3 7\nA title that is much too long\nA\nB"); pump(); *dov = 4; *inf = 4;
			put("0 6 219 3 7\nA title that is much too long\nA\nB"); pump(); printf("position %d %d\n", *dov, *inf); check("scrolling goes on, next second", *dov == 4 && *inf == 4);
			upd(fl); top(fl, &m); put("0 7 219 3 7\nA title that is much too long\nA\nB"); pump(); printf("position %d %d\n", *dov, *inf); check("scrolling goes on after netapp's redraw", *dov == 4 && *inf == 4);
			put("0 0 100 3 8\nAnother title that is too long\nA\nB"); pump(); check("new track starts at the beginning", *dov == 0 && *inf == 0);
		}
		put("3 0 0 0 0\n\n\n"); pump(); check("menu back when the player lets go", !has("Guarded") && !fl_now.shown);
		int e = top(fl, &m); if (!e) FL.reflect(fl, false); check("then netapp draws its menu itself", e == 0);
		put("0 5 219 3 8\nGuarded\nA\nB"); pump();
		fl_now.shown = false; fl_draw(fl, 0, 1, 2, 3, 99, "Spotify song", "x", "y"); fl_now.shown = true; // netapp shows something of its own
		put("3 0 0 0 0\n\n\n"); pump(); check("another screen of netapp is left alone", has("Spotify song"));
		FL.assign(&m.dov.text, "Connecting...", 13); m.dov.type = 10; m.dov.head[2] = 1; put("0 5 219 3 9\nGuarded\nA\nB"); pump();
		e = top(fl, &m); if (!e) FL.reflect(fl, false); check("Connecting... gets through", e == 0 && has("Connect")); FL.free(&m.dov);
		put("3 0 0 0 0\n\n\n"); pump();
	}
	{ // the name in the menu
		void *fl = FL.inst(1); int (*top)(void *, const fl_top *) = (int (*)(void *, const fl_top *))0x250e98;
		fl_top m; memset(&m, 0, sizeof m); FL.text(&m.dov); m.kind = 1; m.status = 2;
		top(fl, &m); FL.reflect(fl, false); check("other entry: no name of ours", !has("Sendspin"));
		core[0x9ec] = 1; check("cursor move seen", fl_moved()); fl_browse(); check("on Pandora: Sendspin", has("Sendspin")); packet("menu on our entry");
		top(fl, &m); FL.reflect(fl, false); check("netapp's redraw keeps it", has("Sendspin"));
		{ // a button on our name
			void (*key)(void *, const uint8_t *) = (void (*)(void *, const uint8_t *))0xbb528;
			int l = socket(AF_INET, SOCK_STREAM, 0); const uint8_t at[16] = {2, 0, 60128 >> 8, 60128 & 255, 127, 0, 0, 1}; char g[64] = ""; int one = 1;
			setsockopt(l, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one); check("fake receiver", !bind(l, (const struct sockaddr *)at, 16) && !listen(l, 4));
			key(0, down); check("button on our name: text away", !has("Sendspin"));
			pollfd w = {l, POLLIN, 0}; int c = poll(&w, 1, 3000) == 1 ? accept(l, 0, 0) : -1; int n = c < 0 ? 0 : read(c, g, 63);
			check("same button to the receiver", n == 27 && !memcmp(g, "ISCP", 4) && !memcmp(g + 16, "!1NTCDOWN\r\n", 11)); printf("got %d\n", n);
			key(0, down); check("comes back: no second try", poll(&w, 1, 600) == 0); if (c >= 0) close(c); close(l);
			top(fl, &m); FL.reflect(fl, false); check("name stays away until the cursor moves", !has("Sendspin"));
			core[0x9ec] = 2; fl_moved(); fl_browse(); core[0x9ec] = 1; fl_moved(); fl_browse(); check("back on Pandora: name again", has("Sendspin"));
		}
		core[0x9ec] = 2; check("cursor moves on", fl_moved()); fl_browse(); check("name gone", !has("Sendspin")); check("no move, nothing to do", !fl_moved());
		fl_draw(fl, 0, 1, 2, 3, 99, "Spotify song", "x", "y"); core[0x9ec] = 1; fl_moved(); fl_browse(); check("netapp's other screen left alone", has("Spotify song"));
		fl_now.hold = 0; put("0 5 219 3 21\nOver menu\nA\nB"); pump(); check("track over it", has("Over menu")); core[0x9ec] = 0; fl_moved(); fl_browse(); check("browsing: menu back", !has("Over menu") && !fl_now.shown);
		*(uint8_t **)(core + 0x9e0) = 0; check("no list yet: no crash", fl_service() == -1); *(uint8_t **)(core + 0x9e0) = services; fl_now.hold = 0; FL.free(&m.dov);
	}
	{ // buttons; the rest of netapp's key handling needs a real object, so jump back right after ours
		unsigned *f = (unsigned *)0xbb530; mprotect((void *)0xbb000, 4096, 7); unsigned old[2] = {f[0], f[1]};
		f[0] = 0xe24cb004; f[1] = 0xe89da8f0; // sub fp, ip, #4; ldm sp, {r4-r7, fp, sp, pc}
		__builtin___clear_cache((char *)f, (char *)(f + 2));
		void (*key)(void *, const uint8_t *) = (void (*)(void *, const uint8_t *))0xbb528;
		put("0 5 219 3 11\nButton\nA\nB"); pump(); key(0, k2); check("internal key: track stays", fl_now.shown);
		key(0, k1); check("button: menu at once", !fl_now.shown && !has("Button"));
		put("0 6 219 3 11\nButton\nA\nB"); pump(); check("and it stays while browsing", !fl_now.shown);
		fl_now.hold = 0; put("0 7 219 3 11\nButton\nA\nB"); pump(); check("track back afterwards", fl_now.shown && has("Button"));
		put("3 0 0 0 0\n\n\n"); pump(); f[0] = old[0]; f[1] = old[1]; __builtin___clear_cache((char *)f, (char *)(f + 2));
	}
	long k = 0; for (int i = 0; i < 3000; i++) { char m[200]; snprintf(m, sizeof m, "0 %d 300 1 %d\nTitle %d\nArtist\nAlbum", i % 300, i / 100, i); put(m); pump(); if (i == 500) k = rss(); }
	printf("%s: memory %ld -> %ld kB over 2500 draws\n", rss() - k < 100 ? "PASS" : "FAIL", k, rss());
	printf("%s: this netapp recognised\n", fl_site ? "PASS" : "FAIL"); fflush(stdout);
	void (*ctor)(void *), (*run)(void *);
	*(void **)&ctor = dlsym(RTLD_DEFAULT, "_ZN3avr12message_loopC1Ev"); *(void **)&run = dlsym(RTLD_DEFAULT, "_ZN3avr12message_loop3runEv");
	ctor(loop_); pthread_t t; pthread_create(&t, 0, feeder, 0); run(loop_); printf("FAIL: main loop returned\n"); fflush(stdout); kill(getpid(), SIGKILL);
} } fltest_;
