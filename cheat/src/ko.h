/* ko.h - shared declarations for the Knives Out overlay dylib */
#ifndef KO_H
#define KO_H

#include "df.h"

#define KO_MAX_ENT 120
#define KO_NAME_LEN 24
#define KO_LOG_LEN 1024

enum {
    KO_KIND_NONE = 0,
    KO_KIND_ENEMY = 1,
    KO_KIND_TEAM = 2,
    KO_KIND_SELF = 3,
};

enum {
    KO_TEAM_UNKNOWN = 0,
    KO_TEAM_FRIEND = 1,
    KO_TEAM_ENEMY = 2,
};

/* one entity as published by the python payload */
typedef struct {
    float wx, wy, wz;   /* head world position */
    float bx, by, bz;   /* feet world position */
    float sx, sy;       /* head screen point (camMode==1) */
    float ex, ey;       /* feet screen point (camMode==1) */
    float dist;
    float hp;           /* 0..1 */
    int32_t team;       /* KO_TEAM_* */
    int32_t flags;      /* bit0 alive, bit1 knocked, bit2 visible */
    char name[KO_NAME_LEN];
} ko_ent_t;

typedef struct {
    /* published by python, read by renderer */
    int32_t valid;
    int32_t ent_count;
    int32_t cam_mode;   /* 0 = world matrix, 1 = screen points */
    float view_w, view_h;
    float vp[16];       /* row major view*projection (cam_mode 0) */
    int32_t has_local;
    float lx, ly, lz;
    float yaw, pitch;
    ko_ent_t ents[KO_MAX_ENT];
} ko_data_t;

typedef struct {
    /* esp */
    int32_t esp_on;
    int32_t esp_box;
    int32_t esp_fill;
    int32_t esp_name;
    int32_t esp_dist;
    int32_t esp_hp;
    int32_t esp_line;
    int32_t esp_skeleton;
    int32_t esp_items;
    float esp_width;        /* box width factor 0.15 - 1.20 */
    float col_enemy[3];
    float col_friend[3];
    float col_fill[3];
    float col_name[3];
    float col_line[3];
    float col_hp[3];
    /* aimbot */
    int32_t aim_on;
    int32_t aim_vis_only;
    int32_t aim_ignore_down;
    int32_t aim_bone;       /* 0 head, 1 chest, 2 feet */
    int32_t aim_priority;   /* 0 crosshair, 1 distance, 2 lowest hp */
    float aim_fov;
    float aim_smooth;       /* higher = slower */
    float aim_range;
    float aim_human;        /* humanize jitter in degrees */
    float aim_reaction;     /* reaction delay in ms on target switch */
    /* misc */
    int32_t menu_open;
    int32_t py_state;       /* 0 idle, 1 running, 2 error */
    int32_t py_hz;
    int32_t dump_req;
    int32_t stealth;
    int32_t team_spoof;
    int32_t team_random;
    int32_t team_value;
    int32_t team_reroll;
    /* ui */
    int32_t tab;
    int32_t hook_on;
    int32_t cloak_files;
    int32_t cloak_id;
    int32_t cloak_hash;
    int32_t trace;
    int32_t safe;
} ko_cfg_t;

typedef struct {
    ko_data_t data;
    ko_cfg_t cfg;
    char log[KO_LOG_LEN];
    int32_t log_len;
} ko_shared_t;

extern ko_shared_t ko_sh;

/* ui.c */
void ko_ui_start(void);
void ko_set_log(const char *fmt, ...);

/* cloak.c */
void ko_cloak_install(void);
void ko_cloak_note_patch(void *addr, const uint8_t *orig, uint32_t len);

/* py.c */
void ko_py_install_hook(void);
void ko_py_install_hook_async(void);
int ko_py_status(void);
int ko_py_ticks_count(void);
void ko_py_on_frame(void *tstate, void *frame, int throwflag);
const char *ko_payload_boot(void);

#endif
