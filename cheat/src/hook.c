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

__attribute__((used, aligned(16), section("__TEXT,__khook,regular,pure_instructions")))
static uint8_t ko_hook_pool[KO_MAX_HOOKS * 48];

static size_t ko_pool_used;

extern void _sys_icache_invalidate(void *start, size_t len);

static uint32_t ko_hk_rd32(const void *p)
{
    uint32_t w;
    memcpy(&w, p, 4);
    return w;
}

int ko_hook_install(void *target, void *replacement, void **tramp_out)
{
    uint8_t *fn = (uint8_t *)target;
    if (!fn || ko_pool_used + 48 > sizeof(ko_hook_pool))
        return 0;

    if (ko_hk_rd32(fn) == 0xD503237Fu) /* keep pacibsp inside the trampoline */
        fn += 4;

    uint8_t *tramp = ko_hook_pool + ko_pool_used;
    ko_pool_used += 48;

    memcpy(tramp, fn, 16);
    uint32_t ldr = 0x58000000u | ((8u / 4u) << 5) | 16u; /* ldr x16, #8 */
    uint32_t brx = 0xD61F0200u;                          /* br x16 */
    memcpy(tramp + 16, &ldr, 4);
    memcpy(tramp + 20, &brx, 4);
    uintptr_t cont = (uintptr_t)fn + 16;
    memcpy(tramp + 24, &cont, 8);

    if (mprotect((void *)((uintptr_t)fn & ~(uintptr_t)0xFFF), 0x1000,
                 PROT_READ | PROT_WRITE | PROT_EXEC) != 0)
        return 0;
    mprotect((void *)((uintptr_t)tramp & ~(uintptr_t)0xFFF), 0x1000,
             PROT_READ | PROT_WRITE | PROT_EXEC);

    uint8_t patch[16];
    memcpy(patch, &ldr, 4);
    memcpy(patch + 4, &brx, 4);
    uintptr_t dest = (uintptr_t)replacement;
    memcpy(patch + 8, &dest, 8);
    memcpy(fn, patch, 16);
    _sys_icache_invalidate((void *)((uintptr_t)fn & ~(uintptr_t)0xFFF), 0x1000);

    if (tramp_out)
        *tramp_out = tramp;
    return 1;
}
