# -*- coding: utf-8 -*-
"""Knives Out overlay payload.

Runs inside the game interpreter.  Everything it learns goes into a struct
shared with the dylib (ctypes), the dylib paints it.  Discovery is heuristic on
purpose: the game script API is not public, so the payload probes for the usual
Messiah/NetEase shapes and falls back to engine reflection.
"""
import sys
import os
import math
import time
import glob
import ctypes
import random

MAX_ENT = 120
NAME_LEN = 24


class _Ent(ctypes.Structure):
    _fields_ = [
        ("wx", ctypes.c_float), ("wy", ctypes.c_float), ("wz", ctypes.c_float),
        ("bx", ctypes.c_float), ("by", ctypes.c_float), ("bz", ctypes.c_float),
        ("sx", ctypes.c_float), ("sy", ctypes.c_float),
        ("ex", ctypes.c_float), ("ey", ctypes.c_float),
        ("dist", ctypes.c_float), ("hp", ctypes.c_float),
        ("team", ctypes.c_int32), ("flags", ctypes.c_int32),
        ("name", ctypes.c_char * NAME_LEN),
    ]


class _Data(ctypes.Structure):
    _fields_ = [
        ("valid", ctypes.c_int32), ("ent_count", ctypes.c_int32),
        ("cam_mode", ctypes.c_int32),
        ("view_w", ctypes.c_float), ("view_h", ctypes.c_float),
        ("vp", ctypes.c_float * 16),
        ("has_local", ctypes.c_int32),
        ("lx", ctypes.c_float), ("ly", ctypes.c_float), ("lz", ctypes.c_float),
        ("yaw", ctypes.c_float), ("pitch", ctypes.c_float),
        ("ents", _Ent * MAX_ENT),
    ]


def _vec3():
    return ctypes.c_float * 3


class _Cfg(ctypes.Structure):
    _fields_ = [
        ("esp_on", ctypes.c_int32), ("esp_box", ctypes.c_int32),
        ("esp_fill", ctypes.c_int32), ("esp_name", ctypes.c_int32),
        ("esp_dist", ctypes.c_int32), ("esp_hp", ctypes.c_int32),
        ("esp_line", ctypes.c_int32), ("esp_skeleton", ctypes.c_int32),
        ("esp_items", ctypes.c_int32),
        ("esp_width", ctypes.c_float),
        ("col_enemy", _vec3()), ("col_friend", _vec3()), ("col_fill", _vec3()),
        ("col_name", _vec3()), ("col_line", _vec3()), ("col_hp", _vec3()),
        ("aim_on", ctypes.c_int32), ("aim_vis_only", ctypes.c_int32),
        ("aim_ignore_down", ctypes.c_int32), ("aim_bone", ctypes.c_int32),
        ("aim_priority", ctypes.c_int32),
        ("aim_fov", ctypes.c_float), ("aim_smooth", ctypes.c_float),
        ("aim_range", ctypes.c_float), ("aim_human", ctypes.c_float),
        ("aim_reaction", ctypes.c_float),
        ("menu_open", ctypes.c_int32), ("py_state", ctypes.c_int32),
        ("py_hz", ctypes.c_int32), ("dump_req", ctypes.c_int32),
        ("stealth", ctypes.c_int32), ("team_spoof", ctypes.c_int32),
        ("team_random", ctypes.c_int32), ("team_value", ctypes.c_int32),
        ("team_reroll", ctypes.c_int32),
        ("tab", ctypes.c_int32),
        ("hook_on", ctypes.c_int32),
        ("cloak_files", ctypes.c_int32),
        ("cloak_id", ctypes.c_int32),
        ("cloak_hash", ctypes.c_int32),
        ("trace", ctypes.c_int32),
        ("safe", ctypes.c_int32),
    ]


class _Shared(ctypes.Structure):
    _fields_ = [("data", _Data), ("cfg", _Cfg),
                ("log", ctypes.c_char * 1024), ("log_len", ctypes.c_int32)]


S = None
T0 = time.time()
_last_probe = 0.0
_api = {}
_dump_done = False


# --------------------------------------------------------------------------- #
# shared memory
# --------------------------------------------------------------------------- #
def _attach():
    global S
    exe = sys.executable or ""
    base = os.path.dirname(exe)
    cands = [
        os.path.join(base, "Frameworks", "KnivesOverlay.framework", "KnivesOverlay.dylib"),
        os.path.join(base, "Frameworks", "KnivesOverlay.dylib"),
    ]
    try:
        cands += glob.glob("/var/containers/Bundle/Application/*/Game.app/Frameworks/KnivesOverlay.framework/KnivesOverlay.dylib")
        cands += glob.glob(os.path.join(os.getcwd(), "Frameworks", "KnivesOverlay.framework", "KnivesOverlay.dylib"))
        cands += glob.glob(os.path.join(os.getcwd(), "Frameworks", "KnivesOverlay.dylib"))
    except Exception:
        pass
    for path in cands:
        try:
            lib = ctypes.CDLL(path)
            S = _Shared.in_dll(lib, "ko_sh")
            return True
        except Exception:
            continue
    return False


def _log(msg):
    if S is None:
        return
    try:
        b = str(msg)[:900].encode("utf-8", "replace") + b"\x00"
        ctypes.memmove(ctypes.addressof(S) + _Shared.log.offset, b, len(b))
        S.log_len = len(b) - 1
    except Exception:
        pass


# --------------------------------------------------------------------------- #
# small helpers over foreign objects
# --------------------------------------------------------------------------- #
def _get(obj, *names):
    for n in names:
        try:
            v = getattr(obj, n)
        except Exception:
            continue
        if callable(v):
            try:
                v = v()
            except Exception:
                continue
        if v is not None:
            return v
    return None


def _num(v, default=None):
    if v is None:
        return default
    try:
        if isinstance(v, (tuple, list)) and v:
            v = v[0]
        return float(v)
    except Exception:
        try:
            return float(getattr(v, "x", default))
        except Exception:
            return default


def _vec(obj):
    """Return (x, y, z) from a position-ish object or sequence."""
    if obj is None:
        return None
    try:
        if isinstance(obj, (tuple, list)) and len(obj) >= 3:
            return (float(obj[0]), float(obj[1]), float(obj[2]))
    except Exception:
        return None
    if hasattr(obj, "x") and hasattr(obj, "y"):
        try:
            return (float(obj.x), float(obj.y), float(getattr(obj, "z", 0.0)))
        except Exception:
            return None
    for name in ("position", "pos", "worldPos", "world_pos", "worldPosition",
                 "location", "loc", "coord", "translation", "Position", "GetPosition",
                 "getPosition", "get_position", "GetPos", "get_pos"):
        try:
            v = getattr(obj, name)
        except Exception:
            continue
        if callable(v):
            try:
                v = v()
            except Exception:
                continue
        got = _vec(v) if not hasattr(v, "x") else None
        if got:
            return got
        if hasattr(v, "x"):
            try:
                return (float(v.x), float(getattr(v, "y", 0.0)), float(getattr(v, "z", 0.0)))
            except Exception:
                pass
        if hasattr(v, "translation"):
            try:
                t = v.translation
                return (float(t.x), float(t.y), float(t.z))
            except Exception:
                pass
    tr = None
    try:
        tr = getattr(obj, "transform")
    except Exception:
        pass
    if tr is not None:
        for name in ("position", "translation", "pos"):
            try:
                v = getattr(tr, name)
                return (float(v.x), float(v.y), float(v.z))
            except Exception:
                continue
    return None


def _dict_or_list(v):
    if isinstance(v, dict):
        return list(v.values())
    if isinstance(v, (list, tuple, set)):
        return list(v)
    try:
        if v is not None and hasattr(v, "__iter__") and not hasattr(v, "__len__"):
            return list(v)[:400]
        if v is not None and hasattr(v, "__len__") and hasattr(v, "__getitem__"):
            return [v[i] for i in range(min(len(v), 400))]
    except Exception:
        pass
    return None


# --------------------------------------------------------------------------- #
# discovery
# --------------------------------------------------------------------------- #
PLAYER_HINTS = ("all_player", "allplayer", "all_role", "getallplayer", "getallrole",
                "player_list", "playerlist", "role_list", "rolelist", "all_soldier",
                "getplayers", "getallhero", "all_hero", "soldier", "monster",
                "allactor", "all_actor", "allentities", "all_entities", "getallentities")
LOCAL_HINTS = ("mainplayer", "main_player", "localplayer", "local_player", "myplayer",
               "my_player", "selfplayer", "hero", "controlrole", "control_role")
CAM_HINTS = ("world_to_screen", "worldtoscreen", "worldtoscr", "w2s", "world2screen",
             "get_screen_pos", "getscreenpos", "world_to_screen_pos")
ROT_HINTS = ("rotate", "set_yaw", "setyaw", "set_pitch", "setpitch", "aim_at", "aimat",
             "look_at", "lookat", "set_rotation", "setrotation")


def _names_of(mod):
    try:
        return list(mod.keys())
    except Exception:
        return []


def _scan():
    """Probe the loaded script namespaces for player collections and camera."""
    global _api
    api = {"coll": None, "coll_name": None, "local": None, "cam": None,
           "w2s": None, "rot": None, "mat": None, "cam_obj": None}
    modules = []
    try:
        for name, mod in list(sys.modules.items()):
            d = getattr(mod, "__dict__", None)
            if isinstance(d, dict) and len(d):
                modules.append((name, d))
    except Exception:
        pass

    mgr_re = ("map", "world", "scene", "manager", "mgr", "game", "match", "room")
    for modname, d in modules:
        low_mod = modname.lower()
        for key in list(d.keys()):
            if not isinstance(key, str):
                continue
            low = key.lower()
            val = d.get(key)
            if val is None:
                continue

            # camera-ish namespace
            if ("cam" in low_mod or "camera" in low) and api["cam_obj"] is None:
                if hasattr(val, "yaw") or hasattr(val, "pitch") or hasattr(val, "position"):
                    api["cam_obj"] = val

            if "world_to_screen" in low or "worldtoscreen" in low or low == "w2s":
                if callable(val):
                    api["w2s"] = val

            if any(h in low for h in LOCAL_HINTS) and api["local"] is None:
                cand = val
                if callable(cand):
                    try:
                        cand = cand()
                    except Exception:
                        cand = None
                if cand is not None and _vec(_get(cand, "position", "pos")) is not None:
                    api["local"] = cand

            # descend one level into manager-ish objects (Game.Map etc.)
            if any(h in low for m in (0,) for h in mgr_re) or any(h in low_mod for h in mgr_re):
                try:
                    names = dir(val)
                except Exception:
                    names = []
                for sub in names:
                    lowsub = sub.lower()
                    if any(h in lowsub for h in PLAYER_HINTS) and api["coll"] is None:
                        fn = getattr(val, sub, None)
                        if not callable(fn):
                            continue
                        try:
                            items = _dict_or_list(fn())
                        except Exception:
                            items = None
                        if items:
                            for it in items[:4]:
                                if it is not None and _vec(it) is not None:
                                    api["coll"] = fn
                                    api["coll_name"] = modname + "." + key + "." + sub
                                    break
                    if api["cam_obj"] is None and lowsub in ("camera", "main_camera", "cam"):
                        try:
                            c = getattr(val, sub, None)
                            if c is not None and (hasattr(c, "yaw") or hasattr(c, "position")):
                                api["cam_obj"] = c
                        except Exception:
                            pass

            if any(h in low for h in PLAYER_HINTS):
                seq = val
                if callable(seq):
                    try:
                        seq = seq()
                    except Exception:
                        seq = None
                items = _dict_or_list(seq)
                if items and len(items) >= 1:
                    for it in items[:4]:
                        if it is not None and _vec(it) is not None:
                            api["coll"] = seq
                            api["coll_name"] = modname + "." + key
                            break

            if api["rot"] is None and any(h in low for h in ROT_HINTS) and callable(val):
                api["rot"] = val

            if api["mat"] is None and ("view_project" in low or "viewproj" in low or
                                       "view_proj" in low or low == "viewmatrix"):
                m = _dict_or_list(val)
                if m and len(m) >= 16:
                    api["mat"] = val

    if api["coll"] is not None and api["local"] is None:
        try:
            for it in (_dict_or_list(api["coll"]()) or [])[:24]:
                if it is None:
                    continue
                if _get(it, "is_main", "is_local", "ismain", "isMainPlayer", "is_main_player"):
                    api["local"] = it
                    break
        except Exception:
            pass

    if api["coll"] is not None:
        _api = api
    return api["coll"] is not None


def _coll_items(coll):
    items = coll
    if callable(items):
        try:
            items = items()
        except Exception:
            return []
    return _dict_or_list(items) or []


# --------------------------------------------------------------------------- #
# camera
# --------------------------------------------------------------------------- #
class Cam(object):
    __slots__ = ("pos", "yaw", "pitch", "fov", "obj")


def _camera():
    cam = Cam()
    cam.pos = None
    cam.yaw = None
    cam.pitch = None
    cam.fov = 70.0
    cam.obj = _api.get("cam_obj")

    local = _api.get("local")
    src = cam.obj
    if src is None and local is not None:
        for n in ("camera", "Camera", "main_camera", "cam"):
            try:
                c = getattr(local, n)
                if callable(c):
                    c = c()
                if c is not None:
                    src = c
                    cam.obj = c
                    break
            except Exception:
                continue
    if src is None:
        return cam

    if _api.get("rot") is None:
        try:
            for name in dir(src):
                low = name.lower()
                if not ("rotate" in low or low in ("set_yaw", "setyaw", "set_pitch",
                                                  "setpitch", "aim_at", "aimat", "look_at",
                                                  "lookat", "set_rotation", "setrotation")):
                    continue
                fn = getattr(src, name, None)
                if callable(fn):
                    _api["rot"] = fn
                    break
        except Exception:
            pass

    cam.pos = _vec(_get(src, "position", "pos", "world_position", "eye"))
    cam.yaw = _num(_get(src, "yaw", "Yaw", "get_yaw"), None)
    cam.pitch = _num(_get(src, "pitch", "Pitch", "get_pitch"), None)
    fov = _num(_get(src, "fov", "Fov", "field_of_view"), None)
    if fov and 20.0 < fov < 140.0:
        cam.fov = fov
    return cam


def _project(cam, p, w, h):
    """Very rough pinhole projection from yaw/pitch.  Only a fallback."""
    if cam.pos is None or cam.yaw is None:
        return None
    dx = p[0] - cam.pos[0]
    dy = p[1] - cam.pos[1]
    dz = p[2] - cam.pos[2]
    yaw = math.radians(cam.yaw)
    pitch = math.radians(cam.pitch or 0.0)
    cy, sy = math.cos(yaw), math.sin(yaw)
    cp, sp = math.cos(pitch), math.sin(pitch)
    x = cy * dx - sy * dz
    z = sy * dx + cy * dz
    y = cp * dy - sp * z
    z = sp * dy + cp * z
    if z <= 0.35:
        return None
    f = (h * 0.5) / math.tan(math.radians(cam.fov) * 0.5)
    return (w * 0.5 + (x * f) / z, h * 0.5 - (y * f) / z)


def _screen(cam, p, w, h):
    """Prefer a real world-to-screen from the game, fall back to projection."""
    fn = _api.get("w2s")
    if fn is not None:
        for call in ((fn, cam.obj, p) if cam.obj is not None else None,
                     (fn, p), (fn, p[0], p[1], p[2])):
            if call is None:
                continue
            try:
                r = call[0](*call[1:])
            except Exception:
                continue
            got = r if isinstance(r, (tuple, list)) else None
            if got is not None and len(got) >= 2:
                try:
                    return (float(got[0]), float(got[1]))
                except Exception:
                    pass
            if hasattr(r, "x"):
                try:
                    return (float(r.x), float(r.y))
                except Exception:
                    pass
    return _project(cam, p, w, h)


def _apply_aim(cam, dyaw, dpitch):
    rot = _api.get("rot")
    if rot is None:
        return False
    try:
        rot(dyaw, dpitch)
        return True
    except TypeError:
        pass
    except Exception:
        return False
    try:
        rot(cam.obj, dyaw, dpitch)
        return True
    except Exception:
        return False


# --------------------------------------------------------------------------- #
# aimbot
# --------------------------------------------------------------------------- #
_last_target = None
_last_switch = 0.0


def _aim(cam, d, n, w, h):
    """Pick a target honoring bone/priority and move the camera a bit."""
    global _last_target, _last_switch

    now = time.time()
    if S.cfg.aim_reaction > 0.0 and len(_last_target or "") and now - _last_switch < S.cfg.aim_reaction / 1000.0:
        target = None
        for i in range(n):
            e = d.ents[i]
            if "%d:%d" % (e.wx * 10, e.wz * 10) == _last_target:
                target = e
                break
        if target is None:
            _last_target = None
            return
    else:
        cx, cy = w * 0.5, h * 0.5
        target = None
        best = 1e18
        for i in range(n):
            e = d.ents[i]
            if e.team == 1:
                continue
            if S.cfg.aim_bone == 2:
                bx, by = e.ex, e.ey
            elif S.cfg.aim_bone == 1:
                bx, by = e.sx, e.sy + (e.ey - e.sy) * 0.35
            else:
                bx, by = e.sx, e.sy
            dd = math.sqrt((bx - cx) ** 2 + (by - cy) ** 2)
            if dd > S.cfg.aim_fov:
                continue
            if S.cfg.aim_priority == 1:
                score = e.dist
            elif S.cfg.aim_priority == 2:
                score = e.hp * 10000.0 + dd
            else:
                score = dd
            if score < best:
                best = score
                target = e
        if target is None:
            _last_target = None
            return
        key = "%d:%d" % (target.wx * 10, target.wz * 10)
        if key != _last_target:
            _last_target = key
            _last_switch = now

    if S.cfg.aim_bone == 2:
        tx, ty = target.ex, target.ey
    elif S.cfg.aim_bone == 1:
        tx, ty = target.sx, target.sy + (target.ey - target.sy) * 0.35
    else:
        tx, ty = target.sx, target.sy

    cx, cy = w * 0.5, h * 0.5
    f = h * 0.5 / math.tan(math.radians(cam.fov) * 0.5)
    dyaw = math.degrees(math.atan2(tx - cx, f))
    dpitch = -math.degrees(math.atan2(ty - cy, f))

    k = 1.0 / max(1.0, S.cfg.aim_smooth)
    if S.cfg.aim_human > 0.0:
        k *= 0.7 + random.random() * 0.6
        j = S.cfg.aim_human * 0.5
        dyaw += (random.random() * 2.0 - 1.0) * j
        dpitch += (random.random() * 2.0 - 1.0) * j

    _apply_aim(cam, dyaw * k, dpitch * k)


# --------------------------------------------------------------------------- #
# team id spoofing
# --------------------------------------------------------------------------- #
TEAM_ATTRS = ("team_id", "teamId", "teamID", "team", "camp_id", "camp", "campId",
              "group", "force", "side")
_spoof_objs = []
_spoof_next = 0.0
_spoof_hits = -1
_real_team = None


def _team_spoof():
    """Write a fake team id onto our own player and any team-ish global."""
    global _spoof_next, _spoof_hits

    if S.cfg.team_reroll:
        S.cfg.team_reroll = 0
        S.cfg.team_value = random.randint(1, 99)

    if not S.cfg.team_spoof:
        return
    now = time.time()
    if now < _spoof_next:
        return
    _spoof_next = now + 0.25

    if S.cfg.team_random and random.random() < 0.15:
        S.cfg.team_value = S.cfg.team_value % 99 + 1 if random.random() < 0.5 else random.randint(1, 99)

    val = int(S.cfg.team_value)

    targets = []
    local = _api.get("local")
    if local is not None:
        targets.append(local)
    global _real_team
    if _real_team is None and local is not None:
        t = _num(_get(local, *TEAM_ATTRS), None)
        if t is not None:
            _real_team = t
    if not _spoof_objs:
        for name, mod in list(sys.modules.items()):
            d = getattr(mod, "__dict__", None)
            if not isinstance(d, dict):
                continue
            for key in list(d.keys()):
                if not isinstance(key, str):
                    continue
                low = key.lower()
                if not any(t in low for t in ("map", "match", "game", "scene", "world", "player")):
                    continue
                v = d.get(key)
                if v is None or isinstance(v, (int, float, str, dict, list, tuple)):
                    continue
                _spoof_objs.append(v)
                if len(_spoof_objs) > 24:
                    break
    targets += _spoof_objs

    hits = 0
    seen = 0
    for obj in targets[:28]:
        for attr in TEAM_ATTRS:
            try:
                cur = getattr(obj, attr)
            except Exception:
                continue
            seen += 1
            if int(cur) == val:
                hits += 1
                continue
            try:
                setattr(obj, attr, val)
                hits += 1
            except Exception:
                pass
    if hits != _spoof_hits:
        _spoof_hits = hits
        _log("team spoof %d/%d attrs -> %d" % (hits, seen, val))


# --------------------------------------------------------------------------- #
# dump
# --------------------------------------------------------------------------- #
def _dump():
    global _dump_done
    path = os.path.join(os.path.dirname(sys.executable or "/tmp"), "..", "Documents", "kodump.txt")
    try:
        path = os.path.normpath(path)
        with open(path, "w") as f:
            f.write("python %s\n" % sys.version)
            f.write("modules %d\n" % len(sys.modules))
            for name, mod in sorted(list(sys.modules.items())):
                d = getattr(mod, "__dict__", None)
                if not isinstance(d, dict):
                    continue
                keys = [k for k in d.keys() if isinstance(k, str) and not k.startswith("__")]
                if keys:
                    f.write("MOD %s: %s\n" % (name, ", ".join(sorted(keys)[:120])))
            f.write("API %r\n" % ({k: str(v) for k, v in _api.items()},))
        _dump_done = True
        _log("dump -> %s" % path)
    except Exception as e:
        _log("dump failed %r" % (e,))


# --------------------------------------------------------------------------- #
# main tick
# --------------------------------------------------------------------------- #
def _tick():
    global _last_probe, _real_team
    if S is None:
        if not _attach():
            return

    now = time.time()
    if not _api.get("coll") and now - _last_probe > 2.0:
        _last_probe = now
        try:
            _scan()
        except Exception as e:
            _log("scan %r" % (e,))

    try:
        _team_spoof()
    except Exception as e:
        _log("spoof %r" % (e,))

    if S.cfg.dump_req:
        S.cfg.dump_req = 0
        if not _dump_done:
            _dump()

    coll = _api.get("coll")
    d = S.data
    d.valid = 0
    if coll is None:
        return

    try:
        items = _coll_items(coll)
    except Exception:
        return
    if not items:
        return

    cam = _camera()
    w = d.view_w or 1170.0
    h = d.view_h or 2532.0

    d.cam_mode = 1
    d.has_local = 1 if _api.get("local") is not None else 0
    if cam.pos is not None:
        d.lx, d.ly, d.lz = cam.pos
    if cam.yaw is not None:
        d.yaw = cam.yaw
    if cam.pitch is not None:
        d.pitch = cam.pitch

    local = _api.get("local")
    my_team = _real_team
    if my_team is None and local is not None:
        my_team = _num(_get(local, "team", "team_id", "camp", "camp_id", "force"), None)
        if my_team is not None:
            _real_team = my_team

    out = []
    for ent in items:
        if ent is None or ent is local:
            continue
        try:
            head = _vec(ent)
            if not head:
                continue
            feet = _vec(_get(ent, "feet", "foot", "ground_pos")) or (
                head[0], head[1] - 1.7, head[2])
            hp = _num(_get(ent, "hp", "health", "cur_hp", "blood"), 1.0)
            if hp is not None and hp > 1.5:
                hp = hp / (_num(_get(ent, "max_hp", "maxhp", "max_health"), 100.0) or 100.0)
            team = _num(_get(ent, "team", "team_id", "camp", "camp_id", "force"), None)
            name = _get(ent, "name", "nick", "nickname", "role_name", "display_name") or ""
            alive = _get(ent, "is_alive", "alive", "Alive")
            dead = _get(ent, "is_dead", "dead", "isDead", "is_die")
            down = _get(ent, "is_knocked", "knocked", "is_down", "down", "isDown")
            vis = _get(ent, "is_visible", "visible", "in_view")
            if S.cfg.aim_ignore_down and down:
                continue
            if alive is False or dead is True or (hp is not None and hp <= 0.001):
                continue
            if S.cfg.aim_vis_only and vis is False:
                continue

            sph = _screen(cam, head, w, h)
            spf = _screen(cam, feet, w, h)
            if not sph or not spf:
                continue
            dist = math.sqrt(sum((head[i] - cam.pos[i]) ** 2 for i in range(3))) if cam.pos else 0.0
            if S.cfg.aim_range and dist > S.cfg.aim_range:
                continue
            kind = 0
            if team is not None and my_team is not None:
                kind = 1 if int(team) == int(my_team) else 2
            out.append((dist, head, feet, sph, spf, hp, team, name, kind, vis))
        except Exception:
            continue

    out.sort(key=lambda e: e[0])
    n = min(len(out), MAX_ENT)
    for i in range(n):
        dist, head, feet, sph, spf, hp, team, name, kind, vis = out[i]
        e = d.ents[i]
        e.wx, e.wy, e.wz = head
        e.bx, e.by, e.bz = feet
        e.sx, e.sy = sph
        e.ex, e.ey = spf
        e.dist = dist
        e.hp = float(hp) if hp is not None else -1.0
        e.team = 2 if kind == 2 else (1 if kind == 1 else 0)
        e.flags = 1 | (2 if vis is False else 0)
        try:
            e.name = str(name)[:NAME_LEN - 1].encode("utf-8", "replace")
        except Exception:
            e.name = b""
    d.ent_count = n
    d.valid = 1

    # ---- aimbot -----------------------------------------------------------
    if S.cfg.aim_on and n and cam.yaw is not None:
        _aim(cam, d, n, w, h)


def __ko_tick():
    try:
        _tick()
    except Exception as e:
        _log("tick %r" % (e,))


try:
    _attach()
except Exception:
    pass
