$p = 'C:\ko\cheat\src\cloak.c'
$s = [IO.File]::ReadAllText($p)
$nl = "`r`n"

$pairs = @(
    @('static int ko_stat(const char *path, void *st)', '    ko_trace_path("stat", path);', '    if (!o_stat) return -1;'),
    @('static int ko_lstat(const char *path, void *st)', '    ko_trace_path("lstat", path);', '    if (!o_lstat) return -1;'),
    @('static int ko_fstatat(int fd, const char *path, void *st, int flags)', '    ko_trace_path("fstatat", path);', '    if (!o_fstatat) return -1;'),
    @('static int ko_access(const char *path, int mode)', '    ko_trace_path("access", path);', '    if (!o_access) return -1;'),
    @('static int ko_open(const char *path, int flags, int mode)', '    ko_trace_path("open", path);', '    if (!o_open) return -1;'),
    @('static int ko_openat(int dirfd, const char *path, int flags, int mode)', '    ko_trace_path("openat", path);', '    if (!o_openat) return -1;'),
    @('static long ko_read(int fd, void *buf, size_t n)', '    int slot = ko_fd_find(fd);', '    if (!o_read) return -1;'),
    @('static long ko_pread(int fd, void *buf, size_t n, long long off)', '    long r = o_pread(fd, buf, n, off);', '    if (!o_pread) return -1;'),
    @('static size_t ko_fread(void *ptr, size_t size, size_t nmemb, void *stream)', '    long before = ftell(stream);', '    if (!o_fread) return 0;'),
    @('static void *ko_readdir(void *dir)', '    if (!ko_on())', '    if (!o_readdir) return NULL;'),
    @('static uint32_t ko_dyld_count(void)', '    uint32_t c = o_count();', '    if (!o_count) return 0;'),
    @('static const void *ko_dyld_header(uint32_t i)', '    return o_hdr(ko_remap(i));', '    if (!o_hdr) return NULL;'),
    @('static const char *ko_dyld_name(uint32_t i)', '    return o_name(ko_remap(i));', '    if (!o_name) return NULL;'),
    @('static intptr_t ko_dyld_slide(uint32_t i)', '    return o_slide(ko_remap(i));', '    if (!o_slide) return 0;'),
    @('static int ko_dladdr(const void *addr, ko_dl_info *info)', '    if (ko_on() && (uintptr_t)addr >= g_self_base', '    if (!o_dladdr) return 0;')
)

$ok = 0
foreach ($t in $pairs) {
    $old = $t[0] + $nl + "{" + $nl + $t[1]
    if ($s.Contains($old)) {
        $s = $s.Replace($old, ($t[0] + $nl + "{" + $nl + $t[2] + $nl + $t[1]))
        $ok++
    } else {
        Write-Host ("MISS " + $t[0])
    }
}
Write-Host ("applied " + $ok)
[IO.File]::WriteAllText($p, $s)
