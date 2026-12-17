/* Link-time stand-in for glibc's libc.so.6. It lists the functions
 * ftldroid_saves imports, so the plugin gets a DT_NEEDED on libc.so.6 and
 * undefined references that Box64 resolves against its wrapped libc at load
 * time. None of this code ever runs. */
#define F(name) void name(void) {}
F(getenv) F(fopen) F(fclose) F(fread) F(fwrite) F(fseek) F(ftell) F(fflush)
F(mmap) F(munmap) F(mprotect) F(malloc) F(free) F(memcpy) F(memmove) F(memset)
F(memcmp) F(strlen) F(strcmp) F(strrchr) F(snprintf) F(vsnprintf) F(time)
F(localtime_r) F(strftime) F(mkdir) F(rename) F(remove) F(write)
