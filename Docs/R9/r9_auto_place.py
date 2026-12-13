r"""
R9 白盒物资一键摆放脚本 v9（多数量版：8 箱 + 10 物资 + 红色路标 + 拾取修复）

用法（Output Log 切 Python 模式）：
  import runpy; runpy.run_path(r"D:\搜打撤\UE5_主角与物资_落地包\tools\r9_auto_place.py")

v9 = v8 基础上按用户要求「随机多一点」把每局数量翻倍：
  - 五环 40/90/140/190/240m × 16 角度 = 80 候选，射线过滤平地 + 3.5m 间距 + 洗牌取 18
  - spawn 8 箱 + 10 物资 -> 全部保留（v8 是随机销毁到 5+6）
  - 物资拾取球 40->180cm（修"难捡"）
  - 给全部 8 个箱子各立 40m 自发光红色路标（柱+球），关碰撞
  - 自建材质 /Game/XuTang/Materials/M_BeaconRed（亮红，BaseColor+Emissive）
  - 清旧时连 R9_Beacon* 路标一起清，不残留
  - 每局「位置」随机由 r9_pie_auto_randomize.py v2.7 负责（移动这 18 个 actor）

⚠️ 这是"编辑器摆位"脚本：摆好保存进关卡，开 PIE 时物资已在场景里。
   若要"每次开局重新随机"（运行时生成），需另做 C++/蓝图方案，见方案文档。

安全：只改当前关卡 + 在 XuTang 目录建一个材质资产；不提交 git。
"""
import unreal
import random
import math

EL = unreal.EditorLevelLibrary
EAL = unreal.EditorAssetLibrary
SL = unreal.SystemLibrary
MEL = unreal.MaterialEditingLibrary
random.seed()

LOG = "[R9_AUT0]"

# ===== 摆位参数 =====
KEEP_BOXES = 8                     # 保留箱子数（v9：全留，旧版随机销毁到 5）
KEEP_ITEMS = 10                    # 保留物资数（v9：全留，旧版随机销毁到 6）
RINGS_M = (40, 90, 140, 190, 240)  # 采样环半径（米）
ANGLES_PER_RING = 16               # 每环角度数
MIN_GAP_CM = 350.0                 # 候选点最小间距（cm）
PICKUP_RADIUS = 180.0              # 物资拾取球半径（cm）

# ===== 路标参数 =====
POLE_HEIGHT_CM = 4000.0     # 柱高 40m
POLE_SCALE_XY = 0.45        # 柱粗
BALL_SCALE = 4.0            # 顶部光球直径 400cm
BALL_Z_OFFSET = 4050.0
BEACON_PREFIX = "R9_Beacon"
MAT_PATH = "/Game/XuTang/Materials/M_BeaconRed"
BEACON_COLOR = unreal.LinearColor(1.0, 0.05, 0.02, 1.0)  # 亮红

# 地面物资分配（等级差异靠这里体现：RelicCore 给 G6/G10）
ITEM_DA = [
    "DA_MedGel", "DA_ProtoChip", "DA_MilitaryBattery", "DA_MedGel", "DA_ProtoChip",
    "DA_RelicCore", "DA_MedGel", "DA_MilitaryBattery", "DA_ProtoChip", "DA_RelicCore",
]
DA = {}


def log(msg):
    unreal.log(LOG + " " + str(msg))


def warn(msg):
    unreal.log_warning(LOG + " WARN " + str(msg))


def set_prop_try(actor, names, value):
    for n in names:
        try:
            actor.set_editor_property(n, value)
            return n
        except Exception:
            pass
    warn("set property failed: tried %s on %s" % (names, actor.get_actor_label()))
    return None


def fix_item_pickup(actor, label):
    """spawn 后立即修拾取球：半径 180cm + Custom"""
    try:
        spheres = actor.get_components_by_class(unreal.SphereComponent)
    except Exception as e:
        warn("get spheres failed on %s: %s" % (label, e))
        return
    for c in spheres:
        cname = c.get_name()
        if "Sphere" not in cname and "Interact" not in cname:
            continue
        try:
            c.set_editor_property("sphere_radius", PICKUP_RADIUS)
        except Exception as e:
            warn("%s set radius failed: %s" % (label, e))
        try:
            c.set_collision_profile_name("Custom")
        except Exception:
            pass
        return
    warn("%s no InteractSphere found" % label)


def ensure_beacon_material():
    """确保纯红自发光材质存在；已存在则复用"""
    mat = EAL.load_asset(MAT_PATH)
    if mat:
        log("material reused")
        return mat
    try:
        try:
            EAL.make_directory("/Game/XuTang/Materials")
        except Exception:
            pass
        at = unreal.AssetToolsHelpers.get_asset_tools()
        mat = at.create_asset("M_BeaconRed", "/Game/XuTang/Materials", unreal.Material, None)
        if not mat:
            warn("create material returned None")
            return None
        expr = MEL.create_material_expression(mat, unreal.MaterialExpressionConstant3Vector, -240, 0)
        expr.set_editor_property("constant", BEACON_COLOR)
        MEL.connect_material_property(expr, "", unreal.MaterialProperty.MP_BASE_COLOR)
        MEL.connect_material_property(expr, "", unreal.MaterialProperty.MP_EMISSIVE_COLOR)
        MEL.recompile_material(mat)
        EAL.save_asset(MAT_PATH)
        log("material created")
        return mat
    except Exception as e:
        warn("create material failed: %s" % e)
        return None


def make_beacon(box, mat, mesh_cyl, mesh_sphere, idx):
    """给一个箱子立 柱+球 红色路标"""
    loc = box.get_actor_location()
    made = 0
    try:
        pole = EL.spawn_actor_from_class(
            unreal.StaticMeshActor,
            unreal.Vector(loc.x, loc.y, loc.z + POLE_HEIGHT_CM / 2.0),
            unreal.Rotator(0, 0, 0))
        if pole:
            pole.set_actor_label("%s_Pole%d" % (BEACON_PREFIX, idx))
            smc = pole.get_component_by_class(unreal.StaticMeshComponent)
            if smc:
                if mesh_cyl:
                    smc.set_static_mesh(mesh_cyl)
                if mat:
                    smc.set_material(0, mat)
            pole.set_actor_scale3d(unreal.Vector(POLE_SCALE_XY, POLE_SCALE_XY, POLE_HEIGHT_CM / 100.0))
            try:
                pole.set_actor_enable_collision(False)
            except Exception:
                pass
            made += 1
    except Exception as e:
        warn("pole %d failed: %s" % (idx, e))
    try:
        ball = EL.spawn_actor_from_class(
            unreal.StaticMeshActor,
            unreal.Vector(loc.x, loc.y, loc.z + BALL_Z_OFFSET),
            unreal.Rotator(0, 0, 0))
        if ball:
            ball.set_actor_label("%s_Ball%d" % (BEACON_PREFIX, idx))
            smc = ball.get_component_by_class(unreal.StaticMeshComponent)
            if smc:
                if mesh_sphere:
                    smc.set_static_mesh(mesh_sphere)
                if mat:
                    smc.set_material(0, mat)
            ball.set_actor_scale3d(unreal.Vector(BALL_SCALE, BALL_SCALE, BALL_SCALE))
            try:
                ball.set_actor_enable_collision(False)
            except Exception:
                pass
            made += 1
    except Exception as e:
        warn("ball %d failed: %s" % (idx, e))
    return made


def load_assets():
    for name in ["DA_MedGel", "DA_MilitaryBattery", "DA_ProtoChip", "DA_RelicCore"]:
        a = EAL.load_asset("/Game/XuTang/Items/Data/" + name)
        if a:
            DA[name] = a
            log("DA loaded: " + name)
        else:
            warn("DA missing: " + name)
    return (EAL.load_asset("/Game/XuTang/Items/BP_LootContainer"),
            EAL.load_asset("/Game/XuTang/Items/BP_LootItem"))


def trace_ground(world, x, y, z_ref, up=500.0, down=5000.0):
    """短射线找脚下地面：命中平地(z法线>0.8)返回 z，否则 None"""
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
        warn("trace failed: " + str(e))
        return None


def clear_old(actors):
    """清旧箱子/物资/路标"""
    removed = 0
    for a in actors:
        cls = a.get_class().get_name()
        label = ""
        try:
            label = a.get_actor_label()
        except Exception:
            pass
        if ("BP_LootContainer" in cls or "BP_LootItem" in cls
                or label.startswith(BEACON_PREFIX)):
            try:
                EL.destroy_actor(a)
                removed += 1
            except Exception as e:
                warn("destroy failed: " + str(e))
    log("removed old candidates/beacons: %d" % removed)


def main():
    log("=== R9 auto place v9 START ===")
    log("params: rings=%s angles=%d gap=%.0f" % (RINGS_M, ANGLES_PER_RING, MIN_GAP_CM))
    world = EL.get_editor_world()
    if not world:
        warn("no editor world")
        return

    bp_box, bp_item = load_assets()
    if not bp_box or not bp_item:
        warn("BP assets missing, abort")
        return

    actors_before = list(EL.get_all_level_actors())
    clear_old(actors_before)

    ps = next((a for a in actors_before if "PlayerStart" in a.get_class().get_name()), None)
    if not ps:
        warn("PlayerStart not found, abort")
        return
    psl = ps.get_actor_location()
    px, py, pz = psl.x, psl.y, psl.z
    log("PlayerStart: (%.0f, %.0f, %.0f)" % (px, py, pz))

    g = trace_ground(world, px, py, pz, up=500.0, down=5000.0)
    ground_z = g if g is not None else pz
    log("ground Z: %.1f (%s)" % (ground_z, "raycast" if g is not None else "fallback"))

    box_cls = bp_box.generated_class()
    item_cls = bp_item.generated_class()
    created = []

    # 大范围采样：多环 x 多角度，射线过滤平地，分散且贴地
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
    # v9.1：容差 400->60cm。白盒有台阶/墙垛等水平台面（法线朝上），
    # 400cm 容差会把它们误判成平地，箱子落到 1m 高台面 -> 光柱底悬半空。
    good = [c for c in candidates if c[2] is not None and abs(c[2] - ground_z) < 60.0]
    log("flat spots: %d / %d candidates (tol=60cm)" % (len(good), len(candidates)))
    spaced = []
    for x, y, z in good:
        if all((x - sx) ** 2 + (y - sy) ** 2 >= MIN_GAP_CM ** 2 for sx, sy, _ in spaced):
            spaced.append((x, y, z))
    log("spaced spots: %d" % len(spaced))
    spots = list(spaced)
    for c in good:
        if len(spots) >= 18:
            break
        if c not in spots:
            spots.append(c)
    while len(spots) < 18 and candidates:
        best = max(candidates, key=lambda c: min(
            ((c[0] - sx) ** 2 + (c[1] - sy) ** 2) for sx, sy, _ in spots) if spots else 0)
        candidates.remove(best)
        spots.append((best[0], best[1], ground_z))
    random.shuffle(spots)
    spots = spots[:18]
    log("final spots: %d" % len(spots))
    box_spots, item_spots = spots[:8], spots[8:18]

    # 摆 8 箱
    for i, (x, y, z) in enumerate(box_spots):
        loc = unreal.Vector(x, y, z + 5.0)
        try:
            a = EL.spawn_actor_from_class(box_cls, loc, unreal.Rotator(0, 0, 0))
            if a:
                a.set_actor_label("C%d" % (i + 1))
                created.append(a)
                log("spawn C%d @ (%.0f, %.0f, %.0f)" % (i + 1, loc.x, loc.y, loc.z))
        except Exception as e:
            warn("spawn box C%d failed: %s" % (i + 1, e))

    # 摆 10 物资 + 拾取修复
    for i, (x, y, z) in enumerate(item_spots):
        loc = unreal.Vector(x, y, z + 5.0)
        try:
            a = EL.spawn_actor_from_class(item_cls, loc, unreal.Rotator(0, 0, 0))
            if a:
                a.set_actor_label("G%d" % (i + 1))
                created.append(a)
                log("spawn G%d @ (%.0f, %.0f, %.0f)" % (i + 1, loc.x, loc.y, loc.z))
                fix_item_pickup(a, "G%d" % (i + 1))
        except Exception as e:
            warn("spawn item G%d failed: %s" % (i + 1, e))
    log("pickup fixed on all items")

    # 设 ItemData
    for a in created:
        label = a.get_actor_label()
        if label.startswith("G"):
            idx = int(label[1:]) - 1
            da = DA.get(ITEM_DA[idx])
            if da and set_prop_try(a, ["ItemData", "item_data"], da):
                log("ItemData set: %s = %s" % (label, ITEM_DA[idx]))

    # v9：全部保留 8 箱 + 10 物资（不再随机销毁；位置随机交给 PIE 脚本 v2.7）
    boxes = [a for a in created if a.get_actor_label().startswith("C")]
    items = [a for a in created if a.get_actor_label().startswith("G")]
    kept_boxes = boxes[:KEEP_BOXES]
    kept_items = items[:KEEP_ITEMS]
    log("kept %d boxes + %d items (no cull)" % (len(kept_boxes), len(kept_items)))

    # 给保留的箱子立红色路标
    mat = ensure_beacon_material()
    mesh_cyl = EAL.load_asset("/Engine/BasicShapes/Cylinder")
    mesh_sphere = EAL.load_asset("/Engine/BasicShapes/Sphere")
    log("beacon assets: mat=%s cyl=%s sphere=%s" % (bool(mat), bool(mesh_cyl), bool(mesh_sphere)))
    beacon_total = 0
    for i, b in enumerate(sorted(kept_boxes, key=lambda a: a.get_actor_label())):
        beacon_total += make_beacon(b, mat, mesh_cyl, mesh_sphere, i + 1)
    log("beacons created: %d actors on %d boxes" % (beacon_total, len(kept_boxes)))

    try:
        EL.save_current_level()
        log("level saved")
    except Exception as e:
        warn("save level failed: " + str(e))
    log("=== R9 auto place v9 DONE ===")


main()
