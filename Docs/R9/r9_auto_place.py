r"""
R9 白盒物资一键摆放脚本 v10（真·三层风险分布版：8 箱 + 10 物资 + 红光柱 + 拾取修复）

用法（Output Log 切 Python 模式）：
  import runpy; runpy.run_path(r"D:\搜打撤\UE5_主角与物资_落地包\tools\r9_auto_place.py")

v10 = v9 基础上把 18 个物资按【白盒物理三层】分布（用户 12-13 拍板「真·三层都要摆」）：
  - 上层 topZ=6268  外围区：3 箱 + 4 物资，MedGel/ProtoChip 低价值，PlayerStart 五环 40~240m
  - 中层 topZ=-3662 核心区：3 箱 + 3 物资，MilitaryBattery 中价值，Cube 地板中心三环 40~140m
  - 下层 topZ=-20762 深处：2 箱 + 3 物资，RelicCore 高价值，Cube3 地板中心三环 40~140m
  - 合计 8 箱 + 10 物资；每层各自射线过滤平地 + 3.5m 间距 + 洗牌
  - 稀有度按层递进（箱子 LootTable 用蓝图默认，等级靠地面物资 ItemData 体现）
  - 物资拾取球 40->180cm（修"难捡"）
  - 每个箱子立 40m 红色自发光路标（柱+球，关碰撞）
  - 每局「位置」随机由 r9_pie_auto_randomize.py v3 负责（在各层内移动这 18 个 actor）

⚠️ 这是"编辑器摆位"脚本：摆好保存进关卡，开 PIE 时物资已在场景里。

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

# ===== 三层配置（地面顶面 Z / 采样中心 XY / 环半径 / 每环角度 / 箱数 / 物资数）=====
# 中心与 Z 来自 r9_probe_layers.py 静态探测（2026-12-13）：
#   上层 Cube2  中心(-20000,3400) 顶Z=6268  —— 用 PlayerStart (-62010,4360) 作中心，可玩区
#   中层 Cube   中心(1800,3400)   顶Z=-3662 ext=(52725,50050)
#   下层 Cube3  中心(2900,3400)   顶Z=-20762 ext=(50000,50050)
LAYERS = [
    {"key": "upper", "name": "外围", "use_ps": True,   "cx": -20000.0, "cy": 3400.0, "gz": 6268.0,
     "rings": (40, 90, 140, 190, 240), "angles": 16, "boxes": 3, "items": 4},
    {"key": "middle", "name": "核心", "use_ps": False, "cx": 1800.0, "cy": 3400.0, "gz": -3662.0,
     "rings": (40, 90, 140), "angles": 16, "boxes": 3, "items": 3},
    {"key": "lower", "name": "深处", "use_ps": False, "cx": 2900.0, "cy": 3400.0, "gz": -20762.0,
     "rings": (40, 90, 140), "angles": 16, "boxes": 2, "items": 3},
]
MIN_GAP_CM = 350.0                 # 候选点最小间距（cm）
PICKUP_RADIUS = 180.0              # 物资拾取球半径（cm）

# ===== 路标参数 =====
POLE_HEIGHT_CM = 4000.0     # 柱高 40m
POLE_SCALE_XY = 0.45
BALL_SCALE = 4.0
BALL_Z_OFFSET = 4050.0
BEACON_PREFIX = "R9_Beacon"
MAT_PATH = "/Game/XuTang/Materials/M_BeaconRed"
BEACON_COLOR = unreal.LinearColor(1.0, 0.05, 0.02, 1.0)

# 地面物资分配（按层递进稀有度：上层低 / 中层中 / 下层高）
# G1~G4 上层, G5~G7 中层, G8~G10 下层
ITEM_DA = [
    "DA_MedGel", "DA_ProtoChip", "DA_MedGel", "DA_ProtoChip",          # 上层 外围 低价值
    "DA_MilitaryBattery", "DA_MedGel", "DA_MilitaryBattery",            # 中层 核心 中价值
    "DA_RelicCore", "DA_RelicCore", "DA_RelicCore",                     # 下层 深处 高价值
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


def trace_ground(world, x, y, z_ref, up=500.0, down=3000.0):
    """在 z_ref 附近短射线找本层地面：命中平地(法线 z>0.8)返回 z，否则 None。
       up/down 远小于层间距(100m+)，不会串到别的层。"""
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


def sample_layer(world, layer, need, ps_xy=None):
    """单层采样：多环×多角度，射线过滤同层平地 + 最小间距，洗牌取 need 个点。
       失败回退到固定层高 gz，保证摆够。"""
    cx, cy, gz = layer["cx"], layer["cy"], layer["gz"]
    if layer.get("use_ps") and ps_xy:
        cx, cy = ps_xy
    rings = layer["rings"]
    angles = layer["angles"]
    log("  sample LAYER %s center=(%.0f,%.0f) gz=%.0f rings=%s need=%d" %
        (layer["name"], cx, cy, gz, rings, need))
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
    # 容差 60cm：只留真正同层平地（剔除台阶/墙垛顶面误判）
    good = [c for c in candidates if c[2] is not None and abs(c[2] - gz) < 60.0]
    log("    flat spots: %d / %d (tol=60cm)" % (len(good), len(candidates)))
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
    # 射线不够时回退：用候选 XY + 固定层高，保证摆够
    while len(spots) < need and candidates:
        best = max(candidates, key=lambda c: min(
            ((c[0] - sx) ** 2 + (c[1] - sy) ** 2) for sx, sy, _ in spots) if spots else 0)
        candidates.remove(best)
        spots.append((best[0], best[1], gz))
    random.shuffle(spots)
    spots = spots[:need]
    log("    final spots: %d" % len(spots))
    return spots


def clear_old(actors):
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
    log("=== R9 auto place v10 (3 LAYERS) START ===")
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
    ps_xy = (psl.x, psl.y)
    log("PlayerStart: (%.0f, %.0f, %.0f)" % (psl.x, psl.y, psl.z))

    box_cls = bp_box.generated_class()
    item_cls = bp_item.generated_class()
    created = []
    box_num = 0
    item_num = 0

    # 逐层采样 + 摆放，label 连续编号 C1..C8 / G1..G10
    for layer in LAYERS:
        need = layer["boxes"] + layer["items"]
        spots = sample_layer(world, layer, need, ps_xy)
        for j in range(layer["boxes"]):
            x, y, z = spots[j]
            loc = unreal.Vector(x, y, z + 5.0)
            try:
                a = EL.spawn_actor_from_class(box_cls, loc, unreal.Rotator(0, 0, 0))
                if a:
                    box_num += 1
                    a.set_actor_label("C%d" % box_num)
                    created.append(a)
                    log("spawn C%d [%s] @ (%.0f,%.0f,%.0f)" %
                        (box_num, layer["name"], loc.x, loc.y, loc.z))
            except Exception as e:
                warn("spawn box failed: %s" % e)
        for j in range(layer["items"]):
            x, y, z = spots[layer["boxes"] + j]
            loc = unreal.Vector(x, y, z + 5.0)
            try:
                a = EL.spawn_actor_from_class(item_cls, loc, unreal.Rotator(0, 0, 0))
                if a:
                    item_num += 1
                    a.set_actor_label("G%d" % item_num)
                    created.append(a)
                    fix_item_pickup(a, "G%d" % item_num)
                    log("spawn G%d [%s] @ (%.0f,%.0f,%.0f)" %
                        (item_num, layer["name"], loc.x, loc.y, loc.z))
            except Exception as e:
                warn("spawn item failed: %s" % e)

    log("total spawned: %d boxes + %d items" % (box_num, item_num))

    # 设 ItemData（G1~G10 按 ITEM_DA；上层低/中层中/下层高）
    for a in created:
        label = a.get_actor_label()
        if label.startswith("G"):
            idx = int(label[1:]) - 1
            da = DA.get(ITEM_DA[idx])
            if da and set_prop_try(a, ["ItemData", "item_data"], da):
                log("ItemData set: %s = %s" % (label, ITEM_DA[idx]))

    boxes = [a for a in created if a.get_actor_label().startswith("C")]
    items = [a for a in created if a.get_actor_label().startswith("G")]
    log("kept %d boxes + %d items (3 layers)" % (len(boxes), len(items)))

    # 给每个箱子立红色路标
    mat = ensure_beacon_material()
    mesh_cyl = EAL.load_asset("/Engine/BasicShapes/Cylinder")
    mesh_sphere = EAL.load_asset("/Engine/BasicShapes/Sphere")
    log("beacon assets: mat=%s cyl=%s sphere=%s" % (bool(mat), bool(mesh_cyl), bool(mesh_sphere)))
    beacon_total = 0
    for i, b in enumerate(sorted(boxes, key=lambda a: a.get_actor_label())):
        beacon_total += make_beacon(b, mat, mesh_cyl, mesh_sphere, i + 1)
    log("beacons created: %d actors on %d boxes" % (beacon_total, len(boxes)))

    try:
        EL.save_current_level()
        log("level saved")
    except Exception as e:
        warn("save level failed: " + str(e))
    log("=== R9 auto place v10 (3 LAYERS) DONE ===")


main()
