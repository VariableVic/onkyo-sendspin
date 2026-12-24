// Stand-in for netapp: dlopens the sound library like netapp's plugins do, starts a child, then idles.
#include <dlfcn.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
int main(int c, char **v)
{
	printf("LD_PRELOAD in main: %s\n", getenv("LD_PRELOAD") ? "SET" : "gone"); fflush(stdout);
	void *h = dlopen(v[1], RTLD_LAZY);
	if (!h) { printf("dlopen: %s\n", dlerror()); fflush(stdout); }
	for (int i = 2; i < c; i++) { printf("%s %s\n", v[i], h && dlsym(h, v[i]) ? "found" : "MISSING"); fflush(stdout); }
	if (c > 2) _exit(h ? 0 : 1);
	for (;;) sleep(1);
}
__asm__(".globl _start\n_start:\n mov fp,#0\n mov lr,#0\n ldr r1,[sp],#4\n mov r2,sp\n str r2,[sp,#-4]!\n str r0,[sp,#-4]!\n"
        " mov ip,#0\n str ip,[sp,#-4]!\n mov r3,#0\n ldr r0,=main\n bl __uClibc_main\n b .\n .ltorg\n");
