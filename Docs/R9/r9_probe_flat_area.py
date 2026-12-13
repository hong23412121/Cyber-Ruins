r"""
R9 同层平地可铺范围探测脚本（只读，不改关卡、不保存、不动蓝图）

用法（Output Log 切 Python 模式）：
  import runpy; runpy.run_path(r"D:\搜打撤\UE5_主角与物资_落地包\tools\r9_probe_flat_area.py")

作用：以 PlayerStart 为中心，从 0m 到 300m 每 20m 一环、每环 24 个角度射线下探，
      统计每环命中"同层平地"(法线 z>0.8 且高度差<4m)的点数，输出可铺半径建议。
      只打印日志，不修改任何东西。
"""
import unreal
import math

EL = unreal.EditorLevelLibrary
SL = unreal.SystemLibrary
LOG = "[R9_PROBE]"


def log(m):
    unreal.log(LOG + " " + str(m))


def warn(m):
    unreal.log_warning(LOG + " WARN " + str(m))


def trace_ground(world, x, y, z_ref, up=500.0, down=3500.0):
    try:
        res = SL.line_trace_single(
            world,
            unreal.Vector(x, y, z_ref + up), unreal.Vector(x, y, z_ref - down),
            unreal.TraceTypeQuery.TRACE_TYPE_QUERY1,
            False, [], unreal.DrawDebugTrace.NONE, True
        )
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
        return (float(p.z), nz) if p is not None else None
    except Exception as e:
        warn("trace failed: " + str(e))
        return None


def main():
    log("=== flat area probe START (read-only) ===")
    world = EL.get_editor_world()
    if not world:
        warn("no editor world")
        return

    ps = next((a for a in EL.get_all_level_actors()
               if "PlayerStart" in a.get_class().get_name()), None)
    if not ps:
        warn("PlayerStart not found")
        return
    psl = ps.get_actor_location()
    px, py, pz = psl.x, psl.y, psl.z
    log("PlayerStart: (%.0f, %.0f, %.0f)" % (px, py, pz))

    g = trace_ground(world, px, py, pz)
    ground_z = g[0] if g else pz
    log("ground Z: %.1f (%s)" % (ground_z, "raycast" if g else "fallback"))

    angles = 24
    radius_m = list(range(0, 301, 20))  # 0~300m
    ring_stats = []
    for r_m in radius_m:
        r = float(r_m * 100)
        legal = 0
        zs = []
        for k in range(angles):
            ang = math.radians(k * (360.0 / angles))
            x = px + math.cos(ang) * r
            y = py + math.sin(ang) * r
            hit = trace_ground(world, x, y, ground_z)
            if hit and abs(hit[0] - ground_z) < 400.0:
                legal += 1
                zs.append(hit[0])
        pct = 100.0 * legal / angles
        zr = ("%.0f~%.0f" % (min(zs), max(zs))) if zs else "-"
        log("ring %3dm: legal %2d/%d (%5.1f%%)  z=%s" % (r_m, legal, angles, pct, zr))
        ring_stats.append((r_m, legal, pct))

    # 建议：从内向外，连续 legal >= 12/24 (50%) 的最大半径
    max_ok = 0
    for r_m, legal, pct in ring_stats:
        if legal >= angles // 2:
            max_ok = r_m
        elif r_m > 60:
            break  # 首次掉到 50% 以下就停（内圈可能边缘偶尔不足）
    log("--- SUGGEST safe radius (>=50%% flat): %dm ---" % max_ok)

    # 全环统计
    total_legal = sum(s[1] for s in ring_stats)
    total_cells = len(ring_stats) * angles
    log("total legal: %d / %d (%.1f%%)" %
        (total_legal, total_cells, 100.0 * total_legal / total_cells))
    log("=== flat area probe DONE (nothing changed) ===")


main()
