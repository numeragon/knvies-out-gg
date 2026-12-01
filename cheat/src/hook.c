/*
 * hook.c - tiny arm64 inline hook engine.
 *
 * Every trampoline is carved out of a static buffer that lives in __TEXT so it
 * is executable without JIT.  A hook is 16 bytes of `ldr x16, #8; br x16`
 * followed by the replacement address, the trampoline replays the original 4
 * instructions and branches back to +16.
 */
#include "ko.h"

#define KO_MAX_HOOKS 24

/* トランポリンは書き込み可能な無名メモリに置く（__TEXT の TXM 制約を避ける） */
static uint8_t ko_hook_static[KO_MAX_HOOKS * 48];
static uint8_t *g_pool;
static size_t ko_pool_used;

static uint8_t *ko_pool(void)
{
    if (!g_pool) {
        void *m = mmap(NULL, 4096, PROT_READ | PROT_WRITE | PROT_EXEC,
                       MAP_PRIVATE | MAP_ANON, -1, 0);
        g_pool = (m && m != (void *)-1) ? (uint8_t *)m : ko_hook_static;
    }
    return g_pool;
}

extern void _sys_icache_invalidate(void *start, size_t len);

static uint32_t ko_hk_rd32(const void *p)
{
    uint32_t w;
    memcpy(&w, p, 4);
    return w;
}


/* TXM 環境では mprotect だけでは __TEXT が書けない。VM_PROT_COPY 付きの
   mach_vm_protect でプライベートコピーを強制してから書く。 */
/* TXM では書き込み可能にすると実行権限が外れる。書く間だけ RWX に上げ、
   書き終えたら RX へ戻す（戻す前に実行すると SIGKILL）。maxprot も同時に上げる。 */
static void ko_page_rw(void *addr, size_t len)
{
    uintptr_t page = (uintptr_t)addr & ~(uintptr_t)0xFFF;
    size_t size = (((uintptr_t)addr + len) - page + 0xFFF) & ~(uintptr_t)0xFFF;
    mach_vm_protect(mach_task_self_, (unsigned long long)page, (unsigned long long)size, 1,
                    KO_VM_PROT_READ | KO_VM_PROT_WRITE | KO_VM_PROT_COPY | KO_VM_PROT_EXECUTE);
    mprotect((void *)page, size, PROT_READ | PROT_WRITE | PROT_EXEC);
}

static void ko_page_rx(void *addr, size_t len)
{
    uintptr_t page = (uintptr_t)addr & ~(uintptr_t)0xFFF;
    size_t size = (((uintptr_t)addr + len) - page + 0xFFF) & ~(uintptr_t)0xFFF;
    mach_vm_protect(mach_task_self_, (unsigned long long)page, (unsigned long long)size, 1,
                    KO_VM_PROT_READ | KO_VM_PROT_EXECUTE);
    mprotect((void *)page, size, PROT_READ | PROT_EXEC);
    _sys_icache_invalidate((void *)page, size);
}

void ko_code_write_begin(void *addr)
{
    ko_page_rw(addr, 16);
}

void ko_code_write_end(void *addr)
{
    ko_page_rx(addr, 16);
}

int ko_hook_install(void *target, void *replacement, void **tramp_out)
{
    uint8_t *fn = (uint8_t *)target;
    if (!fn || ko_pool_used + 48 > sizeof(ko_hook_static))
        return 0;

    if (ko_hk_rd32(fn) == 0xD503237Fu) /* keep pacibsp inside the trampoline */
        fn += 4;

    uint8_t *tramp = ko_pool() + ko_pool_used;
    ko_pool_used += 48;

    memcpy(tramp, fn, 16);
    uint32_t ldr = 0x58000000u | ((8u / 4u) << 5) | 16u; /* ldr x16, #8 */
    uint32_t brx = 0xD61F0200u;                          /* br x16 */
    memcpy(tramp + 16, &ldr, 4);
    memcpy(tramp + 20, &brx, 4);
    uintptr_t cont = (uintptr_t)fn + 16;
    memcpy(tramp + 24, &cont, 8);

    ko_page_rw(fn, 16);
    ko_page_rw(tramp, 32);

    uint8_t patch[16];
    memcpy(patch, &ldr, 4);
    memcpy(patch + 4, &brx, 4);
    uintptr_t dest = (uintptr_t)replacement;
    memcpy(patch + 8, &dest, 8);
    memcpy(fn, patch, 16);
    ko_page_rx(fn, 16);
    ko_page_rx(tramp, 32);

    if (tramp_out)
        *tramp_out = tramp;
    return 1;
}
