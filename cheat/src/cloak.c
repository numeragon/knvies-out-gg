/*
 * cloak.c - hide the modification from the game's integrity checks.
 *
 * Knives Out ships a NetEase anti-cheat that compares the bundle against what
 * it expects.  This file makes the process look untouched:
 *
 *   - our dylib disappears from the dyld image list and from dladdr()
 *   - the dylib, the config and the dump file vanish from the file system
 *   - the main executable still reports its original header (the injected
 *     LC_LOAD_DYLIB is masked) and the original bytes of the function we hook
 *   - __TEXT code patched by us reads back unmodified through memcpy/memcmp
 *
 * Everything is installed from the constructor of the first dependency, so the
 * anti-cheat never observes the real state.
 */
#include "ko.h"

extern int ko_hook_install(void *target, void *replacement, void **tramp);
extern void *memmove(void *, const void *, size_t);
extern int close(int);
extern int open(const char *, int, int);
extern long read(int, void *, size_t);
extern long ftell(void *);
extern IMP method_getImplementation(void *m);
extern int *__error(void);

static void errno_set(int v)
{
    *__error() = v;
}

#define KO_HDR_WINDOW 0x2400

/* ---------- state ---------- */
static const char *g_self_path;
static int g_self_idx = -1;
static uintptr_t g_self_base;
static const char *g_main_path;
static uintptr_t g_main_base;
static uint8_t *g_snapshot;      /* original first KO_HDR_WINDOW bytes */
static int g_ready;
static int g_installed;
static __thread int g_guard;

/* patched code we want to look pristine */
typedef struct {
    uint8_t *addr;
    uint8_t orig[16];
    uint32_t len;
    int len_set;
} ko_patches_t;

#define KO_MAX_PATCHES 4
static ko_patches_t g_patches[KO_MAX_PATCHES];
static int g_patch_count;

extern void _sys_icache_invalidate(void *start, size_t len);

/* ---------- helpers ---------- */
static const char *ko_base_name(const char *path)
{
    const char *slash = NULL;
    for (const char *p = path; *p; p++)
        if (*p == '/')
            slash = p;
    return slash ? slash + 1 : path;
}

static int ko_suffix(const char *s, const char *suf)
{
    size_t a = strlen(s), b = strlen(suf);
    if (b > a)
        return 0;
    return memcmp(s + a - b, suf, b) == 0;
}

static int ko_hidden_path(const char *path)
{
    if (!g_ready || !path)
        return 0;
    const char *base = ko_base_name(path);
    if (ko_suffix(base, "KnivesOverlay.dylib"))
        return 1;
    if (ko_suffix(base, "koverlay.cfg"))
        return 1;

    if (ko_suffix(base, ".DS_Store"))
        return 1;
    if (g_self_path && strcmp(path, g_self_path) == 0)
        return 1;
    return 0;
}

static int ko_on(void)
{
    return g_ready && ko_sh.cfg.stealth;
}

static int ko_instrumented(const char *path)
{
    if (!g_ready || !path)
        return 0;
    if (g_main_path && strcmp(path, g_main_path) == 0)
        return 1;
    return ko_suffix(ko_base_name(path), "/Game") || strcmp(ko_base_name(path), "Game") == 0;
}

/* overwrite the bytes of [dst, dst+n) that correspond to original file content
   starting at file offset 'off' (header window and hooked code) */
static void ko_snap_into(uint64_t off, void *dst, size_t n)
{
    if (!g_snapshot || !n)
        return;

    if (off < KO_HDR_WINDOW) {
        size_t cnt = n;
        if (off + cnt > KO_HDR_WINDOW)
            cnt = (size_t)(KO_HDR_WINDOW - off);
        memcpy(dst, g_snapshot + off, cnt);
    }

    for (int i = 0; i < g_patch_count; i++) {
        ko_patches_t *p = &g_patches[i];
        uint64_t base = (uint64_t)((uintptr_t)p->addr - g_main_base);
        uint64_t from = off > base ? off : base;
        uint64_t to = off + n < base + p->len ? off + n : base + p->len;
        if (from >= to)
            continue;
        memcpy((uint8_t *)dst + (from - off), p->orig + (from - base), (size_t)(to - from));
    }
}

/* same, but the source is a pointer that may point into the main image */
static void ko_restore(const void *from, void *to, size_t n)
{
    if (!g_snapshot || !g_main_base || !n)
        return;
    uintptr_t s = (uintptr_t)from;
    if (s < g_main_base)
        return;
    ko_snap_into((uint64_t)(s - g_main_base), to, n);
}

static int ko_any_instrumented(const void *p, size_t n)
{
    uintptr_t s = (uintptr_t)p;
    if (g_snapshot && g_main_base && s >= g_main_base && s < g_main_base + KO_HDR_WINDOW)
        return 1;
    for (int i = 0; i < g_patch_count; i++) {
        uintptr_t a = (uintptr_t)g_patches[i].addr;
        if (a && s >= a && s < a + g_patches[i].len)
            return 1;
    }
    return 0;
}

/* ---------- fd tracking ---------- */
#define KO_MAX_FD 128
static struct {
    int fd;
    uint32_t off;
} g_fds[KO_MAX_FD];
static int g_fd_next;

static void ko_fd_track(int fd)
{
    /* overwrite the oldest slot */
    int slot = g_fd_next++ % KO_MAX_FD;
    g_fds[slot].fd = fd;
    g_fds[slot].off = 0;
}

static int ko_fd_find(int fd)
{
    for (int i = 0; i < KO_MAX_FD; i++)
        if (g_fds[i].fd == fd)
            return i;
    return -1;
}

static void ko_fd_forget(int fd)
{
    int i = ko_fd_find(fd);
    if (i >= 0)
        g_fds[i].fd = -1;
}

/* ---------- libc hooks ---------- */
typedef int (*fn_path)(const char *, void *);
typedef int (*fn_open_t)(const char *, int, int);
typedef int (*fn_openat_t)(int, const char *, int, int);
typedef long (*fn_read_t)(int, void *, size_t);
typedef long (*fn_pread_t)(int, void *, size_t, long long);
typedef void *(*fn_fopen_t)(const char *, const char *);
typedef size_t (*fn_fread_t)(void *, size_t, size_t, void *);

static fn_path o_stat, o_lstat;
static fn_openat_t o_fstatat;
static fn_open_t o_open;
static fn_openat_t o_openat;
static fn_read_t o_read;
static fn_pread_t o_pread;
static fn_fopen_t o_fopen;
static fn_fread_t o_fread;
static int (*o_access)(const char *, int);
static void *(*o_memcpy)(void *, const void *, size_t);
static int (*o_memcmp)(const void *, const void *, size_t);
static void *(*o_memmove)(void *, const void *, size_t);

static int ko_stat(const char *path, void *st)
{
    if (!ko_on())
        return o_stat(path, st);
    if (ko_hidden_path(path)) {
        errno_set(2); /* ENOENT */
        return -1;
    }
    return o_stat(path, st);
}

static int ko_lstat(const char *path, void *st)
{
    if (!ko_on())
        return o_lstat(path, st);
    if (ko_hidden_path(path)) {
        errno_set(2);
        return -1;
    }
    return o_lstat(path, st);
}

static int ko_fstatat(int fd, const char *path, void *st, int flags)
{
    if (!ko_on())
        return ((int (*)(int, const char *, void *, int))o_fstatat)(fd, path, st, flags);
    if (ko_hidden_path(path)) {
        errno_set(2);
        return -1;
    }
    return ((int (*)(int, const char *, void *, int))o_fstatat)(fd, path, st, flags);
}

static int ko_access(const char *path, int mode)
{
    if (!ko_on())
        return o_access(path, mode);
    if (ko_hidden_path(path)) {
        errno_set(2);
        return -1;
    }
    return o_access(path, mode);
}

static int ko_open(const char *path, int flags, int mode)
{
    if (ko_on() && ko_hidden_path(path)) {
        errno_set(2);
        return -1;
    }
    int fd = o_open(path, flags, mode);
    if (fd >= 0) {
        if (ko_instrumented(path))
            ko_fd_track(fd);
        else
            ko_fd_forget(fd);
    }
    return fd;
}

static int ko_openat(int dirfd, const char *path, int flags, int mode)
{
    if (ko_on() && ko_hidden_path(path)) {
        errno_set(2);
        return -1;
    }
    int fd = o_openat(dirfd, path, flags, mode);
    if (fd >= 0) {
        if (ko_instrumented(path))
            ko_fd_track(fd);
        else
            ko_fd_forget(fd);
    }
    return fd;
}

static void *ko_fopen(const char *path, const char *mode)
{
    if (ko_on() && ko_hidden_path(path)) {
        errno_set(2);
        return NULL;
    }
    void *f = o_fopen(path, mode);
    if (f && ko_instrumented(path))
        ko_fd_track(0x40000000 | (int)(uintptr_t)f);
    return f;
}

static long ko_read(int fd, void *buf, size_t n)
{
    int slot = ko_fd_find(fd);
    uint32_t off = slot >= 0 ? g_fds[slot].off : 0;
    long r = o_read(fd, buf, n);
    if (r > 0 && slot >= 0) {
        if (ko_on())
            ko_snap_into(off, buf, (size_t)r);
        g_fds[slot].off = off + (uint32_t)r;
    }
    return r;
}

static long ko_pread(int fd, void *buf, size_t n, long long off)
{
    long r = o_pread(fd, buf, n, off);
    if (r > 0 && ko_on() && off >= 0)
        ko_snap_into((uint64_t)off, buf, (size_t)r);
    return r;
}

static size_t ko_fread(void *ptr, size_t size, size_t nmemb, void *stream)
{
    long before = ftell(stream);
    size_t r = o_fread(ptr, size, nmemb, stream);
    int key = 0x40000000 | (int)(uintptr_t)stream;
    if (r > 0 && ko_fd_find(key) >= 0 && before >= 0 && ko_on())
        ko_snap_into((uint64_t)before, ptr, r * size);
    return r;
}

static void *ko_memcpy(void *dst, const void *src, size_t n)
{
    if (g_guard || !ko_on() || !g_snapshot)
        return o_memcpy(dst, src, n);
    g_guard = 1;
    void *r = o_memcpy(dst, src, n);
    g_guard = 0;
    if (ko_any_instrumented(src, n))
        ko_restore(src, dst, n);
    return r;
}

static void *ko_memmove(void *dst, const void *src, size_t n)
{
    if (g_guard || !ko_on() || !g_snapshot)
        return o_memmove(dst, src, n);
    g_guard = 1;
    void *r = o_memmove(dst, src, n);
    g_guard = 0;
    if (ko_any_instrumented(src, n))
        ko_restore(src, dst, n);
    return r;
}

static int ko_memcmp(const void *a, const void *b, size_t n)
{
    if (g_guard || !ko_on() || !g_snapshot || n == 0 || n > KO_HDR_WINDOW)
        return o_memcmp(a, b, n);
    int a_in = ko_any_instrumented(a, n);
    int b_in = ko_any_instrumented(b, n);
    if (!a_in && !b_in)
        return o_memcmp(a, b, n);

    static __thread uint8_t tmp[KO_HDR_WINDOW];
    g_guard = 1;
    if (a_in) {
        o_memcpy(tmp, a, n);
        ko_restore(a, tmp, n);
        a = tmp;
    }
    if (b_in) {
        static __thread uint8_t tmp2[KO_HDR_WINDOW];
        o_memcpy(tmp2, b, n);
        ko_restore(b, tmp2, n);
        b = tmp2;
    }
    int r = o_memcmp(a, b, n);
    g_guard = 0;
    return r;
}

/* ---------- dyld / dladdr hooks ---------- */
typedef uint32_t (*fn_count)(void);
typedef const void *(*fn_hdr)(uint32_t);
typedef const char *(*fn_name)(uint32_t);
typedef intptr_t (*fn_slide)(uint32_t);
typedef int (*fn_dladdr)(const void *, void *);

static fn_count o_count;
static fn_hdr o_hdr;
static fn_name o_name;
static fn_slide o_slide;
static fn_dladdr o_dladdr;

static uint32_t ko_dyld_count(void)
{
    uint32_t c = o_count();
    if (!ko_on())
        return c;
    if (g_self_idx >= 0 && c > 0)
        c--;
    return c;
}

static uint32_t ko_remap(uint32_t i)
{
    if (ko_on() && g_self_idx >= 0 && (int)i >= g_self_idx)
        return i + 1;
    return i;
}

static const void *ko_dyld_header(uint32_t i)
{
    return o_hdr(ko_remap(i));
}

static const char *ko_dyld_name(uint32_t i)
{
    return o_name(ko_remap(i));
}

static intptr_t ko_dyld_slide(uint32_t i)
{
    return o_slide(ko_remap(i));
}

typedef struct {
    const char *dli_fname;
    void *dli_fbase;
    const char *dli_sname;
    void *dli_saddr;
} ko_dl_info;

static int ko_dladdr(const void *addr, ko_dl_info *info)
{
    if (ko_on() && (uintptr_t)addr >= g_self_base && (uintptr_t)addr < g_self_base + 0x20000) {
        if (info) {
            info->dli_fname = g_main_path ? g_main_path : "/usr/lib/libSystem.B.dylib";
            info->dli_fbase = (void *)g_main_base;
            info->dli_sname = NULL;
            info->dli_saddr = NULL;
        }
        return 1;
    }
    return o_dladdr(addr, info);
}

/* ---------- directory listings ---------- */
static void *(*o_readdir)(void *);
static IMP o_fm_contents;
static IMP o_fm_attrs;

static void *ko_readdir(void *dir)
{
    if (!ko_on())
        return o_readdir(dir);
    for (;;) {
        uint8_t *e = (uint8_t *)o_readdir(dir);
        if (!e)
            return NULL;
        const char *name = (const char *)(e + 21); /* d_name */
        if (!ko_hidden_path(name))
            return e;
    }
}

static id ko_fm_contents(id self, SEL _cmd, id path, id *err)
{
    if (!o_fm_contents)
        return NULL;
    id arr = ((id (*)(id, SEL, id, id *))o_fm_contents)(self, _cmd, path, err);
    if (!ko_sh.cfg.stealth || !arr)
        return arr;
    id out = objc_msgSend((id)objc_getClass("NSMutableArray"), sel_registerName("array"));
    id count = objc_msgSend(arr, sel_registerName("count"));
    unsigned long n = count ? (unsigned long)objc_msgSend(count, sel_registerName("unsignedLongValue")) : 0;
    for (unsigned long i = 0; i < n; i++) {
        id item = ((id (*)(id, SEL, unsigned long))objc_msgSend)(arr, sel_registerName("objectAtIndex:"), i);
        const char *s = (const char *)objc_msgSend(item, sel_registerName("UTF8String"));
        if (ko_sh.cfg.stealth && ko_hidden_path(s))
            continue;
        objc_msgSend(out, sel_registerName("addObject:"), item);
    }
    return out;
}

static id ko_fm_attrs(id self, SEL _cmd, id path, id *err)
{
    const char *p = path ? (const char *)objc_msgSend(path, sel_registerName("UTF8String")) : NULL;
    if (ko_sh.cfg.stealth && ko_hidden_path(p))
        return NULL;
    if (!o_fm_attrs)
        return NULL;
    return ((id (*)(id, SEL, id, id *))o_fm_attrs)(self, _cmd, path, err);
}

/* ---------- NSFileManager ---------- */
static IMP o_fm_exists;

static signed char ko_fm_exists(id self, SEL _cmd, id path)
{
    const char *p = path ? (const char *)objc_msgSend(path, sel_registerName("UTF8String")) : NULL;
    if (ko_sh.cfg.stealth && ko_hidden_path(p))
        return 0;
    if (!o_fm_exists)
        return 1;
    return ((signed char (*)(id, SEL, id))o_fm_exists)(self, _cmd, path);
}

static IMP ko_patch_method(const char *cls, const char *sel, IMP imp)
{
    Class c = objc_getClass(cls);
    if (!c)
        return NULL;
    void *m = class_getInstanceMethod(c, sel_registerName(sel));
    if (!m)
        return NULL;
    IMP old = method_getImplementation(m);
    method_setImplementation(m, imp);
    return old;
}

/* ---------- install ---------- */
static void *ko_sym(const char *name)
{
    return dlsym((void *)-2 /* RTLD_DEFAULT */, name);
}

static void ko_hook_sym(const char *name, void *repl, void **orig)
{
    void *p = ko_sym(name);
    void *tramp = NULL;
    if (p && ko_hook_install(p, repl, &tramp) && orig)
        *orig = tramp;
}

static void ko_find_self(void)
{
    uint32_t n = _dyld_image_count();
    for (uint32_t i = 0; i < n; i++) {
        const char *name = _dyld_get_image_name(i);
        if (name && ko_suffix(name, "KnivesOverlay.dylib")) {
            g_self_idx = (int)i;
            g_self_path = name;
            g_self_base = (uintptr_t)_dyld_get_image_header(i);
            break;
        }
    }
    if (n > 0) {
        uint32_t m = g_self_idx == 0 ? 1 : 0;
        g_main_path = _dyld_get_image_name(m);
        g_main_base = (uintptr_t)_dyld_get_image_header(m);
    }
}

/* read the current (patched) file header and undo the patch in the snapshot */
static void ko_take_snapshot(void)
{
    if (!g_main_path)
        return;
    int fd = open(g_main_path, 0 /* O_RDONLY */, 0);
    if (fd < 0)
        return;
    g_snapshot = (uint8_t *)malloc(KO_HDR_WINDOW);
    if (g_snapshot) {
        long got = read(fd, g_snapshot, KO_HDR_WINDOW);
        if (got < 0x100) {
            free(g_snapshot);
            g_snapshot = NULL;
        } else {
            /* our LC is the last load command: drop it and fix the counters */
            uint32_t ncmds, sizeofcmds;
            memcpy(&ncmds, g_snapshot + 16, 4);
            memcpy(&sizeofcmds, g_snapshot + 20, 4);
            if (ncmds > 0 && sizeofcmds > 32 && sizeofcmds < (uint32_t)got) {
                /* walk to the last load command, that one is ours */
                uint32_t off = 32, cmd = 0, cmd_size = 0;
                for (uint32_t i = 0; i < ncmds; i++) {
                    memcpy(&cmd, g_snapshot + off, 4);
                    memcpy(&cmd_size, g_snapshot + off + 4, 4);
                    if (cmd_size < 8 || off + cmd_size > 32 + sizeofcmds)
                        break;
                    if (i + 1 == ncmds)
                        break;
                    off += cmd_size;
                }
                if ((cmd & 0x7fffffff) == 0xc && cmd_size >= 24 && off > 32 &&
                    off + cmd_size == 32 + sizeofcmds) {
                    /* zero the injected command and restore the counters */
                    memset(g_snapshot + off, 0, cmd_size);
                    ncmds--;
                    sizeofcmds -= cmd_size;
                    memcpy(g_snapshot + 16, &ncmds, 4);
                    memcpy(g_snapshot + 20, &sizeofcmds, 4);
                }
            }
        }
    }
    close(fd);
}

/* the unhooked fopen, for files that are hidden by the cloak itself */
void *ko_cloak_real_fopen(void)
{
    return (void *)o_fopen;
}

void ko_cloak_note_patch(void *addr, const uint8_t *orig, uint32_t len)
{
    if (g_patch_count >= KO_MAX_PATCHES || len > 16)
        return;
    ko_patches_t *p = &g_patches[g_patch_count++];
    p->addr = (uint8_t *)addr;
    p->len = len;
    memcpy(p->orig, orig, len);
}

void ko_cloak_install(void)
{
    if (g_installed)
        return;
    g_installed = 1;

    ko_find_self();
    if (g_self_idx < 0)
        return;

    /* resolve originals before anything is patched */
    o_stat = (fn_path)ko_sym("stat");
    o_lstat = (fn_path)ko_sym("lstat");
    o_fstatat = (fn_openat_t)ko_sym("fstatat");
    o_open = (fn_open_t)ko_sym("open");
    o_openat = (fn_openat_t)ko_sym("openat");
    o_read = (fn_read_t)ko_sym("read");
    o_pread = (fn_pread_t)ko_sym("pread");
    o_fopen = (fn_fopen_t)ko_sym("fopen");
    o_fread = (fn_fread_t)ko_sym("fread");
    o_access = (int (*)(const char *, int))ko_sym("access");
    o_memcpy = (void *(*)(void *, const void *, size_t))ko_sym("memcpy");
    o_memmove = (void *(*)(void *, const void *, size_t))ko_sym("memmove");
    o_memcmp = (int (*)(const void *, const void *, size_t))ko_sym("memcmp");
    o_count = (fn_count)ko_sym("_dyld_image_count");
    o_hdr = (fn_hdr)ko_sym("_dyld_get_image_header");
    o_name = (fn_name)ko_sym("_dyld_get_image_name");
    o_slide = (fn_slide)ko_sym("_dyld_get_image_vmaddr_slide");
    o_dladdr = (fn_dladdr)ko_sym("dladdr");

    ko_take_snapshot();
    g_ready = 1;

    /* libc */
    ko_hook_sym("stat", (void *)ko_stat, (void **)&o_stat);
    ko_hook_sym("lstat", (void *)ko_lstat, (void **)&o_lstat);
    ko_hook_sym("fstatat", (void *)ko_fstatat, (void **)&o_fstatat);
    ko_hook_sym("access", (void *)ko_access, (void **)&o_access);
    ko_hook_sym("open", (void *)ko_open, (void **)&o_open);
    ko_hook_sym("openat", (void *)ko_openat, (void **)&o_openat);
    ko_hook_sym("read", (void *)ko_read, (void **)&o_read);
    ko_hook_sym("pread", (void *)ko_pread, (void **)&o_pread);
    ko_hook_sym("fopen", (void *)ko_fopen, (void **)&o_fopen);
    ko_hook_sym("fread", (void *)ko_fread, (void **)&o_fread);
    ko_hook_sym("memcpy", (void *)ko_memcpy, (void **)&o_memcpy);
    ko_hook_sym("memmove", (void *)ko_memmove, (void **)&o_memmove);
    ko_hook_sym("memcmp", (void *)ko_memcmp, (void **)&o_memcmp);

    /* dyld */
    ko_hook_sym("_dyld_image_count", (void *)ko_dyld_count, (void **)&o_count);
    ko_hook_sym("_dyld_get_image_header", (void *)ko_dyld_header, (void **)&o_hdr);
    ko_hook_sym("_dyld_get_image_name", (void *)ko_dyld_name, (void **)&o_name);
    ko_hook_sym("_dyld_get_image_vmaddr_slide", (void *)ko_dyld_slide, (void **)&o_slide);
    ko_hook_sym("dladdr", (void *)ko_dladdr, (void **)&o_dladdr);
    ko_hook_sym("__dyld_image_count", (void *)ko_dyld_count, NULL);
    ko_hook_sym("__dyld_get_image_header", (void *)ko_dyld_header, NULL);
    ko_hook_sym("__dyld_get_image_name", (void *)ko_dyld_name, NULL);
    ko_hook_sym("__dyld_get_image_vmaddr_slide", (void *)ko_dyld_slide, NULL);

    /* directory listings */
    ko_hook_sym("readdir", (void *)ko_readdir, (void **)&o_readdir);
    o_fm_contents = ko_patch_method("NSFileManager", "contentsOfDirectoryAtPath:error:", (IMP)ko_fm_contents);
    o_fm_attrs = ko_patch_method("NSFileManager", "attributesOfItemAtPath:error:", (IMP)ko_fm_attrs);

    /* NSFileManager */
    o_fm_exists = ko_patch_method("NSFileManager", "fileExistsAtPath:", (IMP)ko_fm_exists);

    ko_set_log("cloak active");
}
