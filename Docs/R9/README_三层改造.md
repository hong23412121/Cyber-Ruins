# R9 三层改造说明（2026-12-13）

> 状态：**脚本已改为三层版，关卡摆位待用户在真实 UE 里执行**（headless 无射线，不能作为最终摆位）。

## 1. 为什么要改

用户要求"按三层重新规划"。只读探测（`r9_probe_layers.py`）证实白盒物理上存在三个大地面层，层间距约 100m / 168m，总落差 267m，与此前记录的"Z 跨 280m"吻合：

| 层 | 地面顶面 Z | 巨型地板构件 | XY 中心 / 覆盖 |
| --- | --- | --- | --- |
| 上层（外围，出生点） | z ≈ 6268 | Cube2 | 中心 (−20000, 3400)，724×599m |
| 中层（核心） | z ≈ −3662 | Cube | 中心 (1800, 3400)，527×500m |
| 下层（深处） | z ≈ −20762 | Cube3 + WB_Floor4 | 中心 (2900, 3400)，500×500m |

白盒内确有层间通行构件：`电梯井_框架`（Z −40660~−6840，贯穿中下两层）、`WB_House_Step` / `WB_StepBlock` 台阶、`WB_Catwalk` 栈道——设计上三层是连通的。

## 2. 分层方案（真·三层都要摆）

8 箱 + 10 物资按风险分层，合计不变：

| 层 | 箱 | 物资 | 稀有度定位 | 采样中心 / 环 |
| --- | --- | --- | --- | --- |
| 上层 外围 | C1~C3 | G1~G4 | MedGel / ProtoChip（低） | PlayerStart，五环 40/90/140/190/240m |
| 中层 核心 | C4~C6 | G5~G7 | MilitaryBattery / MedGel（中） | Cube 中心，三环 40/90/140m |
| 下层 深处 | C7~C8 | G8~G10 | RelicCore ×3（高） | Cube3 中心，三环 40/90/140m |

箱子的 LootTable 仍用蓝图默认（Python 构造不了 `ST_LootEntry`），等级差异靠地面物资 `ItemData` 体现。每个箱子照旧立 40m 红色自发光光柱（16 actor），开箱 `bSearched` 后灭灯。

## 3. 改动文件

- `r9_auto_place.py` **v10**：`LAYERS` 三层配置，`sample_layer()` 逐层采样（射线 60cm 容差过滤同层平地 + 3.5m 间距 + 洗牌），label 连续编号 C1~C8 / G1~G10，`ITEM_DA` 按层递进。
- `r9_pie_auto_randomize.py` **v3**：同样的 `LAYERS` 配置，`box_layer()` / `item_layer()` 按编号把 actor 归到各自层，每层独立采样 + 移动，光柱按 C1~C8 配对跟随、开箱灭灯。
- 备份：单层版存为 `*_flat_v9.py` / `*_flat_v2.7.py`（本地 tools 目录）。
- 新增只读探测/校验脚本：`r9_probe_layers.py`、`r9_verify_layers.py`、`r9_place_cmd.py`、`r9_dump_actors.py`。

## 4. 执行顺序（必须在真实 UE GUI 里）

headless（`-run=pythonscript -nullrhi`）下射线全部 MISS，点位走固定层高 fallback，**不能避墙、未做贴地校验**。所以最终摆位必须在用户自己打开的 UE 里做：

1. 关掉 PIE，打开副本关卡 `/Game/XuTang/WhiteBoxScene/WhiteBox_Level_XuTang`。
2. Output Log 切 Python 模式，执行编辑器三层摆位（射线生效，会避墙贴地并保存关卡）：
   ```python
   import runpy; runpy.run_path(r"C:\Users\lenovo\Cyber-Ruins\Docs\R9\r9_auto_place.py")
   ```
3. 看日志确认三层各自 `flat spots` 命中、`spawn C1..C8 / G1..G10`、三个层 Z 分别 ≈6268 / −3662 / −20762、无 WARN。
4. 重新注册 PIE 每局随机脚本（先停 PIE）：
   ```python
   import runpy; runpy.run_path(r"C:\Users\lenovo\Cyber-Ruins\Docs\R9\r9_pie_auto_randomize.py")
   ```
5. 按 Play，验证 `relocated 8 boxes + 10 items`，三层各有箱子物资、光柱跟随、开箱灭灯。

## 5. 已知限制

- 打包成 exe 后每局自动随机不生效（编辑器 PIE 方案），正式版要 C++ GameMode（方案 B）。
- 白盒阶段中下层没有可交互电梯/楼梯模型，玩家靠 WASD 可能走不到——验收三层时可能要飞过去/传送查看。正式图有电梯后按设计连通。
- 箱子 T1~T4 差异化做不了（Python 构造不了 `ST_LootEntry`），等级靠物资 `ItemData`。
