/*
 * ui.c - overlay window, settings menu and ESP renderer.
 *
 * The overlay is a transparent UIWindow riding above the game.  The root view's
 * -hitTest:withEvent: returns nil everywhere except on the menu so the game
 * keeps receiving every touch it normally would.
 *
 * The menu is drawn by hand (no UIKit controls) so it stays SDK free: rows are
 * described by a static table and interpreted by the touch handlers.
 */
#include "ko.h"
#include "config.h"

ko_shared_t ko_sh;

#define KO_MAX(a, b) ((a) > (b) ? (a) : (b))
#define KO_MIN(a, b) ((a) < (b) ? (a) : (b))

static id g_window;
static id g_root;
static id g_link;
static id g_target;
static void ko_setup(id self, SEL _cmd);
static void ko_boot_ok(id self, SEL _cmd);
static int g_built;

static CGRect g_panel = { { 12, 80 }, { 300, 0 } };
static int g_drag_header;
static float g_drag_off;
static int g_drag_row = -1;
static float g_scroll;
static float g_content_h;
static float g_scroll_last;
static int g_scrolling;

static const float g_palette[10][3] = {
    { 1.00f, 0.20f, 0.25f }, { 0.20f, 0.90f, 0.40f }, { 0.20f, 0.60f, 1.00f },
    { 1.00f, 0.85f, 0.20f }, { 1.00f, 0.45f, 0.10f }, { 0.75f, 0.35f, 1.00f },
    { 0.00f, 0.95f, 0.95f }, { 1.00f, 1.00f, 1.00f }, { 0.55f, 0.95f, 0.20f },
    { 0.90f, 0.90f, 0.35f },
};

static void ko_utf8_to_ascii(const char *in, char *out, size_t n)
{
    size_t j = 0;
    for (size_t i = 0; in[i] && j + 1 < n; i++) {
        unsigned char c = (unsigned char)in[i];
        out[j++] = (c >= 0x20 && c < 0x7f) ? (char)c : '?';
    }
    out[j] = 0;
}

void ko_set_log(const char *fmt, ...)
{
    va_list ap;
    char tmp[KO_LOG_LEN];
    va_start(ap, fmt);
    vsnprintf(tmp, sizeof(tmp), fmt, ap);
    va_end(ap);
    strncpy(ko_sh.log, tmp, KO_LOG_LEN - 1);
    ko_sh.log[KO_LOG_LEN - 1] = 0;
    ko_sh.log_len = (int)strlen(ko_sh.log);
}

/* ---------- boot watchdog ---------- */
static void ko_boot_path(char *out, size_t n)
{
    const char *h = (const char *)objc_msgSend(NSHomeDirectory(), sel_registerName("UTF8String"));
    snprintf(out, n, "%s/Documents/ko_boot", h ? h : "/tmp");
}

int ko_boot_load(void)
{
    char path[512];
    ko_boot_path(path, sizeof(path));
    int v = 0;
    FILE *f = fopen(path, "r");
    if (f) {
        if (fscanf(f, "%d", &v) != 1)
            v = 0;
        fclose(f);
    }
    return v;
}

void ko_boot_store(int value)
{
    char path[512];
    ko_boot_path(path, sizeof(path));
    FILE *f = fopen(path, "w");
    if (f) {
        fprintf(f, "%d", value);
        fclose(f);
    }
}
/* ---------- settings persistence ---------- */
static void ko_cfg_path(char *out, size_t n)
{
    const char *h = (const char *)objc_msgSend(NSHomeDirectory(), sel_registerName("UTF8String"));
    snprintf(out, n, "%s/Documents/koverlay.cfg", h ? h : "/tmp");
}

extern void *ko_cloak_real_fopen(void);

/* the config file is hidden by the cloak, so always write through the real
   fopen instead of the hooked one */
static FILE *ko_open_cfg(const char *path, const char *mode)
{
    FILE *(*real)(const char *, const char *) = (FILE * (*)(const char *, const char *))ko_cloak_real_fopen();
    if (real)
        return real(path, mode);
    return fopen(path, mode);
}

static void ko_cfg_save(void)
{
    char path[512];
    ko_cfg_path(path, sizeof(path));
    FILE *f = ko_open_cfg(path, "w");
    if (!f)
        return;
    const ko_cfg_t *c = &ko_sh.cfg;
    fprintf(f, "esp=%d box=%d fill=%d name=%d dist=%d hp=%d line=%d skel=%d width=%.3f\n",
            c->esp_on, c->esp_box, c->esp_fill, c->esp_name, c->esp_dist, c->esp_hp, c->esp_line,
            c->esp_skeleton, (double)c->esp_width);
    for (int i = 0; i < 3; i++)
        fprintf(f, "ce%d=%.3f cf%d=%.3f cfl%d=%.3f cn%d=%.3f cl%d=%.3f ch%d=%.3f\n", i,
                (double)c->col_enemy[i], i, (double)c->col_friend[i], i, (double)c->col_fill[i],
                i, (double)c->col_name[i], i, (double)c->col_line[i], i, (double)c->col_hp[i]);
    fprintf(f,
            "aim=%d vis=%d down=%d bone=%d prio=%d fov=%.2f smooth=%.2f range=%.1f human=%.2f react=%.1f\n"
            "stealth=%d spoof=%d rnd=%d cteam=%d\n",
            c->aim_on, c->aim_vis_only, c->aim_ignore_down, c->aim_bone, c->aim_priority,
            (double)c->aim_fov, (double)c->aim_smooth, (double)c->aim_range, (double)c->aim_human,
            (double)c->aim_reaction, c->stealth, c->team_spoof, c->team_random, c->team_value);
    fprintf(f, "hook=%d cfiles=%d cid=%d chash=%d trace=%d\n", c->hook_on, c->cloak_files, c->cloak_id, c->cloak_hash, c->trace);
    fclose(f);
}

static void ko_cfg_load(void)
{
    char path[512];
    ko_cfg_path(path, sizeof(path));
    FILE *f = ko_open_cfg(path, "r");
    if (!f)
        return;
    char line[256];
    float *cols[6] = { ko_sh.cfg.col_enemy, ko_sh.cfg.col_friend, ko_sh.cfg.col_fill,
                       ko_sh.cfg.col_name, ko_sh.cfg.col_line, ko_sh.cfg.col_hp };
    const char *names[6] = { "ce", "cf", "cfl", "cn", "cl", "ch" };
    while (fgets(line, sizeof(line), f)) {
        int v;
        float fv;
        char key[16];
        int idx;
        char *eq = (char *)0;
        for (char *p = line; *p; p++)
            if (*p == '=') { eq = p; break; }
        if (!eq)
            continue;
        size_t kl = (size_t)(eq - line);
        if (kl >= sizeof(key))
            continue;
        memcpy(key, line, kl);
        key[kl] = 0;
        char *val = eq + 1;

        if (sscanf(val, "%d", &v) == 1) {
            if (strcmp(key, "esp") == 0) ko_sh.cfg.esp_on = v;
            else if (strcmp(key, "box") == 0) ko_sh.cfg.esp_box = v;
            else if (strcmp(key, "fill") == 0) ko_sh.cfg.esp_fill = v;
            else if (strcmp(key, "name") == 0) ko_sh.cfg.esp_name = v;
            else if (strcmp(key, "dist") == 0) ko_sh.cfg.esp_dist = v;
            else if (strcmp(key, "hp") == 0) ko_sh.cfg.esp_hp = v;
            else if (strcmp(key, "line") == 0) ko_sh.cfg.esp_line = v;
            else if (strcmp(key, "skel") == 0) ko_sh.cfg.esp_skeleton = v;
            else if (strcmp(key, "aim") == 0) ko_sh.cfg.aim_on = v;
            else if (strcmp(key, "vis") == 0) ko_sh.cfg.aim_vis_only = v;
            else if (strcmp(key, "down") == 0) ko_sh.cfg.aim_ignore_down = v;
            else if (strcmp(key, "bone") == 0) ko_sh.cfg.aim_bone = v;
            else if (strcmp(key, "prio") == 0) ko_sh.cfg.aim_priority = v;
            else if (strcmp(key, "stealth") == 0) ko_sh.cfg.stealth = v;
            else if (strcmp(key, "spoof") == 0) ko_sh.cfg.team_spoof = v;
            else if (strcmp(key, "rnd") == 0) ko_sh.cfg.team_random = v;
            else if (strcmp(key, "cteam") == 0) ko_sh.cfg.team_value = v;
            else if (strcmp(key, "hook") == 0) ko_sh.cfg.hook_on = v;
            else if (strcmp(key, "cfiles") == 0) ko_sh.cfg.cloak_files = v;
            else if (strcmp(key, "cid") == 0) ko_sh.cfg.cloak_id = v;
            else if (strcmp(key, "chash") == 0) ko_sh.cfg.cloak_hash = v;
            else if (strcmp(key, "trace") == 0) ko_sh.cfg.trace = v;
        } else if (sscanf(val, "%f", &fv) == 1) {
            if (strcmp(key, "width") == 0) ko_sh.cfg.esp_width = fv;
            else if (strcmp(key, "fov") == 0) ko_sh.cfg.aim_fov = fv;
            else if (strcmp(key, "smooth") == 0) ko_sh.cfg.aim_smooth = fv;
            else if (strcmp(key, "range") == 0) ko_sh.cfg.aim_range = fv;
            else if (strcmp(key, "human") == 0) ko_sh.cfg.aim_human = fv;
            else if (strcmp(key, "react") == 0) ko_sh.cfg.aim_reaction = fv;
            else {
                for (int i = 0; i < 6; i++) {
                    size_t nl = strlen(names[i]);
                    if (strncmp(key, names[i], nl) == 0 && kl == nl + 1) {
                        idx = key[nl] - '0';
                        if (idx >= 0 && idx < 3)
                            cols[i][idx] = fv;
                        break;
                    }
                }
            }
        }
    }
    fclose(f);
}

static void ko_cfg_defaults(void)
{
    memset(&ko_sh.cfg, 0, sizeof(ko_sh.cfg));
    ko_sh.cfg.esp_on = 1;
    ko_sh.cfg.esp_box = 1;
    ko_sh.cfg.esp_name = 1;
    ko_sh.cfg.esp_dist = 1;
    ko_sh.cfg.esp_hp = 1;
    ko_sh.cfg.esp_width = 0.45f;
    float *cols[6] = { ko_sh.cfg.col_enemy, ko_sh.cfg.col_friend, ko_sh.cfg.col_fill,
                       ko_sh.cfg.col_name, ko_sh.cfg.col_line, ko_sh.cfg.col_hp };
    const int def[6] = { 0, 1, 0, 7, 0, 1 };
    for (int i = 0; i < 6; i++)
        for (int k = 0; k < 3; k++)
            cols[i][k] = g_palette[def[i]][k];
    ko_sh.cfg.aim_fov = 120.f;
    ko_sh.cfg.aim_smooth = 4.f;
    ko_sh.cfg.aim_range = 300.f;
    ko_sh.cfg.aim_human = 1.0f;
    ko_sh.cfg.aim_reaction = 120.f;
    ko_sh.cfg.py_hz = 30;
    ko_sh.cfg.stealth = 1;
    ko_sh.cfg.team_value = 12;
    ko_sh.cfg.hook_on = 1;
    ko_sh.cfg.cloak_files = 1;
    ko_sh.cfg.cloak_id = 1;
    ko_sh.cfg.cloak_hash = 1;
    ko_sh.cfg.trace = KO_DEFAULT_TRACE;
    ko_sh.cfg.tab = 0;
}

/* ---------- drawing helpers ---------- */
static void ko_fill(CGContextRef ctx, float x, float y, float w, float h,
                    float r, float g, float b, float a)
{
    CGContextSetRGBFillColor(ctx, r, g, b, a);
    CGContextFillRect(ctx, CGRectMake(x, y, w, h));
}

static void ko_frame(CGContextRef ctx, float x, float y, float w, float h,
                     float r, float g, float b, float a, float lw)
{
    CGContextSetRGBStrokeColor(ctx, r, g, b, a);
    CGContextSetLineWidth(ctx, lw);
    CGContextStrokeRect(ctx, CGRectMake(x, y, w, h));
}

static void ko_line(CGContextRef ctx, float x1, float y1, float x2, float y2,
                    float r, float g, float b, float a, float lw)
{
    CGContextSetRGBStrokeColor(ctx, r, g, b, a);
    CGContextSetLineWidth(ctx, lw);
    CGContextBeginPath(ctx);
    CGContextMoveToPoint(ctx, x1, y1);
    CGContextAddLineToPoint(ctx, x2, y2);
    CGContextStrokePath(ctx);
}

static void ko_circle(CGContextRef ctx, float cx, float cy, float rad,
                      float r, float g, float b, float a, float lw)
{
    const int seg = 14;
    CGContextSetRGBStrokeColor(ctx, r, g, b, a);
    CGContextSetLineWidth(ctx, lw);
    CGContextBeginPath(ctx);
    for (int i = 0; i <= seg; i++) {
        float t = (float)i * 6.2831853f / (float)seg;
        float x = cx + rad * cosf(t);
        float y = cy + rad * sinf(t);
        if (i == 0)
            CGContextMoveToPoint(ctx, x, y);
        else
            CGContextAddLineToPoint(ctx, x, y);
    }
    CGContextStrokePath(ctx);
}

static void ko_text(CGContextRef ctx, const char *utf8, float x, float y, float size,
                    float r, float g, float b, float a)
{
    char ascii[72];
    ko_utf8_to_ascii(utf8, ascii, sizeof(ascii));
    CGContextSetRGBFillColor(ctx, r, g, b, a);
    CGContextSelectFont(ctx, "Helvetica-Bold", size, 0);
    CGContextShowTextAtPoint(ctx, x, y, ascii, strlen(ascii));
}

/* ---------- menu model ---------- */
enum {
    RK_HEAD, RK_TOGGLE, RK_SLIDER, RK_COLOR, RK_BUTTON, RK_INFO
};

enum {
    A_NONE, A_SAVE, A_RESET, A_DUMP, A_REROLL, A_CLOSE, A_TAB
};

typedef struct {
    const char *label;
    int kind;
    int *iv;
    float *fv;
    float min, max, step;
    float *col;
    int action;
    const char *const *opts; /* for cycled values */
} ko_row;

static const char *const g_bone_names[] = { "head", "chest", "feet", NULL };
static const char *const g_prio_names[] = { "crosshair", "distance", "lowest hp", NULL };

#define COL(e) (&ko_sh.cfg.e[0])

static ko_row g_rows_esp[] = {
    { "ESP master", RK_TOGGLE, &ko_sh.cfg.esp_on, NULL, 0, 0, 0, NULL, A_NONE, NULL },
    { "Box", RK_TOGGLE, &ko_sh.cfg.esp_box, NULL, 0, 0, 0, NULL, A_NONE, NULL },
    { "Box width", RK_SLIDER, NULL, &ko_sh.cfg.esp_width, 0.15f, 1.20f, 0.05f, NULL, A_NONE, NULL },
    { "Filled", RK_TOGGLE, &ko_sh.cfg.esp_fill, NULL, 0, 0, 0, NULL, A_NONE, NULL },
    { "Name", RK_TOGGLE, &ko_sh.cfg.esp_name, NULL, 0, 0, 0, NULL, A_NONE, NULL },
    { "Distance", RK_TOGGLE, &ko_sh.cfg.esp_dist, NULL, 0, 0, 0, NULL, A_NONE, NULL },
    { "HP bar", RK_TOGGLE, &ko_sh.cfg.esp_hp, NULL, 0, 0, 0, NULL, A_NONE, NULL },
    { "Snapline", RK_TOGGLE, &ko_sh.cfg.esp_line, NULL, 0, 0, 0, NULL, A_NONE, NULL },
    { "Skeleton", RK_TOGGLE, &ko_sh.cfg.esp_skeleton, NULL, 0, 0, 0, NULL, A_NONE, NULL },
    { "Colour: enemy", RK_COLOR, NULL, NULL, 0, 0, 0, COL(col_enemy), A_NONE, NULL },
    { "Colour: friend", RK_COLOR, NULL, NULL, 0, 0, 0, COL(col_friend), A_NONE, NULL },
    { "Colour: fill", RK_COLOR, NULL, NULL, 0, 0, 0, COL(col_fill), A_NONE, NULL },
    { "Colour: name", RK_COLOR, NULL, NULL, 0, 0, 0, COL(col_name), A_NONE, NULL },
    { "Colour: line", RK_COLOR, NULL, NULL, 0, 0, 0, COL(col_line), A_NONE, NULL },
    { "Colour: hp", RK_COLOR, NULL, NULL, 0, 0, 0, COL(col_hp), A_NONE, NULL },
};

static ko_row g_rows_aim[] = {
    { "Aimbot master", RK_TOGGLE, &ko_sh.cfg.aim_on, NULL, 0, 0, 0, NULL, A_NONE, NULL },
    { "Smooth", RK_SLIDER, NULL, &ko_sh.cfg.aim_smooth, 1.f, 15.f, 0.5f, NULL, A_NONE, NULL },
    { "Humanize", RK_SLIDER, NULL, &ko_sh.cfg.aim_human, 0.f, 6.f, 0.25f, NULL, A_NONE, NULL },
    { "Reaction ms", RK_SLIDER, NULL, &ko_sh.cfg.aim_reaction, 0.f, 600.f, 10.f, NULL, A_NONE, NULL },
    { "FOV radius", RK_SLIDER, NULL, &ko_sh.cfg.aim_fov, 10.f, 600.f, 5.f, NULL, A_NONE, NULL },
    { "Max range m", RK_SLIDER, NULL, &ko_sh.cfg.aim_range, 0.f, 600.f, 10.f, NULL, A_NONE, NULL },
    { "Target", RK_BUTTON, &ko_sh.cfg.aim_bone, NULL, 0, 0, 0, NULL, A_NONE, g_bone_names },
    { "Priority", RK_BUTTON, &ko_sh.cfg.aim_priority, NULL, 0, 0, 0, NULL, A_NONE, g_prio_names },
    { "Only visible", RK_TOGGLE, &ko_sh.cfg.aim_vis_only, NULL, 0, 0, 0, NULL, A_NONE, NULL },
    { "Ignore knocked", RK_TOGGLE, &ko_sh.cfg.aim_ignore_down, NULL, 0, 0, 0, NULL, A_NONE, NULL },
    { "Reset aim", RK_BUTTON, NULL, NULL, 0, 0, 0, NULL, A_RESET, NULL },
};

static ko_row g_rows_misc[] = {
    { "Stealth (cloak)", RK_TOGGLE, &ko_sh.cfg.stealth, NULL, 0, 0, 0, NULL, A_NONE, NULL },
    { "Team id spoof", RK_TOGGLE, &ko_sh.cfg.team_spoof, NULL, 0, 0, 0, NULL, A_NONE, NULL },
    { "Randomise id", RK_TOGGLE, &ko_sh.cfg.team_random, NULL, 0, 0, 0, NULL, A_NONE, NULL },
    { "Team id value", RK_SLIDER, &ko_sh.cfg.team_value, NULL, 1.f, 99.f, 1.f, NULL, A_NONE, NULL },
    { "Re-roll id", RK_BUTTON, NULL, NULL, 0, 0, 0, NULL, A_REROLL, NULL },
    { "Python hook", RK_TOGGLE, &ko_sh.cfg.hook_on, NULL, 0, 0, 0, NULL, A_NONE, NULL },
    { "Cloak: files", RK_TOGGLE, &ko_sh.cfg.cloak_files, NULL, 0, 0, 0, NULL, A_NONE, NULL },
    { "Cloak: bundle id", RK_TOGGLE, &ko_sh.cfg.cloak_id, NULL, 0, 0, 0, NULL, A_NONE, NULL },
    { "Cloak: hashes", RK_TOGGLE, &ko_sh.cfg.cloak_hash, NULL, 0, 0, 0, NULL, A_NONE, NULL },
    { "Trace log", RK_TOGGLE, &ko_sh.cfg.trace, NULL, 0, 0, 0, NULL, A_NONE, NULL },
    { "Safe mode", RK_TOGGLE, &ko_sh.cfg.safe, NULL, 0, 0, 0, NULL, A_NONE, NULL },
    { "Dump game api", RK_BUTTON, NULL, NULL, 0, 0, 0, NULL, A_DUMP, NULL },
    { "Save settings", RK_BUTTON, NULL, NULL, 0, 0, 0, NULL, A_SAVE, NULL },
    { "Reset all", RK_BUTTON, NULL, NULL, 0, 0, 0, NULL, A_RESET, NULL },
};

static const char *const g_tabs[3] = { "ESP", "AIM", "MISC" };

static ko_row *ko_rows(int tab, int *count)
{
    if (tab == 1) {
        *count = (int)(sizeof(g_rows_aim) / sizeof(g_rows_aim[0]));
        return g_rows_aim;
    }
    if (tab == 2) {
        *count = (int)(sizeof(g_rows_misc) / sizeof(g_rows_misc[0]));
        return g_rows_misc;
    }
    *count = (int)(sizeof(g_rows_esp) / sizeof(g_rows_esp[0]));
    return g_rows_esp;
}

static float ko_row_h(void)
{
    return 30.f;
}

static float ko_panel_header_h(void)
{
    return 58.f;
}

static float ko_row_y(int row)
{
    return g_panel.origin.y + ko_panel_header_h() + 8.f - g_scroll + (float)row * ko_row_h();
}

static void ko_cycle_color(float *col)
{
    int best = 0;
    float bestd = 1e9f;
    for (int i = 0; i < 10; i++) {
        float d = 0.f;
        for (int k = 0; k < 3; k++) {
            float df = col[k] - g_palette[i][k];
            d += df * df;
        }
        if (d < bestd) {
            bestd = d;
            best = i;
        }
    }
    best = (best + 1) % 10;
    for (int k = 0; k < 3; k++)
        col[k] = g_palette[best][k];
}

static void ko_reset_aim(void)
{
    ko_sh.cfg.aim_fov = 120.f;
    ko_sh.cfg.aim_smooth = 4.f;
    ko_sh.cfg.aim_range = 300.f;
    ko_sh.cfg.aim_human = 1.0f;
    ko_sh.cfg.aim_reaction = 120.f;
    ko_sh.cfg.aim_bone = 0;
    ko_sh.cfg.aim_priority = 0;
}

static void ko_act(ko_row *r)
{
    switch (r->action) {
    case A_SAVE: ko_cfg_save(); ko_set_log("settings saved"); break;
    case A_RESET: ko_cfg_defaults(); g_scroll = 0.f; ko_cfg_save(); break;
    case A_DUMP: ko_sh.cfg.dump_req = 1; break;
    case A_REROLL: ko_sh.cfg.team_reroll = 1; break;
    case A_CLOSE: ko_sh.cfg.menu_open = 0; break;
    default: break;
    }
}

/* ---------- menu drawing ---------- */
static void ko_draw_row(CGContextRef ctx, ko_row *r, int row, float y)
{
    float x = g_panel.origin.x;
    float w = g_panel.size.width;
    int on = r->iv ? *r->iv : 0;

    const float inactive_alpha = (r->kind == RK_SLIDER && !on) ? 1.f : 1.f;
    (void)inactive_alpha;

    if (r->kind == RK_HEAD) {
        ko_text(ctx, r->label, x + 10.f, y + 12.f, 11.f, 0.55f, 0.75f, 1.f, 0.9f);
        return;
    }

    ko_fill(ctx, x + 6.f, y - 18.f, w - 12.f, 26.f, 0.16f, 0.18f, 0.24f, 0.55f);
    ko_text(ctx, r->label, x + 12.f, y, 11.5f, 0.93f, 0.95f, 1.f, 1.f);

    float rx = x + w - 96.f;

    if (r->kind == RK_TOGGLE) {
        float bx = x + w - 46.f;
        ko_fill(ctx, bx, y - 13.f, 34.f, 18.f,
                on ? 0.20f : 0.28f, on ? 0.85f : 0.30f, on ? 0.45f : 0.34f, 1.f);
        ko_fill(ctx, bx + (on ? 18.f : 2.f), y - 11.f, 14.f, 14.f, 0.97f, 0.97f, 1.f, 1.f);
    } else if (r->kind == RK_SLIDER) {
        float lo = r->min > 0.f ? r->min : 0.f;
        float span = r->max - lo;
        if (span <= 0.f)
            span = 1.f;
        float v = r->fv ? *r->fv : (r->iv ? (float)*r->iv : 0.f);
        float t = (v - lo) / span;
        t = KO_MIN(1.f, KO_MAX(0.f, t));
        ko_fill(ctx, rx, y - 5.f, 84.f, 6.f, 0.25f, 0.27f, 0.33f, 1.f);
        ko_fill(ctx, rx, y - 5.f, 84.f * t, 6.f, 0.25f, 0.65f, 1.f, 1.f);
        ko_circle(ctx, rx + 84.f * t, y - 2.f, 5.f, 1.f, 1.f, 1.f, 1.f, 1.5f);
        char buf[24];
        if (r->iv && !r->fv)
            snprintf(buf, sizeof(buf), "%d", *r->iv);
        else if (r->fv == &ko_sh.cfg.aim_smooth)
            snprintf(buf, sizeof(buf), "%.1fx", (double)v);
        else if (r->fv == &ko_sh.cfg.aim_fov || r->fv == &ko_sh.cfg.aim_range)
            snprintf(buf, sizeof(buf), "%.0f", (double)v);
        else
            snprintf(buf, sizeof(buf), r->step >= 1.f ? "%.1f" : "%.2f", (double)v);
        ko_text(ctx, buf, rx + 90.f, y, 10.f, 0.75f, 0.85f, 1.f, 0.95f);
    } else if (r->kind == RK_COLOR) {
        ko_fill(ctx, rx + 20.f, y - 12.f, 44.f, 17.f, r->col[0], r->col[1], r->col[2], 1.f);
        ko_frame(ctx, rx + 20.f, y - 12.f, 44.f, 17.f, 1.f, 1.f, 1.f, 0.7f, 1.f);
    } else if (r->kind == RK_BUTTON) {
        char buf[48];
        if (r->opts && r->iv && *r->iv >= 0) {
            int i = 0;
            while (r->opts[i] && i < *r->iv)
                i++;
            snprintf(buf, sizeof(buf), "%s >", r->opts[i] ? r->opts[i] : "?");
        } else {
            snprintf(buf, sizeof(buf), "%s", r->label);
        }
        ko_fill(ctx, x + w - 130.f, y - 13.f, 78.f, 19.f, 0.22f, 0.35f, 0.55f, 0.9f);
        ko_text(ctx, buf, x + w - 126.f, y, 10.f, 0.95f, 0.97f, 1.f, 1.f);
    } else if (r->kind == RK_INFO) {
        ko_text(ctx, r->label, x + 12.f, y, 10.f, 0.7f, 0.8f, 0.9f, 0.9f);
    }
}

static void ko_draw_panel(CGContextRef ctx, CGSize size)
{
    float x = g_panel.origin.x;
    float w = g_panel.size.width;
    int count = 0;
    ko_row *rows = ko_rows(ko_sh.cfg.tab, &count);
    g_content_h = ko_panel_header_h() + (float)count * ko_row_h() + 46.f;

    float maxh = size.height - g_panel.origin.y - 24.f;
    float h = KO_MIN(g_content_h + 4.f, maxh);
    g_panel.size.height = h;

    ko_fill(ctx, x, g_panel.origin.y, w, h, 0.05f, 0.06f, 0.09f, 0.86f);
    ko_frame(ctx, x, g_panel.origin.y, w, h, 0.25f, 0.55f, 0.95f, 0.9f, 1.f);
    ko_fill(ctx, x, g_panel.origin.y, w, 30.f, 0.10f, 0.22f, 0.40f, 0.95f);
    ko_text(ctx, "KNIVES OUT OVERLAY", x + 10.f, g_panel.origin.y + 20.f, 12.f, 1, 1, 1, 1);
    ko_fill(ctx, x + w - 34.f, g_panel.origin.y + 5.f, 26.f, 20.f, 0.55f, 0.15f, 0.15f, 0.9f);
    ko_text(ctx, "X", x + w - 26.f, g_panel.origin.y + 20.f, 13.f, 1, 1, 1, 1);

    /* tabs */
    for (int i = 0; i < 3; i++) {
        float tw = (w - 12.f) / 3.f;
        float tx = x + 6.f + (float)i * tw;
        int act = ko_sh.cfg.tab == i;
        ko_fill(ctx, tx + 1.f, g_panel.origin.y + 32.f, tw - 2.f, 20.f,
                act ? 0.20f : 0.12f, act ? 0.45f : 0.15f, act ? 0.85f : 0.22f, 1.f);
        ko_text(ctx, g_tabs[i], tx + tw * 0.5f - 12.f, g_panel.origin.y + 46.f, 11.f,
                1, 1, 1, act ? 1.f : 0.7f);
    }

    for (int i = 0; i < count; i++)
        ko_draw_row(ctx, &rows[i], i, ko_row_y(i));

    /* footer status */
    float fy = g_panel.origin.y + h - 20.f;
    ko_fill(ctx, x, fy - 4.f, w, 24.f, 0.03f, 0.04f, 0.06f, 0.75f);
    char status[160];
    snprintf(status, sizeof(status), "py:%s tick:%d ent:%d team:%d",
             ko_sh.cfg.py_state == 1 ? "run" : (ko_sh.cfg.py_state == 2 ? "ERR" : "idle"),
             ko_py_ticks_count(), ko_sh.data.ent_count, ko_sh.cfg.team_value);
    ko_text(ctx, status, x + 8.f, fy + 8.f, 9.5f, 0.7f, 0.85f, 1.f, 0.95f);
    if (ko_sh.log_len > 0 && ko_sh.cfg.py_state == 2)
        ko_text(ctx, ko_sh.log, x + 8.f, fy + 18.f, 8.f, 1.f, 0.55f, 0.5f, 0.95f);
}

/* ---------- ESP ---------- */
static void ko_draw_ent(CGContextRef ctx, ko_ent_t *e)
{
    const ko_cfg_t *c = &ko_sh.cfg;
    if (!(e->flags & 1))
        return;

    float x = e->sx, y = e->sy, ex = e->ex, ey = e->ey;
    if (ko_sh.data.cam_mode == 1 && (x < -2000.f || x > 6000.f || y < -2000.f || y > 6000.f))
        return;
    float h = ey - y;
    if (h < 4.f || h > 4000.f)
        return;
    float w = h * c->esp_width;
    if (w < 5.f)
        w = 5.f;

    const float *base = e->team == KO_TEAM_FRIEND ? c->col_friend : c->col_enemy;
    float cr = base[0], cg = base[1], cb = base[2];

    if (c->esp_fill) {
        const float *fc = c->col_fill;
        ko_fill(ctx, x - w * 0.5f, y, w, h, fc[0], fc[1], fc[2], 0.16f);
    }
    if (c->esp_box) {
        ko_frame(ctx, x - w * 0.5f - 1.f, y - 1.f, w + 2.f, h + 2.f, 0, 0, 0, 0.55f, 1.f);
        ko_frame(ctx, x - w * 0.5f, y, w, h, cr, cg, cb, 0.95f, 1.4f);
    }
    if (c->esp_skeleton) {
        /* head circle, spine and limb cross */
        ko_circle(ctx, x, y + w * 0.22f, w * 0.22f, cr, cg, cb, 0.95f, 1.2f);
        float sy = y + w * 0.44f;
        ko_line(ctx, x, sy, x, ey - h * 0.12f, cr, cg, cb, 0.9f, 1.2f);
        ko_line(ctx, x - w * 0.45f, sy + h * 0.14f, x + w * 0.45f, sy + h * 0.14f, cr, cg, cb, 0.9f, 1.2f);
        ko_line(ctx, x, ey - h * 0.12f, x - w * 0.35f, ey, cr, cg, cb, 0.9f, 1.2f);
        ko_line(ctx, x, ey - h * 0.12f, x + w * 0.35f, ey, cr, cg, cb, 0.9f, 1.2f);
    }
    if (c->esp_hp && e->hp >= 0.f) {
        const float *hc = c->col_hp;
        float ratio = KO_MIN(1.f, KO_MAX(0.f, e->hp));
        ko_fill(ctx, x - w * 0.5f - 6.f, y, 3.f, h, 0, 0, 0, 0.55f);
        ko_fill(ctx, x - w * 0.5f - 6.f, y + h * (1.f - ratio), 3.f, h * ratio,
                hc[0], hc[1], hc[2], 1.f);
    }
    if (c->esp_name && e->name[0]) {
        const float *nc = c->col_name;
        ko_text(ctx, e->name, x - w * 0.5f, y - 5.f, 10.f, nc[0], nc[1], nc[2], 1.f);
    }
    if (c->esp_dist && e->dist > 0.f) {
        char buf[24];
        snprintf(buf, sizeof(buf), "%.0fm", (double)e->dist);
        ko_text(ctx, buf, x - 9.f, ey + 12.f, 10.f, 0.85f, 0.95f, 1, 1);
    }
    if (c->esp_line) {
        const float *lc = c->col_line;
        ko_line(ctx, ko_sh.data.view_w * 0.5f, ko_sh.data.view_h, x, ey, lc[0], lc[1], lc[2], 0.5f, 1.f);
    }
}

static void ko_draw(CGContextRef ctx, CGRect bounds)
{
    ko_sh.data.view_w = (float)bounds.size.width;
    ko_sh.data.view_h = (float)bounds.size.height;

    if (ko_sh.cfg.esp_on && ko_sh.data.valid) {
        int n = KO_MIN(ko_sh.data.ent_count, KO_MAX_ENT);
        for (int i = 0; i < n; i++)
            ko_draw_ent(ctx, &ko_sh.data.ents[i]);
    }
    if (ko_sh.cfg.aim_on && ko_sh.data.view_w > 1.f) {
        float cx = ko_sh.data.view_w * 0.5f, cy = ko_sh.data.view_h * 0.5f;
        ko_circle(ctx, cx, cy, ko_sh.cfg.aim_fov, 1.f, 1.f, 1.f, 0.32f, 1.f);
        ko_fill(ctx, cx - 1.f, cy - 1.f, 3.f, 3.f, 1.f, 1.f, 1.f, 0.85f);
    }
    if (ko_sh.cfg.menu_open)
        ko_draw_panel(ctx, bounds.size);
    else
        ko_fill(ctx, 10, 52, 46, 30, 0.10f, 0.15f, 0.25f, 0.5f);
}

/* ---------- class methods ---------- */
static void ko_draw_rect(id self, SEL _cmd, CGRect rect)
{
    (void)_cmd;
    CGContextRef ctx = (CGContextRef)objc_msgSend(self, sel_registerName("UIGraphicsGetCurrentContext"));
    if (!ctx)
        return;
    double m[6] = { 1, 0, 0, -1, 0, 0 };
    CGContextSetTextMatrix(ctx, m);
    ko_draw(ctx, rect);
}

static id ko_hit_test(id self, SEL _cmd, CGPoint p, id ev)
{
    (void)_cmd;
    (void)ev;
    if (!ko_sh.cfg.menu_open) {
        if (p.x >= 8 && p.x <= 62 && p.y >= 46 && p.y <= 86)
            return self;
        return nil;
    }
    if (p.x >= g_panel.origin.x && p.x <= g_panel.origin.x + g_panel.size.width &&
        p.y >= g_panel.origin.y && p.y <= g_panel.origin.y + g_panel.size.height)
        return self;
    return nil;
}

static CGPoint ko_touch_point(id touches, id view)
{
    id t = objc_msgSend(touches, sel_registerName("anyObject"));
    if (!t)
        return (CGPoint){ -1, -1 };
    return ((CGPoint (*)(id, SEL, id))objc_msgSend)(t, sel_registerName("locationInView:"), view);
}

static void ko_touches_began(id self, SEL _cmd, id touches)
{
    (void)_cmd;
    CGPoint p = ko_touch_point(touches, self);
    g_drag_header = 0;
    g_drag_row = -1;
    g_scrolling = 0;
    if (!ko_sh.cfg.menu_open)
        return;
    if (p.y < g_panel.origin.y + 30.f) {
        g_drag_header = 1;
        g_drag_off = p.y - g_panel.origin.y;
        return;
    }
    int count = 0;
    ko_row *rows = ko_rows(ko_sh.cfg.tab, &count);
    for (int i = 0; i < count; i++) {
        float y = ko_row_y(i);
        if (rows[i].kind == RK_SLIDER && p.y >= y - 20.f && p.y <= y + 10.f) {
            g_drag_row = i;
            break;
        }
    }
}

static void ko_touches_moved(id self, SEL _cmd, id touches)
{
    CGPoint p = ko_touch_point(touches, self);
    if (p.x < 0)
        return;
    if (g_drag_header) {
        g_panel.origin.y = p.y - g_drag_off;
        if (g_panel.origin.y < 24.f)
            g_panel.origin.y = 24.f;
        objc_msgSend(self, sel_registerName("setNeedsDisplay"));
        return;
    }
    if (g_drag_row >= 0) {
        int count = 0;
        ko_row *rows = ko_rows(ko_sh.cfg.tab, &count);
        ko_row *r = &rows[g_drag_row];
        float rx = g_panel.origin.x + g_panel.size.width - 96.f;
        float t = (p.x - rx) / 84.f;
        t = KO_MIN(1.f, KO_MAX(0.f, t));
        float lo = r->min > 0.f ? r->min : 0.f;
        float v = lo + t * (r->max - lo);
        if (r->step > 0.f)
            v = lo + (float)((int)((v - lo) / r->step + 0.5f)) * r->step;
        if (r->fv)
            *r->fv = v;
        else if (r->iv)
            *r->iv = (int)(v + 0.5f);
        objc_msgSend(self, sel_registerName("setNeedsDisplay"));
        return;
    }
    /* body drag scrolls */
    if (g_drag_row < 0 && !g_drag_header) {
        if (!g_scrolling) {
            g_scrolling = 1;
            g_scroll_last = p.y;
        }
        float maxs = KO_MAX(0.f, g_content_h - g_panel.size.height);
        g_scroll = KO_MIN(maxs, KO_MAX(0.f, g_scroll - (p.y - g_scroll_last)));
        g_scroll_last = p.y;
        objc_msgSend(self, sel_registerName("setNeedsDisplay"));
    }
}

static void ko_touches_ended(id self, SEL _cmd, id touches)
{
    (void)_cmd;
    g_drag_header = 0;
    g_drag_row = -1;
    g_scrolling = 0;
    if (!ko_sh.cfg.menu_open) {
        ko_sh.cfg.menu_open = 1;
        g_scroll = 0.f;
        return;
    }
    CGPoint p = ko_touch_point(touches, self);
    if (p.x < 0)
        return;

    /* header buttons */
    if (p.y >= g_panel.origin.y && p.y <= g_panel.origin.y + 30.f) {
        if (p.x >= g_panel.origin.x + g_panel.size.width - 36.f) {
            ko_sh.cfg.menu_open = 0;
            ko_cfg_save();
        }
        return;
    }
    /* tabs */
    if (p.y > g_panel.origin.y + 30.f && p.y <= g_panel.origin.y + 54.f) {
        float tw = (g_panel.size.width - 12.f) / 3.f;
        int t = (int)((p.x - g_panel.origin.x - 6.f) / tw);
        if (t >= 0 && t < 3) {
            ko_sh.cfg.tab = t;
            g_scroll = 0.f;
        }
        return;
    }

    int count = 0;
    ko_row *rows = ko_rows(ko_sh.cfg.tab, &count);
    for (int i = 0; i < count; i++) {
        float y = ko_row_y(i);
        if (p.y >= y - 18.f && p.y <= y + 10.f) {
            ko_row *r = &rows[i];
            if (r->kind == RK_TOGGLE && r->iv) {
                *r->iv = !*r->iv;
                ko_cfg_save();
            } else if (r->kind == RK_BUTTON) {
                if (r->iv && r->opts) {
                    int n = 0;
                    while (r->opts[n + 1])
                        n++;
                    *r->iv = (*r->iv + 1) % (n + 1);
                    ko_cfg_save();
                } else {
                    ko_act(r);
                }
            } else if (r->kind == RK_COLOR && r->col) {
                ko_cycle_color(r->col);
                ko_cfg_save();
            }
            break;
        }
    }
    objc_msgSend(self, sel_registerName("setNeedsDisplay"));
}

/* ---------- window bootstrap ---------- */
static id ko_first_scene(void)
{
    id app = objc_msgSend((id)objc_getClass("UIApplication"), sel_registerName("sharedApplication"));
    if (!app)
        return nil;
    id scenes = objc_msgSend(app, sel_registerName("connectedScenes"));
    if (!scenes)
        return nil;
    id arr = objc_msgSend(scenes, sel_registerName("allObjects"));
    if (!arr)
        return nil;
    id n = objc_msgSend(arr, sel_registerName("count"));
    if (!n || objc_msgSend(n, sel_registerName("unsignedIntegerValue")) == 0)
        return nil;
    return ((id (*)(id, SEL, unsigned long))objc_msgSend)(arr, sel_registerName("objectAtIndex:"), 0);
}

static id ko_game_window(void)
{
    id app = objc_msgSend((id)objc_getClass("UIApplication"), sel_registerName("sharedApplication"));
    if (!app)
        return nil;
    id key = objc_msgSend(app, sel_registerName("keyWindow"));
    if (key)
        return key;
    id windows = objc_msgSend(app, sel_registerName("windows"));
    if (!windows)
        return nil;
    id n = objc_msgSend(windows, sel_registerName("count"));
    if (!n || objc_msgSend(n, sel_registerName("unsignedIntegerValue")) == 0)
        return nil;
    return ((id (*)(id, SEL, unsigned long))objc_msgSend)(windows, sel_registerName("objectAtIndex:"), 0);
}

static void ko_build_window(void)
{
    if (g_built)
        return;
    id scene = ko_first_scene();
    id game = ko_game_window();
    if (!scene && !game)
        return;

    Class winClass = objc_getClass("UIWindow");
    if (scene)
        g_window = ((id (*)(id, SEL, id))objc_msgSend)(objc_msgSend((id)winClass, sel_registerName("alloc")),
                                                      sel_registerName("initWithWindowScene:"), scene);
    else
        g_window = ((id (*)(id, SEL, CGRect))objc_msgSend)(objc_msgSend((id)winClass, sel_registerName("alloc")),
                                                          sel_registerName("initWithFrame:"),
                                                          ((CGRect (*)(id, SEL))objc_msgSend)(game, sel_registerName("bounds")));
    if (!g_window)
        return;

    Class rootClass = objc_allocateClassPair(objc_getClass("UIView"), "KORootView", 0);
    if (!rootClass) {
        rootClass = objc_getClass("KORootView");
    } else {
        class_addMethod(rootClass, sel_registerName("drawRect:"), (IMP)ko_draw_rect, "v@:{CGRect={CGPoint=dd}{CGSize=dd}}");
        class_addMethod(rootClass, sel_registerName("hitTest:withEvent:"), (IMP)ko_hit_test, "@@:{CGPoint=dd}@");
        class_addMethod(rootClass, sel_registerName("touchesBegan:withEvent:"), (IMP)ko_touches_began, "v@:@");
        class_addMethod(rootClass, sel_registerName("touchesMoved:withEvent:"), (IMP)ko_touches_moved, "v@:@");
        class_addMethod(rootClass, sel_registerName("touchesEnded:withEvent:"), (IMP)ko_touches_ended, "v@:@");
        class_addMethod(rootClass, sel_registerName("touchesCancelled:withEvent:"), (IMP)ko_touches_ended, "v@:@");
        objc_registerClassPair(rootClass);
    }

    CGRect full = CGRectMake(0, 0, 1170, 2532);
    id screen = objc_msgSend((id)objc_getClass("UIScreen"), sel_registerName("mainScreen"));
    if (screen) {
        id boundsObj = objc_msgSend(screen, sel_registerName("bounds"));
        if (boundsObj)
            full = ((CGRect (*)(id, SEL))objc_msgSend)(boundsObj, sel_registerName("frame"));
    }
    g_root = objc_msgSend((id)rootClass, sel_registerName("alloc"));
    g_root = ((id (*)(id, SEL, CGRect))objc_msgSend)(g_root, sel_registerName("initWithFrame:"), full);
    if (!g_root)
        return;

    objc_msgSend(g_root, sel_registerName("setAutoresizingMask"), (id)18);
    objc_msgSend(g_root, sel_registerName("setOpaque"), (id)0);
    objc_msgSend(g_root, sel_registerName("setUserInteractionEnabled"), (id)1);
    objc_msgSend(g_root, sel_registerName("setMultipleTouchEnabled"), (id)1);

    Class vcClass = objc_allocateClassPair(objc_getClass("UIViewController"), "KOViewController", 0);
    if (!vcClass)
        vcClass = objc_getClass("KOViewController");
    else
        objc_registerClassPair(vcClass);
    id vc = objc_msgSend((id)vcClass, sel_registerName("alloc"));
    vc = objc_msgSend(vc, sel_registerName("init"));
    objc_msgSend(vc, sel_registerName("setView:"), g_root);

    objc_msgSend(g_window, sel_registerName("setRootViewController:"), vc);
    objc_msgSend(g_window, sel_registerName("setWindowLevel:"), (id)12);
    objc_msgSend(g_window, sel_registerName("setHidden:"), (id)0);

    g_built = 1;
    ko_set_log("overlay window ready");
}

static void ko_boot_ok(id self, SEL _cmd)
{
    (void)self;
    (void)_cmd;
    ko_boot_store(0);
}

static void ko_link_tick(id self, SEL _cmd, id link)
{
    static unsigned ticks;
    (void)_cmd;
    (void)link;
    if (!g_built)
        ko_build_window();
    if (++ticks == 40 && ko_sh.cfg.hook_on && !ko_sh.cfg.safe)
        ko_py_install_hook_async();
    if (g_built)
        objc_msgSend(self, sel_registerName("setNeedsDisplay"));
}

void ko_ui_start(void)
{
    memset(&ko_sh, 0, sizeof(ko_sh));
    ko_cfg_defaults();
    ko_cfg_load();
    ko_sh.cfg.py_state = 0;
    g_panel.origin.x = 12;
    g_panel.origin.y = 80;

    /* UIWindow の生成は display link 初回まで遅らせる（dyld 初期化中に UIKit を
       触ると環境によっては起動即クラッシュになるため） */

    Class linkClass = objc_allocateClassPair(objc_getClass("NSObject"), "KOLinkTarget", 0);
    if (!linkClass)
        linkClass = objc_getClass("KOLinkTarget");
    else {
        class_addMethod(linkClass, sel_registerName("koTick:"), (IMP)ko_link_tick, "v@:@");
        class_addMethod(linkClass, sel_registerName("koSetup"), (IMP)ko_setup, "v@:");
        class_addMethod(linkClass, sel_registerName("koBootOk"), (IMP)ko_boot_ok, "v@:");
        objc_registerClassPair(linkClass);
    }
    id target = objc_msgSend((id)linkClass, sel_registerName("alloc"));
    target = objc_msgSend(target, sel_registerName("init"));

    /* display link はメインランループが回ってから（0.6 秒後）生成する。
       dyld の初期化中に CADisplayLink / RunLoop を触ると abort することがある。 */
    objc_msgSend(target, sel_registerName("retain"));
    g_target = target;
    ((void (*)(id, SEL, SEL, id, double))objc_msgSend)(
        target, sel_registerName("performSelector:withObject:afterDelay:"),
        sel_registerName("koSetup"), nil, 0.6);
}

static void ko_setup(id self, SEL _cmd)
{
    (void)_cmd;
    if (g_link)
        return;

    g_link = ((id (*)(id, SEL, id, SEL))objc_msgSend)((id)objc_getClass("CADisplayLink"),
                                                      sel_registerName("displayLinkWithTarget:selector:"),
                                                      g_target, sel_registerName("koTick:"));
    if (!g_link)
        return;

    id loop = objc_msgSend((id)objc_getClass("NSRunLoop"), sel_registerName("mainRunLoop"));
    if (!loop)
        return;
    id mode = nil;
    const void *const *modeSym = (const void *const *)dlsym((void *)-2, "NSDefaultRunLoopMode");
    if (modeSym && *modeSym)
        mode = (id)*modeSym;
    if (!mode)
        mode = objc_msgSend(loop, sel_registerName("currentMode"));
    if (!mode) {
        objc_msgSend(g_link, sel_registerName("addToRunLoop:forMode:"), loop, loop);
        return;
    }
    objc_msgSend(g_link, sel_registerName("addToRunLoop:forMode:"), loop, mode);
    /* 15 秒生き残ったら起動成功とみなして watchdog を戻す */
    ((void (*)(id, SEL, SEL, id, double))objc_msgSend)(g_target, sel_registerName("performSelector:withObject:afterDelay:"), sel_registerName("koBootOk"), nil, 15.0);
}
