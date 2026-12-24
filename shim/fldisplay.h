// Title, artist, album and time on the receiver's own display, drawn the way netapp does it for its other sources
// (NetTopKeyEvent::DrawDummyPlaybackFlDisplay, PlayViewBluetoothKeyEvent::DrawFlDisplay).
// The player sends datagrams to /tmp/avrmeta.sock: "<status> <seconds> <total> <track> <id>\n<title>\n<artist>\n<album>",
// status 0 playing, 1 paused, 2 stopped, 3 give the display back; id changes with the track. netapp draws from its main thread only, so
// that is where they are read and drawn: see the end.
#define META "/tmp/avrmeta.sock"

struct fl_text { uint8_t head[8]; int type; uint8_t flags[4]; char *text, *raw; void *vec[3]; int last; };       // 40 bytes
struct fl_play { int kind, status; uint16_t time, total, track, pad; int repeat; fl_text info[8], dov; uint8_t indicator[8]; int id; };
typedef char fl_check[sizeof(fl_text) == 40 && sizeof(fl_play) == 392 ? 1 : -1];

struct fl_top { int kind, status; fl_text dov; uint8_t indicator[8]; };                                       // the NET menu, 56 bytes
typedef char fl_check2[sizeof(fl_top) == 56 ? 1 : -1];

// What happens to the display goes to /tmp/avr/display.log, changes only and at most 200 lines.
static void fl_note(const char *f, ...)
{
	static int lines = 0;
	static char last[160];
	char b[160];
	va_list a;
	va_start(a, f);
	vsnprintf(b, sizeof b, f, a);
	va_end(a);
	if (!strcmp(b, last) || ++lines > 200) return;
	strcpy(last, b);
	int o = open("/tmp/avr/display.log", O_WRONLY | O_CREAT | O_APPEND, 0644);
	if (o < 0) return;
	char l[200];
	int n = snprintf(l, sizeof l, "%ld %s\n", (long)time(0), b);
	(void)!write(o, l, n);
	close(o);
}

static struct {
	void *(*inst)(int); void (*text)(fl_text *), (*free)(fl_text *); int (*play)(void *, const fl_play *); void *(*context)();
	void (*reflect)(void *, bool); void (*assign)(char **, const char *, unsigned);
} FL;

static bool fl_find()
{
	static int found = -1;
	if (found >= 0) return found;
	*(void **)&FL.inst = dlsym(RTLD_DEFAULT, "_ZN3Avr8ViewInfo2FL9FLCommand7GetInstENS1_12SESSION_TYPEE");
	*(void **)&FL.text = dlsym(RTLD_DEFAULT, "_ZN3Avr8ViewInfo2FL9FLCommand12_st_TextInfoC1Ev");
	*(void **)&FL.free = dlsym(RTLD_DEFAULT, "_ZN3Avr8ViewInfo2FL9FLCommand12_st_TextInfoD1Ev");
	*(void **)&FL.play = dlsym(RTLD_DEFAULT, "_ZN3Avr8ViewInfo2FL9FLCommand15SetPlaybackInfoERKNS2_23_st_PlaybackCommandInfoE");
	*(void **)&FL.context = dlsym(RTLD_DEFAULT, "_ZN3Avr6System16GetGlobalContextEv");
	*(void **)&FL.reflect = dlsym(RTLD_DEFAULT, "_ZN3Avr8ViewInfo2FL9FLCommand14ReflectCommandEb");
	*(void **)&FL.assign = dlsym(RTLD_DEFAULT, "_ZNSs6assignEPKcj");
	found = FL.inst && FL.text && FL.free && FL.play && FL.reflect && FL.assign && FL.context;
	say(found ? "display: functions found" : "display: functions missing, not used");
	return found;
}

extern "C" int fl_netapp_top(void *fl, const fl_top *p);
static int fl_result;

static void fl_draw(void *fl, int status, int time, int total, int track, int id, const char *title, const char *artist, const char *album)
{
	fl_play p;
	memset(&p, 0, sizeof p);
	for (int i = 0; i < 8; i++) FL.text(&p.info[i]);
	FL.text(&p.dov);
	char t[2][12];
	int v[2] = {time, total};
	for (int i = 0; i < 2; i++) snprintf(t[i], sizeof t[i], v[i] || !i ? "%d:%02d" : "-:--", v[i] / 60, v[i] % 60);
	const struct { int at, type; const char *s; } line[] = {{1, 2, title}, {2, 3, artist}, {3, 4, album}, {4, 14, t[0]}, {5, 15, t[1]}, {6, 16, " "}};
	for (unsigned i = 0; i < sizeof line / sizeof *line; i++) {
		const char *s = *line[i].s ? line[i].s : " ";
		p.info[line[i].at].type = line[i].type;
		FL.assign(&p.info[line[i].at].text, s, strlen(s));
	}
	p.info[7].type = 7;
	const char *s = *title ? title : " ";
	FL.assign(&p.dov.text, s, strlen(s));
	p.dov.head[3] = p.dov.head[4] = 1; // as for Bluetooth
	p.kind = 1; p.status = status; p.time = time; p.total = total; p.track = track; p.repeat = 6; p.id = id;
	int e = FL.play(fl, &p);
	static bool told = false;
	fl_result = e;
	if (e && !told) { told = true; say("display: netapp refused the text"); }
	if (!e) FL.reflect(fl, false);
	for (int i = 0; i < 8; i++) FL.free(&p.info[i]);
	FL.free(&p.dov);
}

// While a track is shown, netapp's own NET menu stays away: the display processor asks for a redraw now and then, and netapp
// answers with the menu. FLCommand::SetNetTopInfo starts with a jump to fl_guard (set in fl_patch); fl_netapp_top is the rest.
#define FL_TOP 0x250e98
asm(".text\n.align 2\n.type fl_netapp_top,%function\nfl_netapp_top:\n mov r12, sp\n push {r4, r5, r6, r7, r8, r11, r12, lr, pc}\n ldr pc, 1f\n1: .word 0x250ea0\n");
// The same for NetTopKeyEvent::KeyEventExecution: someone presses a button while the NET menu is behind the track.
#define FL_KEY 0xbb528
extern "C" void fl_netapp_key(void *self, const uint8_t *key);
asm(".text\n.align 2\n.type fl_netapp_key,%function\nfl_netapp_key:\n mov r12, sp\n push {r4, r5, r6, r7, r11, r12, lr, pc}\n ldr pc, 1f\n1: .word 0xbb530\n");

// And FLCommand::ScrollAllReset: netapp starts every line anew when one changes, and our time changes every second.
#define FL_SCROLL 0x250954
extern "C" int fl_netapp_scroll(void *fl, bool b);
asm(".text\n.align 2\n.type fl_netapp_scroll,%function\nfl_netapp_scroll:\n mov r12, sp\n push {r4, r5, r6, r7, r11, r12, lr, pc}\n ldr pc, 1f\n1: .word 0x25095c\n");
static volatile bool fl_keep = false; // same track, drawing right now
extern "C" int fl_scroll(void *fl, bool b) { return fl_keep ? 0 : fl_netapp_scroll(fl, b); }

static struct { int v[5]; char s[3][404]; bool shown; long long until, hold; int top_status, kept, service; uint8_t mark[40], menu[40], icons[8]; bool named, plain; long long passed; } fl_now;

static long long fl_ms() { struct timespec t; syscall(263, CLOCK_MONOTONIC, &t); /* clock_gettime, without librt */ return t.tv_sec * 1000LL + t.tv_nsec / 1000000; }
static void fl_mark(void *fl, uint8_t *m) { memcpy(m, (char *)fl + 0x28, 40); memset(m + 12, 0, 2); } // what is on screen, less the "changed" bits

static void fl_track(void *fl)
{
	fl_draw(fl, fl_now.v[0], fl_now.v[1], fl_now.v[2], fl_now.v[3], fl_now.v[4], fl_now.s[0], fl_now.s[1], fl_now.s[2]);
	fl_mark(fl, fl_now.mark);
}

// The display processor writes the menu's names itself, from its own firmware, but a text from netapp ("Connecting...") goes
// over it. It tells netapp the list of services and the cursor, kept in CoreApp (see CoreApp::GetNetTopInfo).
#define PANDORA 4 // as in avr::GetServiceNameString
static int fl_service()
{
	const uint8_t *c = (const uint8_t *)FL.context();
	if (!c) return -1;
	const uint8_t *first = *(const uint8_t *const *)(c + 0x9e0), *last = *(const uint8_t *const *)(c + 0x9e4);
	unsigned n = last - first, at = c[0x9ec];
	return first && n <= 64 && at < n ? first[at] : -1;
}

static int fl_menu(void *fl) // the NET menu, with our name where Pandora is
{
	fl_top p;
	memset(&p, 0, sizeof p);
	FL.text(&p.dov);
	p.kind = 1;
	p.status = fl_now.top_status;
	p.dov.head[2] = 1; // as netapp does, with and without a text
	memcpy((char *)&p + 0x30, fl_now.icons, 8);
	fl_now.named = (fl_now.service = fl_service()) == PANDORA && !fl_now.plain;
	if (fl_now.named) {
		p.dov.type = 10;
		FL.assign(&p.dov.text, "Sendspin", 8);
	}
	int e = fl_netapp_top(fl, &p);
	fl_mark(fl, fl_now.menu);
	FL.free(&p.dov);
	return e;
}

static bool fl_menu_there(void *fl) { uint8_t m[40]; fl_mark(fl, m); return !fl_now.shown && !memcmp(m, fl_now.menu, sizeof m); }

extern "C" int fl_guard(void *fl, const fl_top *p)
{
	bool empty = !((const int *)p->dov.text)[-3]; // length of a std::string; "Connecting..." does get through
	if (empty) { fl_now.top_status = p->status; memcpy(fl_now.icons, (const char *)p + 0x30, 8); }
	if (!empty || fl != FL.inst(1)) return fl_netapp_top(fl, p);
	if (!fl_now.shown || fl_ms() >= fl_now.until) return fl_menu(fl);
	if (++fl_now.kept <= 5) fl_note("menu kept away, %d", fl_now.kept);
	*(uint16_t *)((char *)fl + 0x34) &= 0x7fff; // "build the screen anew", set just before: it would restart the scrolling title
	return 1; // netapp then sends nothing
}

// back to the menu, unless netapp has put something else there meanwhile
static void fl_release(const char *why)
{
	if (!fl_now.shown) return;
	fl_now.shown = false;
	void *fl = FL.inst(1);
	uint8_t m[40];
	fl_mark(fl, m);
	bool ours = !memcmp(m, fl_now.mark, sizeof m);
	fl_note("display given back, %s%s", why, ours ? "" : ", netapp had it already");
	if (!ours) return;
	if (!fl_menu(fl)) FL.reflect(fl, false);
}

// the cursor moved in the menu, however that was done
static bool fl_moved() { static int at = -1; const uint8_t *c = (const uint8_t *)FL.context(); int now = c ? c[0x9ec] : -1; bool m = at >= 0 && now != at; at = now; return m; }
static void fl_browse()
{
	void *fl = FL.inst(1);
	fl_note("menu on service %d, %s", fl_service(), fl_now.shown ? "track on display" : fl_menu_there(fl) ? "menu on display" : "something else on display");
	fl_now.hold = fl_ms() + 8000;
	fl_now.plain = false;
	if (fl_now.shown) fl_release("menu");
	else if (fl_menu_there(fl) && !fl_menu(fl)) FL.reflect(fl, false);
}

// With a text over the menu the display processor stops browsing and gives the buttons to netapp, which can not move that
// cursor. So: text away, and the same button once more, over the network. Our name returns when the cursor does.
static const char *const fl_buttons[] = {"UP", "DOWN", "LEFT", "RIGHT", "SELECT", "RETURN"}; // key codes 0-5
static void *fl_press(void *name)
{
	usleep(250000); // the display processor first has to see the text go
	int s = socket(AF_INET, SOCK_STREAM, 0);
	if (s < 0) return 0;
	struct timeval t = {2, 0};
	setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, &t, sizeof t);
	const uint8_t to[16] = {2, 0, 60128 >> 8, 60128 & 255, 127, 0, 0, 1}; // sockaddr_in: family in host order, port, address
	char m[48];
	memset(m, 0, sizeof m);
	int n = snprintf(m + 16, sizeof m - 16, "!1NTC%s\r\n", (const char *)name);
	memcpy(m, "ISCP", 4);
	m[7] = 16; m[11] = n; m[12] = 1;
	if (!connect(s, (const struct sockaddr *)to, sizeof to) && send(s, m, 16 + n, MSG_NOSIGNAL) == 16 + n) usleep(500000);
	else fl_note("button not passed on, errno %d", errno);
	close(s);
	return 0;
}

static bool fl_pass_on(const uint8_t *key) // true: netapp need not see it
{
	if (key[1] > 5) return false;
	if (fl_ms() < fl_now.passed + 1500 && fl_now.plain) { // still not browsing by itself; netapp would act on its own, old cursor
		fl_note("the button came back");
		return true;
	}
	void *fl = FL.inst(1);
	if (!fl_now.named || !fl_menu_there(fl)) return false;
	fl_now.plain = true;
	fl_now.passed = fl_ms();
	if (!fl_menu(fl)) FL.reflect(fl, false);
	pthread_t t;
	if (!pthread_create(&t, 0, fl_press, (void *)fl_buttons[key[1]])) pthread_detach(t);
	fl_note("name away, button %s passed on", fl_buttons[key[1]]);
	return true;
}

extern "C" void fl_key(void *self, const uint8_t *key)
{
	if (key[1] <= 65 && key[2]) { // a user's key, as CKeyTemplate::KeyEventExecution tells them
		fl_note("key %d %d %d, %s", key[0], key[1], key[2], fl_now.shown ? "track on display" : "menu on display");
		fl_now.hold = fl_ms() + 8000;
		try {
			if (!fl_now.shown && fl_pass_on(key)) return;
			fl_release("key");
		} catch (...) { fl_now.shown = false; }
	}
	fl_netapp_key(self, key);
}

static void fl_patch_one(unsigned at, unsigned second, unsigned to) // before netapp has any threads
{
	unsigned *f = (unsigned *)at;
	if (f[0] != 0xe1a0c00d || f[1] != second) return;
	void *page = (void *)(at & ~4095u);
	if (mprotect(page, 4096, PROT_READ | PROT_WRITE | PROT_EXEC)) return;
	f[0] = 0xe51ff004; // ldr pc, [pc, #-4]
	f[1] = to;
	mprotect(page, 4096, PROT_READ | PROT_EXEC);
	register unsigned a asm("r0") = at, b asm("r1") = at + 8, c asm("r2") = 0, n asm("r7") = 0xf0002; // cacheflush
	asm volatile("swi 0" : "+r"(a) : "r"(b), "r"(c), "r"(n) : "memory");
}

static void fl_patch() { fl_patch_one(FL_TOP, 0xe92dd9f0, (unsigned)fl_guard); fl_patch_one(FL_KEY, 0xe92dd8f0, (unsigned)fl_key); fl_patch_one(FL_SCROLL, 0xe92dd8f0, (unsigned)fl_scroll); }

static bool fl_parse(char *b, int *n, const char **s)
{
	char *q = strchr(b, '\n');
	if (!q || sscanf(b, "%d %d %d %d %d", n, n + 1, n + 2, n + 3, n + 4) != 5) return false;
	for (int i = 0; i < 3; i++) {
		s[i] = ++q;
		char *e = strchr(q, '\n');
		if (i < 2) { if (!e) return false; *e = 0; q = e; }
	}
	return n[0] >= 0 && n[0] <= 3 && n[1] >= 0 && n[1] < 65536 && n[2] >= 0 && n[2] < 65536 && n[3] >= 0 && n[3] < 65536;
}

static int fl_fd = -1;

static void fl_open()
{
	int s = socket(AF_UNIX, SOCK_DGRAM, 0);
	sockaddr_un a;
	memset(&a, 0, sizeof a);
	a.sun_family = AF_UNIX;
	strcpy(a.sun_path, META);
	unlink(META);
	if (s < 0 || bind(s, (sockaddr *)&a, sizeof a)) { if (s >= 0) close(s); return; }
	fcntl(s, F_SETFD, FD_CLOEXEC);
	fcntl(s, F_SETFL, O_NONBLOCK);
	fl_fd = s;
	fl_note("listening");
}

static void fl_receive()
{
	char b[1400];
	int n = -1, k;
	while ((k = recv(fl_fd, b, sizeof b - 1, MSG_DONTWAIT)) > 0) n = k; // only the newest counts
	if (n <= 0) return;
	b[n] = 0;
	int v[5];
	const char *s[3];
	if (!fl_parse(b, v, s) || !fl_find()) return;
	try { if (v[0] == 3) { fl_release("asked"); return; }
	if (fl_ms() < fl_now.hold) return; // someone is using the menu
	if (void *fl = FL.inst(1)) {
		unsigned char *o = (unsigned char *)fl;
		int on = o[8];
		{
			bool same = fl_now.shown && fl_now.v[4] == v[4];
			memcpy(fl_now.v, v, sizeof v);
			for (int i = 0; i < 3; i++) snprintf(fl_now.s[i], sizeof fl_now.s[i], "%s", s[i]);
			fl_keep = same;
			try { fl_track(fl); } catch (...) { fl_keep = false; throw; }
			fl_keep = false;
			fl_now.shown = true;
			fl_now.until = fl_ms() + 3500; // the player repeats itself every second
		}
		fl_note("track sent, result %d; netapp's display was %s, %d columns", fl_result, on ? "on" : "off", o[0x14]);
	} }
	catch (...) { say("display: Onkyo code threw an exception; display left alone from now on"); close(fl_fd); fl_fd = -1; }
}

// The main thread waits for work in one place, avr::message_loop::main_loop, with only this mutex held; it looks for work
// itself after every return. So there, and only there, wake up seven times a second, and draw when there is something.
#define MAIN_LOOP_WAIT 0x2ac9dc // return address of that call in the netapp name_menu_entry() recognises
static unsigned long fl_site = 0;

extern "C" int pthread_cond_wait(pthread_cond_t *c, pthread_mutex_t *m)
{
	static int (*real)(pthread_cond_t *, pthread_mutex_t *) = 0;
	if (!real) *(void **)&real = dlsym(RTLD_NEXT, "pthread_cond_wait");
	if (fl_fd < 0 || !fl_site || (unsigned long)__builtin_return_address(0) != fl_site) return real(c, m);
	static bool found = false;
	if (!found) { found = true; fl_note("netapp's main loop found"); }
	for (;;) {
		struct pollfd p = {fl_fd, POLLIN, 0};
		if (poll(&p, 1, 0) > 0) {
			pthread_mutex_unlock(m);
			fl_receive();
			pthread_mutex_lock(m);
			return 0; // work may have come in meanwhile: let it look
		}
		if (fl_find() && fl_moved()) {
			pthread_mutex_unlock(m);
			try { fl_browse(); } catch (...) { fl_now.shown = false; }
			pthread_mutex_lock(m);
			return 0;
		}
		if (fl_now.shown && fl_ms() >= fl_now.until) {
			pthread_mutex_unlock(m);
			try { fl_release("player is quiet"); } catch (...) { fl_now.shown = false; }
			pthread_mutex_lock(m);
			return 0;
		}
		struct timeval t;
		gettimeofday(&t, 0);
		struct timespec until = {t.tv_sec + (t.tv_usec >= 850000), (t.tv_usec + (t.tv_usec >= 850000 ? -850000 : 150000)) * 1000};
		int r = pthread_cond_timedwait(c, m, &until);
		if (r != ETIMEDOUT) return r;
	}
}
