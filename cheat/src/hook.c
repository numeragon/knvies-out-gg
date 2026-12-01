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
static int g_pool_mmap;
static size_t ko_pool_used;

static uint8_t *ko_pool(void)
{
    if (!g_pool) {
        void *m = mmap(NULL, 4096, PROT_READ | PROT_WRITE | PROT_EXEC,
                       MAP_PRIVATE | MAP_ANON, -1, 0);
        g_pool = (m && m != (void *)-1) ? (uint8_t *)m : ko_hook_static;
        g_pool_mmap = (g_pool != ko_hook_static);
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
/* TXM では W と X を同時に持てないため、書き換え中のページから命令を
   フェッチすると SIGKILL になる。ページのプライベートコピーを作って
   書き換え、r-x にしてから mach_vm_remap で差し替える（実行中のページの
   保護を変えないので、戻り先のフェッチも壊れない）。 */
int ko_write_code_raw(void *addr, const void *data, size_t len)
{
    if (!addr || !data || len == 0 || len > 0x1000)
        return 0;

    uintptr_t page = (uintptr_t)addr & ~(uintptr_t)0xFFF;
    size_t off = (uintptr_t)addr - page;

    void *copy = mmap(NULL, 0x4000, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANON, -1, 0);
    if (!copy || copy == (void *)-1)
        return 0;

    memcpy(copy, (const void *)page, 0x1000);
    memcpy((uint8_t *)copy + off, data, len);
    mprotect(copy, 0x1000, PROT_READ | PROT_EXEC);
    _sys_icache_invalidate(copy, 0x1000);

    unsigned long long target = (unsigned long long)page;
    unsigned int cur = 0, max = 0;
    int kr = mach_vm_remap(mach_task_self_, &target, 0x1000, 0, 0x4000 /*OVERWRITE*/,
                           mach_task_self_, (unsigned long long)copy, 0, &cur, &max, 0);
    if (kr != 0) {
        /* remap できなければ従来どおり保護変更で書く */
        mach_vm_protect(mach_task_self_, (unsigned long long)page, 0x1000, 1,
                        KO_VM_PROT_READ | KO_VM_PROT_WRITE | KO_VM_PROT_COPY | KO_VM_PROT_EXECUTE);
        memcpy(addr, data, len);
        _sys_icache_invalidate(addr, len);
        return 1;
    }
    return 1;
}

void ko_code_write_begin(void *addr) { (void)addr; }
void ko_code_write_end(void *addr) { (void)addr; }

int ko_hook_install(void *target, void *replacement, void **tramp_out)
{
    uint8_t *fn = (uint8_t *)target;
    if (!fn || ko_pool_used + 48 > sizeof(ko_hook_static))
        return 0;

    if (ko_hk_rd32(fn) == 0xD503237Fu) /* keep pacibsp inside the trampoline */
        fn += 4;

    uint8_t *tramp = ko_pool() + ko_pool_used;
    ko_pool_used += 48;

    uint8_t tb[48];
    memcpy(tb, fn, 16);
    uint32_t ldr = 0x58000000u | ((8u / 4u) << 5) | 16u; /* ldr x16, #8 */
    uint32_t brx = 0xD61F0200u;                          /* br x16 */
    memcpy(tb + 16, &ldr, 4);
    memcpy(tb + 20, &brx, 4);
    uintptr_t cont = (uintptr_t)fn + 16;
    memcpy(tb + 24, &cont, 8);
    if (g_pool_mmap)
        memcpy(tramp, tb, 48);
    else if (!ko_write_code_raw(tramp, tb, 48))
        return 0;

    uint8_t patch[16];
    memcpy(patch, &ldr, 4);
    memcpy(patch + 4, &brx, 4);
    uintptr_t dest = (uintptr_t)replacement;
    memcpy(patch + 8, &dest, 8);

    /* tramp は無名 RWX 領域なので保護変更は不要。本体だけ差し替える */
    if (!ko_write_code_raw(fn, patch, 16))
        return 0;

    if (tramp_out)
        *tramp_out = tramp;
    return 1;
}
