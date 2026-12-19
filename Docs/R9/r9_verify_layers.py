r"""只读校验：检查 8箱+10物资 是否刷进障碍构件、脚底是否有地板。纯几何（不依赖射线）。

判据修正 v2：
  - 地板：薄/中厚大平板，顶面 top 在箱子中心下方 0~200cm (0 <= pz-top <= 200)
  - 刷进障碍：中等体积构件（排除天空球/世界级碰撞/脚下地板），其包围盒垂直包含 pz，
    且水平重叠 -> 需人工复核（可能真刷墙）
"""
import unreal

EL = unreal.EditorLevelLibrary
LOG = "[R9_VERIFY]"
LEVEL = "/Game/XuTang/WhiteBoxScene/WhiteBox_Level_XuTang"
EL.load_level(LEVEL)
actors = EL.get_all_level_actors()
unreal.log(LOG + " total=%d" % len(actors))

loot, solid = [], []
for a in actors:
    try:
        cls = a.get_class().get_name()
        label = a.get_actor_label()
        loc = a.get_actor_location()
        origin, ext = a.get_actor_bounds(False)
    except Exception:
        continue
    is_loot = ("Loot" in cls and label and label[1:].isdigit()
               and (label.startswith("C") or label.startswith("G")))
    if is_loot:
        loot.append((label, cls, loc))
    if cls in ("StaticMeshActor", "BlockingVolume") and ext.x > 50 and ext.y > 50 and ext.z > 50:
        solid.append((label, cls, origin, ext))


def layer_of(label):
    n = int(label[1:])
    if label.startswith("C"):
        return "upper" if n <= 3 else ("middle" if n <= 6 else "lower")
    return "upper" if n <= 4 else ("middle" if n <= 7 else "lower")


def is_world_scale(name, ext):
    # 天空球 / 世界级碰撞：任一半轴 > 300m 视为环境，跳过
    return max(ext.x, ext.y, ext.z) > 30000.0 or "SkySphere" in name


bad = 0
for label, cls, loc in sorted(loot, key=lambda t: (t[0][0], int(t[0][1:]))):
    px, py, pz = loc.x, loc.y, loc.z
    floor, obstacles = [], []
    for sname, scls, org, e in solid:
        if is_world_scale(sname, e):
            continue
        if abs(px - org.x) > e.x + 120 or abs(py - org.y) > e.y + 120:
            continue
        top, bot = org.z + e.z, org.z - e.z
        # 脚下地板：顶面在 pz 下方 0~200cm
        if 0 <= (pz - top) <= 200:
            floor.append((sname, round(top), round(e.x), round(e.y)))
        # 刷进障碍：pz 落在构件体积内（留 ±60cm），且构件不是薄地板
        if (bot - 60) < pz < (top + 60) and (top - bot) > 200:
            obstacles.append((sname, scls, round(e.x), round(e.y), round(e.z), round(top), round(bot)))
    status = "OK" if (floor and not obstacles) else ("NO_FLOOR" if not floor else "CHECK")
    if status != "OK":
        bad += 1
    unreal.log("[R9_VERIFY] %s [%s] @(%.0f,%.0f,%.0f) %s floor=%s obst=%s" % (
        label, layer_of(label), px, py, pz, status,
        floor[:1], obstacles[:4]))

unreal.log(LOG + " SUMMARY suspect=%d / %d loot" % (bad, len(loot)))
unreal.log(LOG + " DONE")
