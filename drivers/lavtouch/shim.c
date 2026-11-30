// clang-cl links the MSVC-built WdfDriverEntry.lib, which calls these as real functions
// (MSVC treats them as intrinsics). Provide out-of-line versions under the exact symbol names
// (asm labels, because the plain names are compiler builtins).
long LavIce(long volatile *Dest, long Exchange, long Comparand) __asm__("_InterlockedCompareExchange");
long LavIdec(long volatile *Addend) __asm__("_InterlockedDecrement");
long LavIxchg(long volatile *Target, long Value) __asm__("_InterlockedExchange");

long LavIce(long volatile *Dest, long Exchange, long Comparand)
{
    long Old = Comparand;
    __atomic_compare_exchange_n(Dest, &Old, Exchange, 0, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST);
    return Old;
}

long LavIdec(long volatile *Addend)
{
    return __atomic_sub_fetch(Addend, 1, __ATOMIC_SEQ_CST);
}

long LavIxchg(long volatile *Target, long Value)
{
    return __atomic_exchange_n(Target, Value, __ATOMIC_SEQ_CST);
}

// vhfkm.lib (WDK 10.0.28000) is built with the new ARM64 GS "push/pop cookie" helpers, called
// right after the prologue / before the epilogue. 0.2.1: they are NOT frame-neutral - the real ones
// (ntoskrnl 19041 __security_push_cookie / __security_pop_cookie) allocate / release a 16-byte
// slot: "sub sp, sp, #0x10 ... str x17, [sp, #8]" and "add sp, sp, #0x10". The empty C versions
// used before would have left the callers' x29-relative locals 16 bytes below sp. Same stack
// effect here, without the compare (x16 / x17 are the scratch registers the real ones use).
__asm__(
"        .text\n"
"        .globl  __security_push_cookie\n"
"        .p2align 2\n"
"__security_push_cookie:\n"
"        sub     sp, sp, #0x10\n"
"        mov     x17, sp\n"
"        str     x17, [sp, #8]\n"
"        ret\n"
"        .globl  __security_pop_cookie\n"
"        .p2align 2\n"
"__security_pop_cookie:\n"
"        add     sp, sp, #0x10\n"
"        ret\n"
);

// MSVC-built WdfDriverEntry.lib / vhfkm.lib also call the classic /GS helpers. Linking
// bufferoverflowfastfailk.lib for them pulls in its _load_config_used (a Load Config directory),
// so provide them here instead: a fixed cookie, init does nothing, check never fails.
// (The real reason 0.1.x never loaded - CM_PROB_DRIVER_FAILED_LOAD 0xC0000018 - was the lld-link
// default /TSAWARE: MiObtainSectionForDriver treats DllCharacteristics 0x8000 on a NATIVE image
// as "session-space driver" and refuses a normal load. See build_wdm.sh.)
unsigned long long LavGsCookie __asm__("__security_cookie") = 0x00002B992DDFA232ull;
void LavGsInit(void) __asm__("__security_init_cookie");
void LavGsCheck(unsigned long long Cookie) __asm__("__security_check_cookie");
void LavGsInit(void) { }
void LavGsCheck(unsigned long long Cookie) { (void) Cookie; }
