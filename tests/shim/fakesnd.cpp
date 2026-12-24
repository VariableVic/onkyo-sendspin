// Stand-in for libavrsnd.so: same symbols, logs calls, stores what is written. FAKE=throw|busy|steal
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/time.h>
#include <unistd.h>
static void lg(const char *s) { FILE *f = fopen(getenv("FAKE_LOG"), "a"); if (f) { fprintf(f, "%s\n", s); fclose(f); } }
static double due; static unsigned rate_ = 44100;
static double now() { struct timeval t; gettimeofday(&t, 0); return t.tv_sec + t.tv_usec / 1e6; }
static void pace(int n) { // FAKE_PPM set: block like a DSP with 60 ms of buffer whose clock is that much off
	const char *e = getenv("FAKE_PPM"); if (!e) return;
	double t = now(); if (due < t) { if (due > 0) { FILE *f = fopen(getenv("FAKE_LOG"), "a"); fprintf(f, "underrun %d us\n", (int)((t - due) * 1e6)); fclose(f); } due = t; }
	due += n / 8.0 / rate_ / (1 + atof(e) / 1e6);
	const char *q = getenv("FAKE_BUF"), *z = getenv("FAKE_BURST");
	double hold = q ? atof(q) / 8 / rate_ : .06;
	static int calls; double extra = z && ++calls % 97 == 0 ? atof(z) / 1000 : 0; // the DSP side takes nothing for a while, but plays on
	if (due - t > hold || extra) usleep((unsigned)(((due - t > hold ? due - t - hold : 0) + extra) * 1e6));
}
static bool mode(const char *m) { const char *e = getenv("FAKE"); return e && !strcmp(e, m); }
static void data(const char *x, const char *b, int n) { char p[256]; snprintf(p, sizeof p, "%s.%s", getenv("FAKE_LOG"), x); FILE *f = fopen(p, "ab"); if (f) { fwrite(b, 1, n, f); fclose(f); } }
namespace avr { namespace sound {
struct pcm_format { uint16_t ch, bits; uint32_t fs; uint8_t a, b; };
static void fmt(const char *n, const pcm_format &f) { char s[99]; snprintf(s, 99, "%s fmt ch=%d bits=%d fs=%u %d %d", n, f.ch, f.bits, (unsigned)f.fs, f.a, f.b); lg(s); }
struct ringio_sink { bool op; int cnt; static ringio_sink *getInstance(); bool is_open(); bool open_wait(int, int); bool set_pcm_format(const pcm_format &); static void send_mute_control(bool, int, bool, bool); int write(const char *, int); void close(); };
struct oss_sink { bool op; static oss_sink *getInstance(); bool is_open() const; bool open(const char *, int, bool); bool set_pcm_format(const pcm_format &); static void send_mute_control(bool); int write(const char *, int); void close(); };
static ringio_sink R; static oss_sink O;
ringio_sink *ringio_sink::getInstance() { return &R; }
bool ringio_sink::is_open() { return op || mode("busy"); }
bool ringio_sink::open_wait(int a, int b) { char s[64]; snprintf(s, 64, "ring open %d %d", a, b); lg(s); return op = true; }
bool ringio_sink::set_pcm_format(const pcm_format &f) { fmt("ring", f); rate_ = f.fs; due = 0; if (mode("throw")) throw 42; return true; }
void ringio_sink::send_mute_control(bool m, int u, bool a, bool b) { char s[64]; snprintf(s, 64, "ring mute %d %d %d %d", m, u, a, b); lg(s); }
int ringio_sink::write(const char *b, int n) { data("ring", b, n); pace(n); if (mode("steal") && ++cnt == 5) { op = false; lg("stolen"); } return n; }
void ringio_sink::close() { op = false; lg("ring close"); }
oss_sink *oss_sink::getInstance() { return &O; }
bool oss_sink::is_open() const { return op; }
bool oss_sink::open(const char *p, int a, bool b) { char s[64]; snprintf(s, 64, "oss open %s %d %d", p, a, b); lg(s); return op = true; }
bool oss_sink::set_pcm_format(const pcm_format &f) { fmt("oss", f); return true; }
void oss_sink::send_mute_control(bool m) { lg(m ? "oss mute 1" : "oss mute 0"); }
int oss_sink::write(const char *b, int n) { data("oss", b, n); return n; }
void oss_sink::close() { op = false; lg("oss close"); }
} }
