r"""
R9 箱子视觉路标脚本 v2（在已打开的 UE 编辑器里执行，配 v7 大范围布局用）

用法（Output Log 切 Python 模式）：
  import runpy; runpy.run_path(r"D:\搜打撤\UE5_主角与物资_落地包\tools\r9_add_beacons.py")

作用：给当前关卡里保留的每个 BP_LootContainer 立一根醒目的自发光红色高柱（40m）+ 顶部光球，
      几百米外能看到，解决"空旷白盒里白方块找不到"的问题。

v2 相对 v1：v1 用 M_EnergyPillar 材质，实测柱子是黑色（深色墙背景下隐形）。
  v2 自建纯红自发光材质 /Game/XuTang/Materials/M_BeaconRed（BaseColor + Emissive 都设亮红），
  效果确定可控；不依赖别人的特效材质。柱高 30m->40m，柱粗 30cm->45cm，顶部球 250->400cm。

安全：只在 XuTang 目录建一个材质资产；只增删 label 以 R9_Beacon 开头的路标 Actor；
      不碰箱子/物资；保存关卡；不提交 git。重跑先清旧路标再重建，不残留。
"""
import unreal

EL = unreal.EditorLevelLibrary
EAL = unreal.EditorAssetLibrary
MEL = unreal.MaterialEditingLibrary
LOG = "[R9_BEACON]"

# 路标参数
POLE_HEIGHT_CM = 4000.0     # 柱高 40m（v1 是 30m，实测不够醒目）
POLE_SCALE_XY = 0.45        # 柱粗（基础 Cylinder 直径 100cm -> 45cm）
BALL_SCALE = 4.0            # 顶部光球直径 400cm（v1 是 250cm）
BALL_Z_OFFSET = 4050.0      # 光球相对箱子中心的 Z 偏移
BEACON_PREFIX = "R9_Beacon"
MAT_PATH = "/Game/XuTang/Materials/M_BeaconRed"
BEACON_COLOR = unreal.LinearColor(1.0, 0.05, 0.02, 1.0)  # 亮红


def log(msg):
    unreal.log(LOG + " " + str(msg))


def warn(msg):
    unreal.log_warning(LOG + " WARN " + str(msg))


def ensure_beacon_material():
    """确保有一个纯红自发光材质；已存在则复用，不存在则新建"""
    mat = EAL.load_asset(MAT_PATH)
    if mat:
        log("material reused: " + MAT_PATH)
        return mat
    try:
        try:
            EAL.make_directory("/Game/XuTang/Materials")
        except Exception:
            pass  # 目录已存在时忽略
        at = unreal.AssetToolsHelpers.get_asset_tools()
        factory = unreal.MaterialFactoryNew()
        mat = at.create_asset("M_BeaconRed", "/Game/XuTang/Materials", unreal.Material, factory)
        if not mat:
            warn("create material returned None")
            return None
        expr = MEL.create_material_expression(mat, unreal.MaterialExpressionConstant3Vector, -240, 0)
        expr.set_editor_property("constant", BEACON_COLOR)
        MEL.connect_material_property(expr, "", unreal.MaterialProperty.MP_BASE_COLOR)
        MEL.connect_material_property(expr, "", unreal.MaterialProperty.MP_EMISSIVE_COLOR)
        MEL.recompile_material(mat)
        EAL.save_asset(MAT_PATH)
        log("material created: " + MAT_PATH)
        return mat
    except Exception as e:
        warn("create material failed: %s" % e)
        return None


def clear_old_beacons(actors):
    removed = 0
    for a in actors:
        try:
            if a.get_actor_label().startswith(BEACON_PREFIX):
                EL.destroy_actor(a)
                removed += 1
        except Exception:
            pass
    log("cleared old beacons: %d" % removed)


def make_beacon(box, mat, mesh_cyl, mesh_sphere, idx):
    loc = box.get_actor_location()
    made = []
    # 柱体：中心在 box 上方半柱高处
    try:
        pole = EL.spawn_actor_from_class(
            unreal.StaticMeshActor,
            unreal.Vector(loc.x, loc.y, loc.z + POLE_HEIGHT_CM / 2.0),
            unreal.Rotator(0, 0, 0),
        )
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
            made.append(pole)
    except Exception as e:
        warn("pole %d failed: %s" % (idx, e))
    # 顶部光球
    try:
        ball = EL.spawn_actor_from_class(
            unreal.StaticMeshActor,
            unreal.Vector(loc.x, loc.y, loc.z + BALL_Z_OFFSET),
            unreal.Rotator(0, 0, 0),
        )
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
            made.append(ball)
    except Exception as e:
        warn("ball %d failed: %s" % (idx, e))
    return made


def main():
    log("=== R9 add beacons v2 START ===")
    world = EL.get_editor_world()
    if not world:
        warn("no editor world")
        return

    actors = list(EL.get_all_level_actors())
    clear_old_beacons(actors)

    boxes = [a for a in actors if "BP_LootContainer" in a.get_class().get_name()]
    log("found %d BP_LootContainer" % len(boxes))
    if not boxes:
        warn("no boxes found")
        return

    mat = ensure_beacon_material()
    mesh_cyl = EAL.load_asset("/Engine/BasicShapes/Cylinder")
    mesh_sphere = EAL.load_asset("/Engine/BasicShapes/Sphere")
    log("meshes: cyl=%s sphere=%s mat=%s" % (bool(mesh_cyl), bool(mesh_sphere), bool(mat)))

    total = 0
    for i, b in enumerate(sorted(boxes, key=lambda a: a.get_actor_label())):
        made = make_beacon(b, mat, mesh_cyl, mesh_sphere, i + 1)
        total += len(made)
        l = b.get_actor_location()
        log("beacon %d on %s @ (%.0f, %.0f, %.0f): %d actors" %
            (i + 1, b.get_actor_label(), l.x, l.y, l.z, len(made)))
    log("total beacon actors: %d" % total)

    try:
        EL.save_current_level()
        log("level saved")
    except Exception as e:
        warn("save level failed: " + str(e))
    log("=== R9 add beacons v2 DONE ===")


main()
