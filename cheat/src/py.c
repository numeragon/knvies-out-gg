/*
 * py.c - CPython bridge.
 *
 * The game embeds CPython with a fully stripped symbol table, so the few
 * interpreter entry points we need are located at runtime by finding a
 * distinctive string literal, resolving the adrp/add pair that references it
 * and walking back to the function prologue.  Every candidate is validated
 * against its known instruction pattern.
 *
 * Interpreter access works like this: _PyEval_EvalFrameDefault is hot-patched
 * with a 16 byte absolute branch.  The hook receives the interpreter frame,
 * harvests f_globals/f_builtins from it and then runs our payload with
 * exec(source, globals, globals) every N frames.
 */
#include "ko.h"
#include "payload.h"

/* ---------- interpreter entry points (resolved at load) ---------- */
typedef void *(*fn_eval_frame)(void *, void *, int);
typedef void *(*fn_uni_from_str_size)(const char *, long);
typedef void *(*fn_build_value)(const char *, ...);
typedef void *(*fn_obj_call)(void *, void *, void *);
typedef void *(*fn_dict_get_item)(void *, void *);

static fn_eval_frame p_eval_frame;
static fn_uni_from_str_size p_uni_from_str_size;
static fn_build_value p_build_value;
static fn_obj_call p_obj_call;
static fn_dict_get_item p_dict_get_item;

static uint8_t *g_text;
static size_t g_text_len;

static int g_installed;
static int g_state;              /* 0 idle, 1 captured, 2 error */
static void *g_globals;          /* borrowed __dict__ of the running module */
static void *g_builtins;         /* borrowed builtins dict */

static __thread int t_depth;
static int g_ticks;
static unsigned g_counter;
static unsigned g_tick_hz = 30;
static long long g_last_tick_ms;

/* ---------- misc ---------- */
static long long ko_now_ms(void)
{
    struct timeval tv;
    gettimeofday(&tv, NULL);
    return (long long)tv.tv_sec * 1000 + tv.tv_usec / 1000;
}

static int ko_is_exec_mem(const uint8_t *p)
{
    return p >= g_text && p < g_text + g_text_len;
}

static const void *ko_main_image(void)
{
    uint32_t n = _dyld_image_count();
    for (uint32_t i = 0; i < n; i++) {
        const char *name = _dyld_get_image_name(i);
        if (!name)
            continue;
        size_t l = strlen(name);
        if (l >= 5 && strcmp(name + l - 5, "Game") == 0)
            return _dyld_get_image_header(i);
    }
    return NULL;
}

/* fill g_text with the __TEXT segment of the main image */
static int ko_map_text(void)
{
    const uint8_t *hdr = (const uint8_t *)ko_main_image();
    if (!hdr)
        return 0;
    if (*(const uint32_t *)hdr != 0xfeedfacf)
        return 0;

    uint32_t ncmds = *(const uint32_t *)(hdr + 16);
    const uint8_t *lc = hdr + 32;
    uintptr_t slide = 0;
    int found = 0;

    for (uint32_t i = 0; i < ncmds; i++) {
        uint32_t cmd = *(const uint32_t *)lc;
        uint32_t size = *(const uint32_t *)(lc + 4);
        if (cmd == 0x19) {
            const char *seg = (const char *)(lc + 8);
            if (strcmp(seg, "__TEXT") == 0) {
                uint64_t vmaddr = *(const uint64_t *)(lc + 24);
                uint64_t fsize = *(const uint64_t *)(lc + 48);
                /* slide: the runtime address of __TEXT minus its vmaddr */
                slide = (uintptr_t)hdr - (uintptr_t)0x100000000ULL;
                (void)vmaddr;
                g_text = (uint8_t *)((uintptr_t)0x100000000ULL + slide);
                g_text_len = (size_t)fsize;
                found = 1;
            }
        }
        lc += size;
    }
    return found;
}

static int ko_str_eq_n(const uint8_t *s, const char *n, size_t l)
{
    return memcmp(s, n, l) == 0;
}

/* find the enclosing NUL delimited string of a needle and return its start */
static const uint8_t *ko_enclosing_string(const uint8_t *hit)
{
    const uint8_t *p = hit;
    while (p > g_text && p[-1] != 0 && p[-1] >= 0x20 && p[-1] < 0x7f)
        p--;
    return p;
}

/* does the code at 'site' build the address 'target' relative to 'base'? */
static int ko_adds_to(const uint8_t *base, const uint8_t *site, const uint8_t *target)
{
    uintptr_t v = (uintptr_t)base;
    for (int k = 1; k <= 4; k++) {
        uint32_t w;
        memcpy(&w, site + 4 * k, 4);
        if ((w & 0xFFC00000u) != 0x91000000u)
            break;
        uintptr_t imm = (uintptr_t)((w >> 10) & 0xFFFu);
        if (w & (1u << 22))
            imm <<= 12;
        v += imm;
        if (v == (uintptr_t)target)
            return 1;
    }
    return 0;
}

static uint32_t ko_rd32(const uint8_t *p)
{
    uint32_t w;
    memcpy(&w, p, 4);
    return w;
}

typedef int (*ko_validate)(const uint8_t *fn);

/* walk back to an enclosing prologue that also satisfies the validator */
static uint8_t *ko_prologue(const uint8_t *site, ko_validate v)
{
    const uint8_t *p = site;
    for (int n = 0; n < 6000 && p > g_text + 0x20; n++, p -= 4) {
        uint32_t w = ko_rd32(p);
        if ((w & 0xFFC07FFFu) == 0xA9807BFDu || /* stp x29, x30, [sp, #-N]! */
            (w & 0xFFC003FFu) == 0xD10003FFu) { /* sub sp, sp, #N */
            uint8_t *cand = (uint8_t *)p;
            if (ko_rd32(p - 4) == 0xD503237Fu) /* pacibsp belongs to it */
                cand = (uint8_t *)(p - 4);
            if (!v || v(cand))
                return cand;
        }
    }
    return NULL;
}


static void *ko_resolve(const char *needle, ko_validate v)
{
    if (!g_text)
        return NULL;
    size_t l = strlen(needle);
    for (size_t off = 0; off + l < g_text_len; off += 1) {
        if (!ko_str_eq_n(g_text + off, needle, l))
            continue;
        const uint8_t *str = ko_enclosing_string(g_text + off);
        uintptr_t target = (uintptr_t)str;
        /* scan the code for adrp/add pairs that reach the string */
        for (size_t c = 0; c + 24 < g_text_len; c += 4) {
            const uint8_t *site = g_text + c;
            uint32_t w = ko_rd32(site);
            if ((w & 0x9F000000u) != 0x90000000u)
                continue;
            uint32_t immlo = (w >> 29) & 3u;
            uint32_t immhi = (w >> 5) & 0x7FFFFu;
            uint32_t imm = (immhi << 2) | immlo;
            int64_t s = (imm & (1u << 20)) ? ((int64_t)imm - (1 << 21)) : (int64_t)imm;
            uintptr_t page = ((uintptr_t)site & ~(uintptr_t)0xFFF) + (uintptr_t)(s * 4096);
            if (page != (target & ~(uintptr_t)0xFFF))
                continue;
            if (!ko_adds_to((const uint8_t *)page, site, (const uint8_t *)target))
                continue;
            uint8_t *fn = ko_prologue(site, v);
            if (fn)
                return fn;
        }
    }
    return NULL;
}

static const uint8_t *ko_skip_pac(const uint8_t *f)
{
    return ko_rd32(f) == 0xD503237Fu ? f + 4 : f;
}

static int v_eval_frame(const uint8_t *f)
{
    f = ko_skip_pac(f);
    uint32_t a = ko_rd32(f), b = ko_rd32(f + 4);
    return a == 0xA9BF7BFDu && (b & 0xFFC003FFu) == 0x910003FDu;
}
static int v_uni(const uint8_t *f)
{
    f = ko_skip_pac(f);
    uint32_t a = ko_rd32(f), b = ko_rd32(f + 8);
    return a == 0xA9BF7BFDu && (b >> 24) == 0xB7u && (b & 0x1F) == 1;
}
static int v_build_value(const uint8_t *f)
{
    f = ko_skip_pac(f);
    return ko_rd32(f) == 0xD10183FFu && ko_rd32(f + 4) == 0xA90167FAu;
}
static int v_obj_call(const uint8_t *f)
{
    f = ko_skip_pac(f);
    return ko_rd32(f) == 0xD10083FFu && ko_rd32(f + 4) == 0xA9017BFDu;
}
static int v_dict_get(const uint8_t *f)
{
    f = ko_skip_pac(f);
    return ko_rd32(f) == 0xA9BF7BFDu && ko_rd32(f + 4) == 0x910003FDu;
}

/* is *p a dict object? (tp_name == "dict") */
static int ko_is_dict(const void *obj)
{
    if (!obj || ((uintptr_t)obj & 7))
        return 0;
    const uint8_t *type = *(const uint8_t *const *)obj;
    if (!type || ((uintptr_t)type & 7))
        return 0;
    for (int off = 0x10; off < 0x40; off += 8) {
        const char *name = *(const char *const *)(type + off);
        if (!name || ((uintptr_t)name & 7) || !ko_is_exec_mem((const uint8_t *)name))
            continue;
        if (strcmp(name, "dict") == 0)
            return 1;
    }
    return 0;
}

/* ---------- python helpers ---------- */
static void *ko_uni(const char *s)
{
    return p_uni_from_str_size(s, (long)strlen(s));
}

static void *ko_dict_str(void *dict, const char *key)
{
    if (!p_dict_get_item || !ko_is_dict(dict))
        return NULL;
    void *k = ko_uni(key);
    if (!k)
        return NULL;
    return p_dict_get_item(dict, k);
}

static void *g_exec;

/* run 'src' inside the captured module globals.  The argument tuple is built
   once and reused so a steady-state tick can not allocate. */
static int ko_py_exec_once(const char *src, void **cache)
{
    if (g_state != 1 || !p_obj_call || !p_build_value)
        return 0;
    if (!g_exec)
        g_exec = ko_dict_str(g_builtins, "exec");
    if (!g_exec)
        return 0;
    if (!*cache) {
        *cache = p_build_value("(sOO)", src, g_globals, g_globals);
        if (!*cache)
            return 0;
    }
    void *r = p_obj_call(g_exec, *cache, NULL);
    return r != NULL;
}

static int ko_py_exec(const char *src)
{
    void *cache = NULL;
    return ko_py_exec_once(src, &cache);
}

void ko_py_run_boot(void)
{
    if (g_state != 1)
        return;
    static int done;
    if (done)
        return;
    done = 1;
    if (!ko_py_exec(ko_payload_boot())) {
        g_state = 2;
        ko_sh.cfg.py_state = 2;
        ko_set_log("payload exception (boot)");
    } else {
        ko_sh.cfg.py_state = 1;
    }
}

static const char ko_tick_src[] =
    "try:\n __ko_tick()\nexcept BaseException:\n pass\n";

static void ko_py_run_tick(void)
{
    static void *args;
    ko_py_exec_once(ko_tick_src, &args);
    g_ticks++;
}

/* ---------- hook ---------- */
void ko_py_on_frame(void *tstate, void *frame, int throwflag)
{
    (void)tstate;
    (void)throwflag;
    if (g_state != 1 || t_depth || !frame || ((uintptr_t)frame & 7))
        return;
    void *globals = *(void **)((uint8_t *)frame + 8);
    if (!ko_is_dict(globals))
        return;

    if (!g_globals) {
        void *builtins = *(void **)((uint8_t *)frame + 16);
        if (!ko_is_dict(builtins))
            return;
        g_globals = globals;
        g_builtins = builtins;
        ko_sh.cfg.py_state = 1;
        t_depth++;
        ko_py_run_boot();
        t_depth--;
        g_counter = 0;
        return;
    }

    if (++g_counter < 128)
        return;
    g_counter = 0;

    long long now = ko_now_ms();
    long long min_gap = 1000 / (g_tick_hz ? g_tick_hz : 30);
    if (now - g_last_tick_ms < min_gap)
        return;
    g_last_tick_ms = now;
    t_depth++;
    ko_py_run_tick();
    t_depth--;
}

/* trampoline lives in tramp.S, the return pad has to be executable so it is
   forced into __TEXT */
extern void ko_hook_entry(void);
extern void _sys_icache_invalidate(void *start, size_t len);
__attribute__((used, aligned(16), section("__TEXT,__kpad,regular,pure_instructions")))
uint8_t ko_patch_block[32];

static void *ko_install_thread(void *arg)
{
    (void)arg;
    struct timespec ts = { 2, 0 };
    nanosleep(&ts, NULL);
    ko_py_install_hook();
    return NULL;
}

/* メインスレッドを数秒止めるため、フック導入は別スレッドで行う */
void ko_py_install_hook_async(void)
{
    pthread_t th;
    if (pthread_create(&th, NULL, ko_install_thread, NULL) == 0)
        pthread_detach(th);
}

void ko_py_install_hook(void)
{
    if (g_installed)
        return;
    g_installed = 1;

    if (!ko_map_text()) {
        ko_sh.cfg.py_state = 2;
        ko_set_log("main image not found");
        return;
    }
    p_eval_frame = (fn_eval_frame)ko_resolve("_PyEval_EvalFrameDefault", v_eval_frame);
    p_uni_from_str_size = (fn_uni_from_str_size)ko_resolve(
        "Negative size passed to PyUnicode_FromStringAndSize", v_uni);
    p_build_value = (fn_build_value)ko_resolve(
        "bad format char passed to Py_BuildValue", v_build_value);
    p_obj_call = (fn_obj_call)ko_resolve("NULL result without error in PyObject_Call", v_obj_call);
    p_dict_get_item = (fn_dict_get_item)ko_resolve(
        "Exception ignored in PyDict_GetItem(); consider using", v_dict_get);

    if (!p_eval_frame || !p_uni_from_str_size || !p_build_value || !p_obj_call || !p_dict_get_item) {
        ko_sh.cfg.py_state = 2;
        ko_set_log("cpython api not resolved (ef=%p uni=%p bv=%p call=%p dg=%p)",
                   p_eval_frame, p_uni_from_str_size, p_build_value, p_obj_call, p_dict_get_item);
        return;
    }

    uint8_t *fn = (uint8_t *)p_eval_frame;
    if (ko_rd32(fn) == 0xD503237Fu) /* keep pacibsp in the prologue */
        fn += 4;

    /* build the return pad: original prologue, then jump to fn+16 */
    memcpy(ko_patch_block, fn, 16);
    uint32_t ldr = 0x58000000u | ((8u / 4u) << 5) | 16u; /* ldr x16, #8 */
    uint32_t brx = 0xD61F0200u;                          /* br x16 */
    memcpy(ko_patch_block + 16, &ldr, 4);
    memcpy(ko_patch_block + 20, &brx, 4);
    uintptr_t cont = (uintptr_t)fn + 16;
    memcpy(ko_patch_block + 24, &cont, 8);

    {
        uintptr_t page = (uintptr_t)fn & ~(uintptr_t)0xFFF;
        mach_vm_protect(mach_task_self_, (unsigned long long)page, 0x2000, 0,
                        KO_VM_PROT_READ | KO_VM_PROT_WRITE | KO_VM_PROT_COPY | KO_VM_PROT_EXECUTE);
        mprotect((void *)page, 0x2000, PROT_READ | PROT_WRITE | PROT_EXEC);
        page = (uintptr_t)ko_patch_block & ~(uintptr_t)0xFFF;
        mach_vm_protect(mach_task_self_, (unsigned long long)page, 0x2000, 0,
                        KO_VM_PROT_READ | KO_VM_PROT_WRITE | KO_VM_PROT_COPY | KO_VM_PROT_EXECUTE);
        mprotect((void *)page, 0x2000, PROT_READ | PROT_WRITE | PROT_EXEC);
    }

    uint8_t patch[16];
    memcpy(patch, &ldr, 4);
    memcpy(patch + 4, &brx, 4);
    uintptr_t dest = (uintptr_t)ko_hook_entry;
    memcpy(patch + 8, &dest, 8);
    memcpy(fn, patch, 16);
    _sys_icache_invalidate((void *)((uintptr_t)fn & ~(uintptr_t)0xFFF), 0x2000);
    ko_cloak_note_patch(fn, ko_patch_block, 16);

    g_state = 1;
    ko_set_log("cpython hook installed");
}

int ko_py_status(void)
{
    return g_state;
}

int ko_py_ticks_count(void)
{
    return g_ticks;
}
