r"""
R9 PIE 自动重随机注册脚本 v2.7（方案 A：每次按 Play 自动重新摆位；多数量版 8箱+10物资）

用法（Output Log 切 Python 模式，先停 PIE）：
  import runpy; runpy.run_path(r"D:\搜打撤\UE5_主角与物资_落地包\tools\r9_pie_auto_randomize.py")

原理（v2 关键改动）：
  注册一个编辑器帧回调。检测到 PIE 启动后，等 15 帧，在【游戏世界】里把已有的
  8 箱 + 10 物资 + 红光柱移动到新随机采样的点位（v2.7 按用户要求加量）。
  - 不用 spawn：UE 5.8 Python 没有 GameplayStatics.begin_deferred_actor_spawn_from_class，
    v1 的 spawn 路径按 Play 必失败。改用移动现有 actor（set_actor_location），
    只用已确认可用的 get_all_actors_of_class / set_actor_location。
  - PIE 结束改动自动丢弃，不污染编辑器里保存的关卡；下一局 PIE 又从关卡复制一份干净状态。
  - 前提：关卡里已摆好 8 箱 + 10 物资 + 红光 —— 必须先跑一次 r9_auto_place.py v9。

⚠️ 只在编辑器 PIE 有效，打包成游戏后不生效（要打包生效需 C++ GameMode，方案 B）。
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

# 摆位参数
RINGS_M = (40, 90, 140, 190, 240)
ANGLES_PER_RING = 16
MIN_GAP_CM = 350.0
KEEP_BOXES = 8                     # v2.7：8 箱（旧版 5）
KEEP_ITEMS = 10                    # v2.7：10 物资（旧版 6）
POLE_HEIGHT_CM = 4000.0
BALL_Z_OFFSET = 4050.0
BEACON_PREFIX = "R9_Beacon"


def log(msg):
    unreal.log(LOG + " " + str(msg))


def warn(msg):
    unreal.log_warning(LOG + " WARN " + str(msg))


def diag():
    checks = {
        "get_pie_world": hasattr(EL, "get_game_world") or hasattr(EL, "get_pie_worlds"),
        "get_all_actors": hasattr(GS, "get_all_actors_of_class"),
        "set_actor_location": hasattr(unreal.Actor, "set_actor_location"),
        "get_actor_location": hasattr(unreal.Actor, "get_actor_location"),
        "get_actor_label": hasattr(unreal.Actor, "get_actor_label"),
        "register_tick": hasattr(unreal, "register_slate_post_tick_callback"),
    }
    for k, v in checks.items():
        log("API %s = %s" % (k, v))
    return checks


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


def trace_ground(world, x, y, z_ref, up=500.0, down=5000.0):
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


def sample_spots(world, px, py, pz, need):
    g = trace_ground(world, px, py, pz, up=500.0, down=5000.0)
    ground_z = g if g is not None else pz
    log("ground Z: %.1f (%s)" % (ground_z, "raycast" if g is not None else "fallback"))
    candidates = []
    step = 360.0 / ANGLES_PER_RING
    for ri, radius_m in enumerate(RINGS_M):
        radius = float(radius_m * 100)
        for k in range(ANGLES_PER_RING):
            ang = math.radians(k * step + ri * (step / 2.0))
            x = px + math.cos(ang) * radius
            y = py + math.sin(ang) * radius
            z = trace_ground(world, x, y, ground_z, up=500.0, down=3500.0)
            candidates.append((x, y, z))
    # v2.7.1：容差 400->60cm。台阶/墙垛顶面法线朝上但高出主地面 1m+，
    # 400cm 容差把它们当平地 -> 箱子/光柱悬半空。只留真正同层的点。
    good = [c for c in candidates if c[2] is not None and abs(c[2] - ground_z) < 60.0]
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
        spots.append((best[0], best[1], ground_z))
    random.shuffle(spots)
    log("flat spots %d/%d, using %d" % (len(good), len(candidates) + len(good), min(need, len(spots))))
    return spots[:need], ground_z


def ensure_movable(actor):
    """设组件 Mobility=Movable（UE Python 无 get_root_component，用属性访问）。
       ⚠️ 绝不改碰撞！v2.5 曾对所有 actor 关碰撞，误伤箱子/物资导致按 E 无反应。
       实测对齐成功靠的是 set_actor_location 的 teleport=True，Mobility 非必需。"""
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


def randomize(world):
    log("=== PIE auto randomize v2.7 START ===")

    px = py = pz = 0.0
    found = False
    for a in actors_of(world, unreal.PlayerStart):
        l = a.get_actor_location()
        px, py, pz = l.x, l.y, l.z
        found = True
        break
    if not found:
        warn("PlayerStart not found in game world, abort")
        return
    log("PlayerStart: (%.0f, %.0f, %.0f)" % (px, py, pz))

    need = KEEP_BOXES + KEEP_ITEMS
    spots, gz = sample_spots(world, px, py, pz, need)

    # v2.1：get_all_actors_of_class(蓝图 generated_class) 在 PIE 里匹配不到实例
    #       （实测 found 0 boxes/items，但 unreal.Actor 遍历能找到 beacon）。
    #       改为遍历全部 Actor，按类名字符串匹配 —— 与找 beacon 同源、已验证有效。
    boxes, items = [], []
    poles, balls = [], []
    loot_classes = {}
    all_actors = actors_of(world, unreal.Actor)
    for a in all_actors:
        try:
            cn = a.get_class().get_name()
        except Exception:
            cn = ""
        try:
            lab = a.get_actor_label()
        except Exception:
            lab = ""
        if "Loot" in cn or "Beacon" in cn:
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
    # v2.7：箱子/物资也按 label 排序，与编辑器 v9 立的 Pole1..8 稳定配对
    boxes.sort(key=lambda a: a.get_actor_label())
    items.sort(key=lambda a: a.get_actor_label())
    poles.sort(key=lambda a: a.get_actor_label())
    balls.sort(key=lambda a: a.get_actor_label())
    log("found %d boxes / %d items / %d poles / %d balls" %
        (len(boxes), len(items), len(poles), len(balls)))

    if not boxes and not items:
        warn("no loot actors in PIE world - run r9_auto_place.py v8 once in editor first")
        return

    nb = ni = 0
    for i, a in enumerate(boxes[:KEEP_BOXES]):
        if i >= len(spots):
            break
        x, y, z = spots[i]
        if move_to(a, x, y, z + 5.0):
            nb += 1
    for i, a in enumerate(items[:KEEP_ITEMS]):
        idx = len(boxes[:KEEP_BOXES]) + i
        if idx >= len(spots):
            break
        x, y, z = spots[idx]
        if move_to(a, x, y, z + 5.0):
            ni += 1

    # 红光跟着箱子走：按索引配对，柱=箱心+2000，球=箱心+4050
    for i, p in enumerate(poles):
        if i >= len(boxes[:KEEP_BOXES]):
            break
        l = boxes[i].get_actor_location()
        move_to(p, l.x, l.y, l.z + POLE_HEIGHT_CM / 2.0)
    for i, b in enumerate(balls):
        if i >= len(boxes[:KEEP_BOXES]):
            break
        l = boxes[i].get_actor_location()
        move_to(b, l.x, l.y, l.z + BALL_Z_OFFSET)

    log("relocated %d boxes + %d items + %d beacons" % (nb, ni, len(poles) + len(balls)))

    # 建立 箱子↔光柱 映射，供监控回调做「开箱后灭灯」
    S["pairs"] = []
    for i, box in enumerate(boxes[:KEEP_BOXES]):
        pole = poles[i] if i < len(poles) else None
        ball = balls[i] if i < len(balls) else None
        S["pairs"].append((box, pole, ball))
        # 诊断：打印箱子与光柱的实际坐标，确认柱底是否压在箱子上
        try:
            bl = box.get_actor_location()
            pl = pole.get_actor_location() if pole else None
            log("pair %d box@(%.0f,%.0f,%.0f) pole@(%.0f,%.0f,%.0f)" %
                (i + 1, bl.x, bl.y, bl.z,
                 pl.x if pl else -1, pl.y if pl else -1, pl.z if pl else -1))
        except Exception as e:
            warn("pair diag failed: %s" % e)
    log("watch pairs: %d (beacon-off on bSearched)" % len(S["pairs"]))
    log("=== PIE auto randomize v2.7 DONE ===")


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
S["phase"] = "idle"       # idle -> arm -> watch
S["watch_acc"] = 0.0
S["aligned"] = False      # watch 首帧对齐光柱用
S["pairs"] = []           # [(box, pole, ball), ...]
WATCH_INTERVAL = 0.4      # 监控节流：每 0.4s 才碰一次 UE API（非每帧，降低 teardown 风险）


def disarm():
    """摘掉钩子：全灭 / PIE 退出时调用，避免 teardown 期残留 tick"""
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
    """隐藏一个箱子的光柱（柱+球），不销毁——避免 teardown 期 destroy actor"""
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
    """强制把柱/球拉到箱子正上方（下一帧执行，规避同帧位置读回延迟）"""
    try:
        bl = box.get_actor_location()
        for actor, dz in ((pole, POLE_HEIGHT_CM / 2.0), (ball, BALL_Z_OFFSET)):
            if actor is None:
                continue
            move_to(actor, bl.x, bl.y, bl.z + dz)  # 走 move_to：内部会设 Movable + teleport
        al = pole.get_actor_location() if pole else None
        log("align box@(%.0f,%.0f) pole@(%.0f,%.0f) dx=%.0f dy=%.0f" %
            (bl.x, bl.y, al.x if al else -1, al.y if al else -1,
             abs((al.x - bl.x) if al else -1), abs((al.y - bl.y) if al else -1)))
    except Exception as e:
        warn("align failed: %s" % e)


def watch_beacons():
    """监控模式：首帧对齐光柱到箱子；已搜箱子的光柱隐藏；全灭后摘钩"""
    remaining = 0
    for i, (box, pole, ball) in enumerate(S["pairs"]):
        try:
            # v2.4：进入 watch 的第一帧强制对齐（修正 v2.3 同帧读回旧位置导致的错位）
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
    # v2.3：全程 try 包裹 + 节流监控，任何异常都不外抛到 Slate tick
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
                # 摆完转监控模式（不摘钩），靠 watch 阶段灭灯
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
    log("REGISTERED OK v2.7 (watch mode, 8 boxes + 10 items) - press Play; beacons turn off after looting")
except Exception as e:
    warn("register callback failed: %s" % e)
