r"""
R9 PIE 自动重随机注册脚本 v3（真·三层版：每次按 Play 在【各层内】重新摆位）

用法（Output Log 切 Python 模式，先停 PIE）：
  import runpy; runpy.run_path(r"D:\搜打撤\UE5_主角与物资_落地包\tools\r9_pie_auto_randomize.py")

v3 = v2.7 基础上按用户拍板「真·三层都要摆」改造：
  - 上层 C1~C3 + G1~G4：在 PlayerStart 周围 z=6268 平地随机
  - 中层 C4~C6 + G5~G7：在 Cube 地板中心 z=-3662 平地随机
  - 下层 C7~C8 + G8~G10：在 Cube3 地板中心 z=-20762 平地随机
  - 合计 8 箱 + 10 物资；光柱 Pole/Ball 1~8 按 C1~C8 配对跟随，开箱灭灯
  - 每层各自射线过滤同层平地 + 最小间距 + 洗牌；层间不混

原理同 v2：注册 Slate 帧回调，检测 PIE 进入后等 15 帧，在【游戏世界】移动已有
actor 到新点位（不用 spawn：UE5.8 Python 无 begin_deferred_spawn）。
PIE 结束改动自动丢弃、不污染关卡。前提：关卡里已摆好 8 箱+10 物资+红光（先跑 r9_auto_place.py v10）。

⚠️ 只在编辑器 PIE 有效，打包后需 C++ GameMode（方案 B）。
重注册：重复跑本脚本会先注销旧回调，不会堆叠。
"""
import unreal
import random
import math
import builtins

EL = unreal.EditorLevelLibrary
EAL = unreal.EditorAssetLibrary
SL = unreal.SystemLibrary
GS = unreal.GameplayStatics
LOG = "[R9_PIE]"
random.seed()

# ===== 三层配置（与 r9_auto_place.py v10 保持一致）=====
LAYERS = [
    {"key": "upper", "name": "外围", "use_ps": True,  "cx": -20000.0, "cy": 3400.0, "gz": 6268.0,
     "rings": (40, 90, 140, 190, 240), "angles": 16, "boxes": 3, "items": 4},
    {"key": "middle", "name": "核心", "use_ps": False, "cx": 1800.0, "cy": 3400.0, "gz": -3662.0,
     "rings": (40, 90, 140), "angles": 16, "boxes": 3, "items": 3},
    {"key": "lower", "name": "深处", "use_ps": False, "cx": 2900.0, "cy": 3400.0, "gz": -20762.0,
     "rings": (40, 90, 140), "angles": 16, "boxes": 2, "items": 3},
]
MIN_GAP_CM = 350.0
POLE_HEIGHT_CM = 4000.0
BALL_Z_OFFSET = 4050.0
BEACON_PREFIX = "R9_Beacon"

# label -> 层索引映射（由摆位脚本连续编号确定）
def box_layer(i):    # i = C 编号-1 (0..7)
    if i < 3: return 0
    if i < 6: return 1
    return 2


def item_layer(i):   # i = G 编号-1 (0..9)
    if i < 4: return 0
    if i < 7: return 1
    return 2


def log(msg):
    unreal.log(LOG + " " + str(msg))


def warn(msg):
    unreal.log_warning(LOG + " WARN " + str(msg))


def diag():
    checks = {
        "get_pie_world": hasattr(EL, "get_game_world") or hasattr(EL, "get_pie_worlds"),
        "get_all_actors": hasattr(GS, "get_all_actors_of_class"),
        "set_actor_location": hasattr(unreal.Actor, "set_actor_location"),
        "register_tick": hasattr(unreal, "register_slate_post_tick_callback"),
    }
    for k, v in checks.items():
        log("API %s = %s" % (k, v))


def get_pie_world():
    try:
        w = EL.get_game_world()
        if w:
            return w
    except Exception:
        pass
    try:
        ws = EL.get_pie_worlds(False)
        if ws:
            return ws[0]
    except Exception:
        pass
    return None


def actors_of(world, cls):
    try:
        return list(GS.get_all_actors_of_class(world, cls))
    except Exception as e:
        warn("get_all_actors_of_class failed: %s" % e)
        return []


def trace_ground(world, x, y, z_ref, up=500.0, down=3000.0):
    try:
        res = SL.line_trace_single(
            world,
            unreal.Vector(x, y, z_ref + up), unreal.Vector(x, y, z_ref - down),
            unreal.TraceTypeQuery.TRACE_TYPE_QUERY1,
            False, [], unreal.DrawDebugTrace.NONE, True)
        if res is None:
            return None
        d = res.to_dict()
        if not d.get("blocking_hit", False):
            return None
        n = d.get("impact_normal")
        nz = float(n.z) if n is not None else 0.0
        if nz < 0.8:
            return None
        p = d.get("impact_point")
        return float(p.z) if p is not None else None
    except Exception as e:
        warn("trace failed: %s" % e)
        return None


def sample_layer(world, layer, need, ps_xy=None):
    cx, cy, gz = layer["cx"], layer["cy"], layer["gz"]
    if layer.get("use_ps") and ps_xy:
        cx, cy = ps_xy
    rings = layer["rings"]
    angles = layer["angles"]
    log("  sample LAYER %s center=(%.0f,%.0f) gz=%.0f need=%d" %
        (layer["name"], cx, cy, gz, need))
    candidates = []
    step = 360.0 / angles
    for ri, radius_m in enumerate(rings):
        radius = float(radius_m * 100)
        for k in range(angles):
            ang = math.radians(k * step + ri * (step / 2.0))
            x = cx + math.cos(ang) * radius
            y = cy + math.sin(ang) * radius
            z = trace_ground(world, x, y, gz, up=500.0, down=3000.0)
            candidates.append((x, y, z))
    good = [c for c in candidates if c[2] is not None and abs(c[2] - gz) < 60.0]
    spaced = []
    for x, y, z in good:
        if all((x - sx) ** 2 + (y - sy) ** 2 >= MIN_GAP_CM ** 2 for sx, sy, _ in spaced):
            spaced.append((x, y, z))
    spots = list(spaced)
    random.shuffle(spots)
    for c in good:
        if len(spots) >= need:
            break
        if c not in spots:
            spots.append(c)
    while len(spots) < need and candidates:
        best = max(candidates, key=lambda c: min(
            ((c[0] - sx) ** 2 + (c[1] - sy) ** 2) for sx, sy, _ in spots) if spots else 0)
        candidates.remove(best)
        spots.append((best[0], best[1], gz))
    random.shuffle(spots)
    log("    flat %d/%d using %d" % (len(good), len(candidates) + len(good), min(need, len(spots))))
    return spots[:need]


def ensure_movable(actor):
    """设组件 Mobility=Movable。⚠️ 绝不改碰撞（v2.5 曾误伤按 E）。"""
    if actor is None:
        return
    try:
        comps = []
        root = getattr(actor, "root_component", None)
        if root is not None:
            comps.append(root)
        comps.extend(actor.get_components_by_class(unreal.StaticMeshComponent))
        for c in comps:
            try:
                c.set_mobility(unreal.ComponentMobility.MOVABLE)
            except Exception:
                pass
    except Exception:
        pass


def move_to(actor, x, y, z):
    try:
        ensure_movable(actor)
        actor.set_actor_location(unreal.Vector(x, y, z), False, True)  # teleport=True
        return True
    except Exception as e:
        warn("set location failed: %s" % e)
        return False


def label_num(actor):
    lab = actor.get_actor_label()
    digits = "".join(ch for ch in lab if ch.isdigit())
    return int(digits) if digits else 0


def randomize(world):
    log("=== PIE auto randomize v3 (3 LAYERS) START ===")
    ps_xy = None
    for a in actors_of(world, unreal.PlayerStart):
        l = a.get_actor_location()
        ps_xy = (l.x, l.y)
        log("PlayerStart: (%.0f, %.0f)" % (l.x, l.y))
        break

    # 遍历全部 Actor，按类名/标签归类（PIE 里 get_all_actors_of_class 对蓝图匹配不到）
    boxes, items = [], []
    poles, balls = [], []
    loot_classes = {}
    for a in actors_of(world, unreal.Actor):
        try:
            cn = a.get_class().get_name()
        except Exception:
            cn = ""
        try:
            lab = a.get_actor_label()
        except Exception:
            lab = ""
        if "Loot" in cn:
            loot_classes[cn] = loot_classes.get(cn, 0) + 1
        if "BP_LootContainer" in cn:
            boxes.append(a)
        elif "BP_LootItem" in cn:
            items.append(a)
        if lab.startswith(BEACON_PREFIX):
            if "_Pole" in lab:
                poles.append(a)
            elif "_Ball" in lab:
                balls.append(a)
    log("class scan: %s" % loot_classes)
    boxes.sort(key=lambda a: a.get_actor_label())
    items.sort(key=lambda a: a.get_actor_label())
    poles.sort(key=lambda a: a.get_actor_label())
    balls.sort(key=lambda a: a.get_actor_label())
    log("found %d boxes / %d items / %d poles / %d balls" %
        (len(boxes), len(items), len(poles), len(balls)))

    if not boxes and not items:
        warn("no loot actors in PIE world - run r9_auto_place.py v10 first")
        return

    # 每层先采样好该层需要的点位（箱+物资）
    layer_spots = {}
    for li, layer in enumerate(LAYERS):
        layer_spots[li] = sample_layer(world, layer, layer["boxes"] + layer["items"], ps_xy)
    # 每层内部用一个游标分配
    cursors = {li: 0 for li in range(len(LAYERS))}

    nb = ni = 0
    for i, a in enumerate(boxes):
        li = box_layer(i)
        spots = layer_spots[li]
        ci = cursors[li]
        if ci >= len(spots):
            continue
        x, y, z = spots[ci]
        cursors[li] += 1
        if move_to(a, x, y, z + 5.0):
            nb += 1
    for i, a in enumerate(items):
        li = item_layer(i)
        spots = layer_spots[li]
        ci = cursors[li]
        if ci >= len(spots):
            continue
        x, y, z = spots[ci]
        cursors[li] += 1
        if move_to(a, x, y, z + 5.0):
            ni += 1

    # 红光跟箱子：Pole/Ball 编号 1~8 对应 C1~C8（按索引配对）
    for i, p in enumerate(poles):
        if i >= len(boxes):
            break
        l = boxes[i].get_actor_location()
        move_to(p, l.x, l.y, l.z + POLE_HEIGHT_CM / 2.0)
    for i, b in enumerate(balls):
        if i >= len(boxes):
            break
        l = boxes[i].get_actor_location()
        move_to(b, l.x, l.y, l.z + BALL_Z_OFFSET)

    log("relocated %d boxes + %d items + %d beacons" % (nb, ni, len(poles) + len(balls)))

    # 箱子↔光柱 映射，供 watch 做开箱灭灯
    S["pairs"] = []
    for i, box in enumerate(boxes):
        pole = poles[i] if i < len(poles) else None
        ball = balls[i] if i < len(balls) else None
        S["pairs"].append((box, pole, ball))
        try:
            bl = box.get_actor_location()
            pl = pole.get_actor_location() if pole else None
            log("pair %d [L%d] box@(%.0f,%.0f,%.0f) pole@(%.0f,%.0f,%.0f)" %
                (i + 1, box_layer(i), bl.x, bl.y, bl.z,
                 pl.x if pl else -1, pl.y if pl else -1, pl.z if pl else -1))
        except Exception as e:
            warn("pair diag failed: %s" % e)
    log("watch pairs: %d" % len(S["pairs"]))
    log("=== PIE auto randomize v3 DONE ===")


# ===== 注册帧回调 =====
if hasattr(builtins, "_r9_pie_handle"):
    try:
        unreal.unregister_slate_post_tick_callback(builtins._r9_pie_handle)
        log("unregistered previous callback")
    except Exception:
        pass

if not hasattr(builtins, "_r9_pie_state"):
    builtins._r9_pie_state = {}
S = builtins._r9_pie_state
S["in_pie"] = False
S["wait"] = 0
S["armed"] = True
S["phase"] = "idle"
S["watch_acc"] = 0.0
S["aligned"] = False
S["pairs"] = []
WATCH_INTERVAL = 0.4


def disarm():
    S["armed"] = False
    S["phase"] = "idle"
    h = getattr(builtins, "_r9_pie_handle", None)
    if h is not None:
        try:
            unreal.unregister_slate_post_tick_callback(h)
            log("callback disarmed")
        except Exception as e:
            warn("disarm failed: %s" % e)
        builtins._r9_pie_handle = None


def hide_beacon(pole, ball):
    for a in (pole, ball):
        if a is None:
            continue
        try:
            a.set_actor_hidden_in_game(True)
        except Exception:
            try:
                a.set_editor_property("hidden", True)
            except Exception:
                pass


def is_searched(box):
    try:
        return bool(box.get_editor_property("bSearched"))
    except Exception:
        try:
            return bool(box.b_searched)
        except Exception:
            return False


def align_beacons(box, pole, ball):
    try:
        bl = box.get_actor_location()
        for actor, dz in ((pole, POLE_HEIGHT_CM / 2.0), (ball, BALL_Z_OFFSET)):
            if actor is None:
                continue
            move_to(actor, bl.x, bl.y, bl.z + dz)
        al = pole.get_actor_location() if pole else None
        log("align box@(%.0f,%.0f) pole@(%.0f,%.0f) dx=%.0f dy=%.0f" %
            (bl.x, bl.y, al.x if al else -1, al.y if al else -1,
             abs((al.x - bl.x) if al else -1), abs((al.y - bl.y) if al else -1)))
    except Exception as e:
        warn("align failed: %s" % e)


def watch_beacons():
    remaining = 0
    for i, (box, pole, ball) in enumerate(S["pairs"]):
        try:
            if not S.get("aligned", False):
                align_beacons(box, pole, ball)
            if is_searched(box):
                hide_beacon(pole, ball)
            else:
                remaining += 1
        except Exception:
            remaining += 1
    S["aligned"] = True
    if remaining == 0:
        log("all boxes searched - all beacons off, disarm")
        disarm()
    return remaining


def on_tick(dt):
    try:
        if not S["armed"]:
            return
        w = get_pie_world()

        if S["phase"] == "idle":
            if w:
                S["phase"] = "arm"
                S["in_pie"] = True
                S["wait"] = 15
                log("PIE entered, arm in 15 ticks")
            return

        if S["phase"] == "arm":
            if not w:
                log("PIE exited before randomize, disarm")
                disarm()
                return
            S["wait"] -= 1
            if S["wait"] <= 0:
                try:
                    randomize(w)
                except Exception as e:
                    warn("randomize error: %s" % e)
                S["phase"] = "watch"
                S["watch_acc"] = 0.0
                log("phase -> watch (bSearched beacon-off)")
            return

        if S["phase"] == "watch":
            if not w:
                log("PIE exited, disarm")
                disarm()
                return
            S["watch_acc"] += dt
            if S["watch_acc"] >= WATCH_INTERVAL:
                S["watch_acc"] = 0.0
                watch_beacons()
            return
    except Exception as e:
        warn("on_tick error: %s" % e)
        disarm()


diag()
try:
    builtins._r9_pie_handle = unreal.register_slate_post_tick_callback(on_tick)
    log("REGISTERED OK v3 (3 LAYERS, watch mode) - press Play; beacons turn off after looting")
except Exception as e:
    warn("register callback failed: %s" % e)
