r"""
R9 地面物资拾取修复脚本（在已打开的 UE 编辑器 Python 命令行执行）

用法（先停 PIE，Output Log 切 Python 模式）：
  import runpy; runpy.run_path(r"D:\搜打撤\UE5_主角与物资_落地包\tools\r9_fix_pickup.py")

作用（不重摆、不随机、不动箱子位置）：
  1) 尝试把 BP_LootItem 蓝图里 InteractSphere 的默认半径调大（永久生效，新摆的物资也受益）
  2) 对当前关卡所有 BP_LootItem 实例：InteractSphere 半径调大 + 碰撞 Custom
     + Interact(GameTraceChannel1)=Block + Pawn=Overlap + QueryOnly + 开重叠事件
  3) 打印修复前后诊断，保存关卡
修复对象：准星/激光指着物资却捡不起来（射线命中不到小碰撞球）
"""
import unreal

EL = unreal.EditorLevelLibrary
EAL = unreal.EditorAssetLibrary
LOG = "[R9_PICKUP]"
RADIUS = 180.0  # 从默认(约几十 cm)调大，350cm 最小间距下不误捡邻点


def log(m):
    unreal.log(LOG + " " + str(m))


def warn(m):
    unreal.log_warning(LOG + " WARN " + str(m))


def enum_val(enum_type, names):
    for nm in names:
        v = getattr(enum_type, nm, None)
        if v is not None:
            return v
    return None


CH_INTERACT = enum_val(unreal.CollisionChannel,
                       ["ECC_GAME_TRACE_CHANNEL_1", "ECC_GAME_TRACE_CHANNEL1"])
CH_PAWN = enum_val(unreal.CollisionChannel, ["ECC_PAWN"])
RESP_BLOCK = enum_val(unreal.CollisionResponse, ["ECR_BLOCK"])
RESP_OVERLAP = enum_val(unreal.CollisionResponse, ["ECR_OVERLAP"])
ENABLE_QUERY = enum_val(unreal.CollisionEnabled, ["QUERY_ONLY", "QueryOnly"])


def fix_component(c, tag):
    """把一个 SphereComponent 调成易命中"""
    try:
        old_r = c.get_editor_property("sphere_radius")
    except Exception:
        old_r = "?"
    try:
        old_prof = str(c.get_collision_profile_name())
    except Exception:
        old_prof = "?"
    log("%s BEFORE radius=%s profile=%s" % (tag, old_r, old_prof))

    try:
        c.set_editor_property("sphere_radius", RADIUS)
    except Exception as e:
        warn("%s set radius failed: %s" % (tag, e))
    try:
        c.set_collision_profile_name("Custom")
    except Exception as e:
        warn("%s set profile Custom failed: %s" % (tag, e))
    if ENABLE_QUERY is not None:
        try:
            c.set_collision_enabled(ENABLE_QUERY)
        except Exception as e:
            warn("%s set collision enabled failed: %s" % (tag, e))
    try:
        c.set_generate_overlap_events(True)
    except Exception as e:
        warn("%s set overlap events failed: %s" % (tag, e))
    if CH_INTERACT is not None and RESP_BLOCK is not None:
        try:
            c.set_collision_response(CH_INTERACT, RESP_BLOCK)
        except Exception as e:
            warn("%s set Interact=Block failed: %s" % (tag, e))
    else:
        warn("%s enum missing: interact=%s block=%s" % (tag, CH_INTERACT, RESP_BLOCK))
    if CH_PAWN is not None and RESP_OVERLAP is not None:
        try:
            c.set_collision_response(CH_PAWN, RESP_OVERLAP)
        except Exception as e:
            warn("%s set Pawn=Overlap failed: %s" % (tag, e))

    try:
        new_r = c.get_editor_property("sphere_radius")
        new_prof = str(c.get_collision_profile_name())
        log("%s AFTER radius=%s profile=%s" % (tag, new_r, new_prof))
    except Exception as e:
        warn("%s read-back failed: %s" % (tag, e))


def fix_blueprint_default():
    """尝试改蓝图 CDO 的 InteractSphere 模板半径（永久生效）；失败不影响实例修复"""
    try:
        bp = EAL.load_asset("/Game/XuTang/Items/BP_LootItem")
        scs = bp.get_editor_property("simple_construction_script")
        n = 0
        for node in scs.get_all_nodes():
            ct = node.get_editor_property("component_template")
            if ct is None:
                continue
            cname = ct.get_name()
            if "Sphere" in cname or "Interact" in cname:
                try:
                    ct.set_editor_property("sphere_radius", RADIUS)
                    log("CDO template %s radius -> %s" % (cname, RADIUS))
                    n += 1
                except Exception as e:
                    warn("CDO template %s set radius failed: %s" % (cname, e))
        if n:
            EAL.save_loaded_asset(bp)
            log("blueprint default saved (%d templates)" % n)
        else:
            log("no Sphere template found in BP_LootItem SCS (skip CDO)")
    except Exception as e:
        warn("fix_blueprint_default failed (non-fatal): %s" % e)


def main():
    log("=== pickup fix START ===")
    log("enums: interact=%s pawn=%s block=%s overlap=%s query=%s" %
        (CH_INTERACT, CH_PAWN, RESP_BLOCK, RESP_OVERLAP, ENABLE_QUERY))
    world = EL.get_editor_world()
    if not world:
        warn("no editor world")
        return

    # 1. 蓝图默认值（永久）
    fix_blueprint_default()

    # 2. 当前关卡实例
    actors = list(EL.get_all_level_actors())
    items = [a for a in actors if "BP_LootItem" in a.get_class().get_name()]
    log("found %d BP_LootItem instances" % len(items))
    for a in items:
        label = a.get_actor_label()
        try:
            spheres = a.get_components_by_class(unreal.SphereComponent)
        except Exception as e:
            warn("%s get spheres failed: %s" % (label, e))
            spheres = []
        hit = False
        for c in spheres:
            cname = c.get_name()
            if "Sphere" in cname or "Interact" in cname:
                fix_component(c, "%s/%s" % (label, cname))
                hit = True
        if not hit:
            warn("%s has no SphereComponent named Interact/Sphere (dump: %s)" %
                 (label, [c.get_name() for c in spheres]))

    # 3. 保存关卡
    try:
        EL.save_current_level()
        log("level saved")
    except Exception as e:
        warn("save level failed: %s" % e)
    log("=== pickup fix DONE ===")


main()
