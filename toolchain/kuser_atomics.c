/* Thread-safe __sync_* and __atomic_* 1/2/4/8-byte helpers for ARMv5 Linux (no ldrex/strex).
 * 1/2/4 bytes: the kernel's __kuser_cmpxchg at 0xffff0fc0 (Linux >= 2.6.12), restartable on one core.
 * 8 bytes: the kernel helper needs 3.1, the Onkyo has 2.6.33, so a small lock guards every access.
 * (Fine between threads; not for memory shared with another process or used in signal handlers.) */
#include <sched.h>
#include <stdint.h>
#define N(x) __asm__(x)
typedef int (*kcas_t)(int, int, volatile int *);
#define KCAS(o, n, p) (((kcas_t)0xffff0fc0)((int)(o), (int)(n), (volatile int *)(p)) == 0)
#define KDMB() (((void (*)(void))0xffff0fa0)())

static int cas4(volatile uint32_t *p, uint32_t *exp, uint32_t des)
{
	for (;;) {
		uint32_t cur = *p;
		if (cur != *exp) { KDMB(); *exp = cur; return 0; }
		if (KCAS(cur, des, p)) return 1;
	}
}
#define SMALL(T, S)                                                                         \
static int cas##S(volatile T *p, T *exp, T des)                                             \
{                                                                                           \
	volatile uint32_t *w = (volatile uint32_t *)((uintptr_t)p & ~3u);                       \
	unsigned sh = ((uintptr_t)p & 3) * 8; uint32_t m = (uint32_t)(T)~0 << sh;               \
	for (;;) {                                                                              \
		uint32_t cur = *w; T v = (T)(cur >> sh);                                            \
		if (v != *exp) { KDMB(); *exp = v; return 0; }                                      \
		if (KCAS(cur, (cur & ~m) | ((uint32_t)des << sh), w)) return 1;                     \
	}                                                                                       \
}
SMALL(uint8_t, 1)
SMALL(uint16_t, 2)

static volatile uint32_t lk;
static void lock(void) { uint32_t e = 0; while (!cas4(&lk, &e, 1)) { e = 0; sched_yield(); } KDMB(); }
static void unlock(void) { KDMB(); lk = 0; }
static uint64_t load8(volatile uint64_t *p) { lock(); uint64_t v = *p; unlock(); return v; }
static int cas8(volatile uint64_t *p, uint64_t *exp, uint64_t des)
{
	lock(); uint64_t v = *p; int ok = v == *exp; if (ok) *p = des; unlock();
	if (!ok) *exp = v;
	return ok;
}
#define load1(p) (*(p))
#define load2(p) (*(p))
#define load4(p) (*(p))

#define RMW(T, S, nm, sy, expr)                                                             \
T at_##nm##S(volatile void *q, T v, int mo) N("__atomic_" #nm "_" #S);                      \
T at_##nm##S(volatile void *q, T v, int mo)                                                 \
{ volatile T *p = q; T o = load##S(p); (void)mo; while (!cas##S(p, &o, (T)(expr))) {} return o; } \
T sy_##nm##S(volatile void *q, T v) N("__sync_" sy "_" #S);                                 \
T sy_##nm##S(volatile void *q, T v) { return at_##nm##S(q, v, 5); }
#define ALL(T, S)                                                                           \
RMW(T, S, fetch_add, "fetch_and_add", o + v) RMW(T, S, fetch_sub, "fetch_and_sub", o - v)   \
RMW(T, S, fetch_and, "fetch_and_and", o & v) RMW(T, S, fetch_or, "fetch_and_or", o | v)     \
RMW(T, S, fetch_xor, "fetch_and_xor", o ^ v) RMW(T, S, exchange, "lock_test_and_set", v)    \
T at_load##S(const volatile void *q, int mo) N("__atomic_load_" #S);                        \
T at_load##S(const volatile void *q, int mo) { (void)mo; T v = load##S((volatile T *)q); KDMB(); return v; } \
void at_store##S(volatile void *q, T v, int mo) N("__atomic_store_" #S);                    \
void at_store##S(volatile void *q, T v, int mo) { at_exchange##S(q, v, mo); }               \
int at_cas##S(volatile void *q, void *e, T d, int a, int b) N("__atomic_compare_exchange_" #S); \
int at_cas##S(volatile void *q, void *e, T d, int a, int b) { (void)a; (void)b; return cas##S(q, e, d); } \
T sy_vcas##S(volatile void *q, T e, T d) N("__sync_val_compare_and_swap_" #S);              \
T sy_vcas##S(volatile void *q, T e, T d) { cas##S(q, &e, d); return e; }                    \
int sy_bcas##S(volatile void *q, T e, T d) N("__sync_bool_compare_and_swap_" #S);           \
int sy_bcas##S(volatile void *q, T e, T d) { return cas##S(q, &e, d); }
ALL(uint8_t, 1)
ALL(uint16_t, 2)
ALL(uint32_t, 4)
ALL(uint64_t, 8)
void sy_sync(void) N("__sync_synchronize");
void sy_sync(void) { KDMB(); }
