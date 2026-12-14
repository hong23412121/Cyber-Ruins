r"""
R9 三层结构探测脚本（只读：不改关卡、不保存、不动 Actor）

用法（Output Log Python 模式）：
  import runpy; runpy.run_path(r"D:\搜打撤\UE5_主角与物资_落地包\tools\r9_probe_layers.py")

作用（纯静态，不依赖射线，commandlet -nullrhi 下也能跑）：
  1. 遍历关卡全部 Actor，记录类名/label/位置/包围盒
  2. 找出"地板类"大平面 Actor（XY 跨度大、Z 薄），取其顶面 Z
  3. 把所有顶面 Z 聚类成高度带（层），输出每层的 Z 中心、XY 覆盖范围、代表构件
  4. 输出全部 StaticMeshActor 的 Z 分布，辅助判断层
"""
import unreal
from collections import defaultdict

EL = unreal.EditorLevelLibrary
LOG = "[R9_LAYERS]"


def log(m):
    unreal.log(LOG + " " + str(m))


def warn(m):
    unreal.log_warning(LOG + " WARN " + str(m))


def cluster(values, tol):
    """把一组数值按相邻容差聚类，返回 [(中心, [值...]), ...] 按中心升序"""
    if not values:
        return []
    vals = sorted(values)
    groups = [[vals[0]]]
    for v in vals[1:]:
        if v - groups[-1][-1] <= tol:
            groups[-1].append(v)
        else:
            groups.append([v])
    return [(sum(g) / len(g), g) for g in groups]


def main():
    log("=== 3-layer structure probe START (read-only, static) ===")
    world = EL.get_editor_world()
    if not world:
        warn("no editor world")
        return

    actors = EL.get_all_level_actors()
    log("total actors: %d" % len(actors))

    ps = next((a for a in actors if "PlayerStart" in a.get_class().get_name()), None)
    if ps:
        psl = ps.get_actor_location()
        log("PlayerStart: (%.0f, %.0f, %.0f)" % (psl.x, psl.y, psl.z))

    # 收集所有 actor 的 (loc, bounds)
    records = []
    per_class = defaultdict(int)
    for a in actors:
        cls = a.get_class().get_name()
        per_class[cls] += 1
        try:
            loc = a.get_actor_location()
            origin, extent = a.get_actor_bounds(False)
        except Exception:
            continue
        records.append({
            "cls": cls, "label": a.get_actor_label(),
            "lx": loc.x, "ly": loc.y, "lz": loc.z,
            "ox": origin.x, "oy": origin.y, "oz": origin.z,
            "ex": extent.x, "ey": extent.y, "ez": extent.z,
        })

    log("--- class histogram (top 25) ---")
    for cls, n in sorted(per_class.items(), key=lambda kv: -kv[1])[:25]:
        log("  %3d  %s" % (n, cls))

    # 地板类：XY 都 > 400cm，Z 厚度 < min(XY)*0.25
    floors = [r for r in records if r["ex"] > 400 and r["ey"] > 400
              and r["ez"] < min(r["ex"], r["ey"]) * 0.25]
    log("--- floor-like actors: %d (XY>400cm, thin Z) ---" % len(floors))
    for r in sorted(floors, key=lambda r: r["oz"] + r["ez"]):
        log("  topZ=%8.0f  locZ=%8.0f  centerXY=(%7.0f,%7.0f)  extent=(%6.0f,%6.0f,%5.0f)  %s  [%s]" % (
            r["oz"] + r["ez"], r["lz"], r["ox"], r["oy"],
            r["ex"], r["ey"], r["ez"], r["label"], r["cls"]))

    # 地板顶面 Z 聚类（容差 500cm = 5m）
    log("--- floor top-Z clusters (tol=500cm) => candidate LAYERS ---")
    for zc, zvals in cluster([r["oz"] + r["ez"] for r in floors], 500.0):
        grp = [r for r in floors if any(abs((r["oz"] + r["ez"]) - z) < 1e-6 for z in zvals)]
        xs = [r["ox"] for r in grp]
        ys = [r["oy"] for r in grp]
        labels = [r["label"] for r in grp][:8]
        log("LAYER topZ~%.0f  floors=%d  Zrange=%.0f~%.0f  X=%.0f~%.0f  Y=%.0f~%.0f  reps=%s" % (
            zc, len(grp), min(zvals), max(zvals), min(xs), max(xs), min(ys), max(ys), labels))

    # 所有 StaticMeshActor 的 loc Z 聚类（容差 500cm）
    log("--- StaticMeshActor location-Z clusters (tol=500cm) ---")
    sma = [r for r in records if r["cls"] == "StaticMeshActor"]
    for zc, zvals in cluster([r["lz"] for r in sma], 500.0):
        log("  Zband center=%8.0f  n=%3d  range=%.0f~%.0f" % (zc, len(zvals), min(zvals), max(zvals)))

    # BlockingVolume（隐形碰撞墙）Z 聚类
    log("--- BlockingVolume location-Z clusters (tol=500cm) ---")
    bv = [r for r in records if r["cls"] == "BlockingVolume"]
    for zc, zvals in cluster([r["lz"] for r in bv], 500.0):
        log("  Zband center=%8.0f  n=%3d  range=%.0f~%.0f" % (zc, len(zvals), min(zvals), max(zvals)))

    log("=== 3-layer structure probe DONE (nothing changed) ===")


main()
