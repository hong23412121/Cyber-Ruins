# R9 · 白盒物资摆放与随机化落地方案（候选点半随机版）

> 生成：2026-12-13 18:45 ｜ 改版：18:55（用户拍板走「候选点半随机」）｜ **落地：20:03（v6 脚本全绿，散布扩大到 92×104m，见下）**
> 目标关卡：`/Game/Mao/WhiteBoxScene/WhiteBox_Level`（256 个外部 Actor，构件锚点已核实）
> 美术：先用现有 Mesh，R1 到位后只换 Mesh，点位与配置不动

---

## ⭐ 落地实况（2026-12-13 21:41，v9.1 加量版 8箱+10物资 + PIE v2.7.1，最终收尾，以此为准）

> **最终状态（用户「随机多一点」+「半空修复」，21:41 实测全绿）**：数量 5 箱+6 物资 → **8 箱+10 物资**，贴地、光柱引导、开箱灭灯、退出不崩全部通过。
> - `r9_auto_place.py` **v9.1**：`KEEP_BOXES=8 / KEEP_ITEMS=10`，**不再随机销毁**（全留），8 箱各立红光（16 个 beacon actor）；地面容差 **400→60cm**（v9.1，剔除台阶/墙垛误判）。
> - `r9_pie_auto_randomize.py` **v2.7.1**：常量同步 8/10，箱子/物资按 label 排序与 Pole1~8 稳定配对；地面容差同步 60cm；保留 v2.6 全部防崩/不误伤碰撞修复。
> - **21:41 实证日志**：`flat spots 59/139` → `found / relocated 8 boxes + 10 items + 16 beacons` → 8 行 `pair` **Z 全 6272** → 8 行 `align dx=0 dy=0` → `PIE exited, disarm` + **0 崩溃**。
> - **执行顺序**（换布局时）：① 停 PIE → 跑 v9.1 编辑器脚本重摆并保存 → ② 重新注册 v2.7.1 → ③ 按 Play。⚠️ 若只改随机布局、不改关卡存的数量，**只重注册 v2.7.1 即可**（关卡里 v9 摆的箱子本就贴地）。
> - **半空 bug 根因**：白盒台阶/墙垛顶面法线朝上但高出主地面 110cm，原 400cm 容差误判成平地 → 箱子落台面、柱底悬空；60cm 容差修复。
> - 打包成 exe 后每局自动随机仍需方案 B（C++ GameMode）；当前 A 仅编辑器 PIE 有效。

以下 20:37 v7 记录为历史迭代实证（散布/贴地/拾取修复等结论仍有效）：

原「按白盒构件锚点逐个手摆」的方案**已被脚本替代**——手摆时构件 pivot 高度天差地别（实测 Z 从 -20850 到 7440，XY 跨 3 公里），射线打到屋顶，无法可靠贴地。最终用 `tools/r9_auto_place.py` **v7** 一把摆好，UE 日志实证全绿。

**迭代链**：v5 贴地成功但挤在 27×28m → v6 扩到 92×104m（60m 五环）→ 用户仍嫌不够遍布 → `r9_probe_flat_area.py` 探测证实**出生点周围 300m 全是同层平地（365/384=95.1%，z≈6268）**，60m 只是人为上限 → **v7 改为五环 40/90/140/190/240m × 16 角度 = 80 候选，射线过滤平地 + 3.5m 最小间距 + 洗牌取 18**，散布扩大到 **462×373m**，真正遍布，同时保持贴地。v7 还把拾取修复内建（spawn 时直接把 InteractSphere 40→180cm），一个脚本搞定。

| 项 | 实际结果 |
| --- | --- |
| 摆放中心 | **PlayerStart (-62010, 4360)**，离出生点 **40~240m** 五环散布 |
| 散布跨度 | **X 461.7m（−84183~−38010）× Y 372.7m（−14275~22995）**——真正遍布地图，v6 才 92×104m |
| 平地过滤 | 射线命中 `z=6267.5`，**flat spots 77/80（96%）、spaced spots 77**，18 个物体 **Z 全 = 6272~6274**（统一贴地，无 −20845/47445 乱值） |
| 拾取球 | v7 内建修复：`pickup fixed: G1~G10 radius=180`（v6 时代的 40cm 难捡问题已并入脚本，不用再单独跑 `r9_fix_pickup.py`） |
| 数量 | v7/v8：spawn 8 箱 + 10 物资 → 随机销毁 → 留 5 箱 + 6 物资。**v9（21:30 起）**：全留 **8 箱 + 10 物资**，不再销毁 |
| ItemData | G1~G10 全设好；**G6/G10 = DA_RelicCore**（稀有度差异靠地面物资体现） |
| LootTable | 8 箱用**蓝图默认**（MedGel 0.6 / Battery 0.35 / Chip 0.15，能出货）；T1~T4 实例差异化降级（Python 构造不了 `ST_LootEntry`） |
| 关卡蓝图 BeginPlay 每局随机 | 未做（Python 接不了 K2 节点），白盒验收靠**每次重跑脚本重新随机**代替 |
| 提交 | HEAD 仍 `18a5964`，改动只在本地关卡，`__ExternalActors__` 与共享 umap 均未提交 |

**怎么重新随机**：UE Output Log（Python 模式）执行 `import runpy; runpy.run_path(r"D:\搜打撤\UE5_主角与物资_落地包\tools\r9_auto_place.py")` → 先清旧再重摆，日志确认 `v7 DONE` + 无 WARN。每次洗牌不同，位置分布会变。**想调散布大小**：改脚本顶部 `RINGS_M`（米）一个数即可，如 `(30,70,110,150)` 收窄或 `(60,120,180,240,300)` 铺更远。

**路标脚本（20:43 追加）**：v7 铺到 462×373m 后用户反馈"跑半天只找到一个箱子"——**不是 bug**（5 箱都在、功能正常），但箱子两两平均间隔 212m（走速 6m/s 要走 35 秒），且白盒是空旷平地无参照物，白方块没法用肉眼定位。用户拍板走**加视觉路标，保持大范围**。新增 `tools/r9_add_beacons.py`：给当前保留的 5 个箱子上方各立一根 **30m 发光高柱 + 顶部光球**（`/Engine/BasicShapes/Cylinder`/`Sphere` + 材质 `M_EnergyPillar`，关碰撞不挡交互射线），label 用独立前缀 `R9_Beacon*`（主脚本清旧只删 `BP_LootContainer`/`BP_LootItem`，**不会误删路标**），重跑先清旧路标再重建、不残留。日志实证 `found 5` → `beacon 1~5` 各 2 actors → `total 10` → `level saved` + `DONE`、0 WARN。
- **用法**：UE Python 模式执行 `import runpy; runpy.run_path(r"D:\搜打撤\UE5_主角与物资_落地包\tools\r9_add_beacons.py")`
- ⚠️ **顺序依赖**：每次重跑 `r9_auto_place.py` 重摆箱子后，**必须再跑一次路标脚本**（箱子位置变了，旧柱子还在原地）。
- 正式图有建筑掩体后，删掉这些柱子即可（重跑路标脚本会先清旧）。

### PIE 验收实况（20:28）

| 项 | 结果 |
| --- | --- |
| GameMode | 白盒关卡默认没绑 GameMode → 进 PIE 角色不是 BP_Player。**已在 World Settings → GameMode Override 选 `BP_CyberGameMode`**（只本地，不提交），脚本重跑不动此设置 |
| 箱子交互 | 日志实证 4 箱 `容器交互OK`→`LootSearch`→结算成功；按 E 读条、出货、变暗、防重复均正常 |
| 物资拾取 | 原"激光瞄着捡不起来"→ 根因是 `BP_LootItem.InteractSphere` **半径仅 40cm（碰撞预设本就是 Custom，通道没问题）**。修复后 →180cm，用户实测**明显好捡** ✅。**v7 已内建此修复**（`pickup fixed: G1~G10 radius=180`），重跑脚本自动生效 |
| 分类混淆 | 箱子=读条开箱、物资=Pick up，都是白方块易混——不是 bug |

ℹ️ `tools/r9_fix_pickup.py` 是一次性独立修复脚本（只改当前关卡实例，蓝图 CDO 没改成）。**v7 已把同样的修复合并进 `r9_auto_place.py`**，重摆时自动修好，日常不用再单独跑 fix 脚本；fix 脚本保留作单独排障备用。

**下一步**：全巡检（见 §5 清单）+ 提交边界检查。若老师/自己坚持要箱子按 T1~T4 差异化出货，只能手动在实例 Details 配 `LootTableNew`（§3 表格仍有效），或后续写 C++ 生成结构体。

> 以下 §0~§6 为原方案，保留作配置参考与正式图迁移依据；**点位/坐标表已被上面的实况取代**。

---

## 0. 结论先行

| 项 | 决定 |
| --- | --- |
| 位置怎么随机 | **候选点半随机**：手工摆 8 箱 + 10 物资候选点（全部确认离墙 ≥100cm），关卡蓝图 `BeginPlay` 随机销毁多余的，每局留 5 箱 + 6 物资 |
| 为什么不纯随机 | 白盒墙/柱/载具/台阶密布，纯随机坐标会刷进墙里或够不着 → 直接违反 R9「不刷墙、可拾取」；写带射线校验的生成器改动量远大于摆点 |
| 箱子里出什么 | **已随机**：R3 的 `ST_LootEntry` 掷骰链（Chance + MinCount/MaxCount）早就在跑，本次不改蓝图，只配实例 |
| 「等级」怎么落 | 用各 `DA_*` 自带 `Rarity` 体现，T1~T4 拉开高低档占比；不动 Core 共享枚举 |
| 谁操作 UE | 我这边启动不了 GUI → 本文件给可照抄配置和逐步指令，你在 UE 里做 |
| 蓝图改不改 | **不改任何蓝图资产**。随机保留逻辑写在 `WhiteBox_Level` 的**关卡蓝图**里 |

> ⚠️ **共享文件红线**：`WhiteBox_Level.umap` 是 Mao 的关卡，动手前群里约窗口；`__ExternalActors__` 按约定**不提交**；提交只带自己 `Content/XuTang/**`，绝不用 `git add -A`。

---

## 1. R9 三件事拆解

| 要求 | 已有实现 | 本次动作 |
| --- | --- | --- |
| 箱子/物资摆放位置 | 蓝图已可用，Interact 通道已配 | 摆 8 箱 + 10 物资候选点；关卡蓝图随机留 5 箱 + 6 物资 |
| 随机种类/数量/等级 | R3 掷骰链已实现 | 每个候选点实例 Override `LootTableNew`，按 §3 模板 |
| 巡检不刷墙、可拾取 | 射线 250cm + Interact 阻挡 | 每个候选点都要过 §5 巡检（离墙 ≥100cm、三方向 E 命中） |

> 注意：因为候选点会被随机销毁，验收时**每个候选点都要摆到位并巡检**，不能只检查被留下的那几个。

---

## 2. 候选点规划（按白盒真实构件锚定）

> 用法：Outliner 搜「锚点构件」→ 选中 → `F` 聚焦 → 在旁边摆。单位厘米（300 = 3 米），Scale 一律 `1,1,1`。

### 2.1 箱子候选点 C1~C8

| # | 区域 | 锚点构件（Outliner 可搜） | 相对位置 | LootTable 模板 |
| --- | --- | --- | --- | --- |
| C1 | 生活/医疗区 | `WB_House_Skylight` | 屋内靠墙内侧，离墙 ≥100cm | T1 医疗箱 |
| C2 | 核心工业区 | `SM_B_CoreReactor_01` | 反应堆侧后方，避开通道中线 | T2 军用箱 |
| C3 | 散点 A | `WB_Box_Tall` | 箱体旁开阔地，离箱 ≥80cm | T3 普通箱 |
| C4 | 散点 B | `WB_Vehicle_Truck` | 载具背风面 | T3 普通箱 |
| C5 | 深层稀有点 | `SM_EnergyCoreTower` | 塔基/栈道下，最深可达位 | T4 稀有箱 |
| C6 | 栈道巡逻线 | `WB_Catwalk` | 栈道下方地面，不卡柱 | T3 普通箱 |
| C7 | 生活区次点 | `WB_House_Step` | 台阶旁平地（**别放台阶上**） | T1 医疗箱 |
| C8 | 工业次点 | `SM_B_HallColumn_01` | 柱后，离柱 ≥80cm | T3 普通箱 |

> 8 选 5：稀有箱 C5 不保底（被留下概率 5/8 = 62.5%）。验收时多开几次 PIE 覆盖即可；若实机觉得稀有箱消失影响体验，后续给 C5 加 Actor Tag `Keep` 做保底（§7.5）。

### 2.2 地面物资候选点 G1~G10

| # | 锚点构件 | 相对位置 | ItemData |
| --- | --- | --- | --- |
| G1 | `WB_Floor` 开阔处 | 出生点附近 ≤500cm | `DA_MedGel` |
| G2 | `WB_Podium` | 基座侧面，不压台面 | `DA_ProtoChip` |
| G3 | `SM_B_HallColumn_01` | 柱后，离柱 ≥80cm | `DA_MilitaryBattery` |
| G4 | `WB_House_Chamfer` | 房屋转角外侧 | `DA_MedGel` |
| G5 | `WB_StepBlock` | 台阶旁平地 | `DA_ProtoChip` |
| G6 | `SM_EnergyCoreTower` | 塔基外围，离塔 ≥120cm | `DA_RelicCore` |
| G7 | `WB_Box_Container` | 箱体另一侧 | `DA_MedGel` |
| G8 | `WB_Vehicle_APC` | 载具车尾 | `DA_MilitaryBattery` |
| G9 | `WB_RoofBlock` 下方 | 屋檐下开阔地 | `DA_ProtoChip` |
| G10 | `WB_Tower` | 塔基外侧，离塔 ≥100cm | `DA_RelicCore` |

> 10 选 6，每局地面物资分布都不同。

---

## 3. LootTable 配置表（实例 Override，可直接抄）

> 变量是 **`LootTableNew`**（`ST_LootEntry` 数组，R3 建的），**不是**旧 `LootTable`。
> 关卡中选中容器实例 → Details 搜 `Loot Table New` → `+` 添加元素 → 逐条填。
> 等级列是设计意图，不用填字段——条目里的 `ItemData` 自带 `Rarity`。

### T1 医疗箱（C1 / C7）

| ItemData | Chance | MinCount | MaxCount | 等级意图 |
| --- | --- | --- | --- | --- |
| `DA_MedGel` | 0.85 | 1 | 3 | 低档为主，量足 |
| `DA_ProtoChip` | 0.15 | 1 | 1 | 小概率中高档 |

### T2 军用箱（C2）

| ItemData | Chance | MinCount | MaxCount | 等级意图 |
| --- | --- | --- | --- | --- |
| `DA_MilitaryBattery` | 0.65 | 1 | 2 | 中档主力 |
| `DA_ProtoChip` | 0.40 | 1 | 1 | 高档常客 |
| `DA_RelicCore` | 0.12 | 1 | 1 | 低概率顶级 |

### T3 普通箱（C3 / C4 / C6 / C8）

| ItemData | Chance | MinCount | MaxCount | 等级意图 |
| --- | --- | --- | --- | --- |
| `DA_MedGel` | 0.60 | 1 | 2 | 低档兜底 |
| `DA_MilitaryBattery` | 0.30 | 1 | 1 | 偶尔中档 |
| `DA_ProtoChip` | 0.15 | 1 | 1 | 少见高档 |

### T4 稀有箱（C5）

| ItemData | Chance | MinCount | MaxCount | 等级意图 |
| --- | --- | --- | --- | --- |
| `DA_RelicCore` | 0.50 | 1 | 1 | 顶级为主 |
| `DA_ProtoChip` | 0.70 | 1 | 2 | 高档保底 |
| `DA_MedGel` | 0.20 | 1 | 1 | 少量补给 |

### 配置硬规则

- `Chance` 0~1，掷骰是 `Random Float(0,1) < Chance`；全不命中也是正常空箱，`bSearched` 照样置 true。
- `MinCount ≤ MaxCount`，都 ≥1（Count=0 会让 `TryAddItem` 白跑）。
- 军用箱满命中约 4×1 + 0.8×2 + 8×1 ≈ 17.6kg，不会超背包 30kg。
- 8 个候选点**都要配**，因为不知道哪个会被留下。

---

## 4. UE 手把手（8 步，逐步做）

### Step 1 · 准备
1. 群里说「我要在 WhiteBox_Level 摆物资候选点，占用 X 分钟，先别动这张图」。
2. 你自己双击 `CyberRuin.uproject` 打开 UE（我启动的 GUI 会被沙箱杀）。
3. 内容浏览器打开 `/Game/Mao/WhiteBoxScene/` → 双击 `WhiteBox_Level`（默认进的是主菜单关，黑屏正常）。
4. Outliner 搜 `WB_House_Skylight` → 选中 → 视口按 `F` 聚焦。

### Step 2 · 摆 8 个箱子候选点
1. 拖 `BP_LootContainer` 到关卡，按 §2.1 逐个摆（Outliner 搜锚点名 → `F` 聚焦）。
2. **摆位四件套**（每个都查）：
   - Location 别让箱子中心嵌进墙/柱；
   - Scale = `1,1,1`；
   - Mesh 槽位必须有网格（显示「无」→ PIE 隐形）；
   - 「Actor 在游戏中隐藏」**不勾**。
3. 建议命名：选中实例 → Details 顶部改名 `C1`~`C8`（方便后面巡检和回填）。

### Step 3 · 给 8 个候选点配 LootTable
- 选中实例 → Details 搜 `Loot Table New` → 按 §3 抄：C1/C7=T1，C2=T2，C3/C4/C6/C8=T3，C5=T4。
- `Search Seconds` 保持默认 3（差异化读条不是 R9 要求）。

### Step 4 · 关卡蓝图写随机保留逻辑（核心）
1. 工具栏 **Blueprint → Open Level Blueprint**（打开 `WhiteBox_Level` 的关卡蓝图）。
2. 从 `Event BeginPlay` 拖出，按下面搭两段：

**第一段：箱子 8 选 5**
```
Event BeginPlay
 → Get All Actors of Class (Actor Class = BP_LootContainer)
 → For Loop (First=0, Last = ArrayLength - 6)   ← 删 3 个，留 5 个
     Loop Body:
       Random Integer in Range (Min=0, Max=ArrayLength - 1)
       → Get (数组, Index)
       → Destroy Actor
       → Remove Index (数组, 同一个 Index)
```
> `ArrayLength` 每一步都要重新从数组拿 `Length` 引脚，别用固定值；`Get`/`Remove Index` 必须用同一个随机 Index。

**第二段：地面物资 10 选 6**
```
Event BeginPlay
 → Get All Actors of Class (Actor Class = BP_LootItem)
 → For Loop (First=0, Last = ArrayLength - 7)   ← 删 4 个，留 6 个
     Loop Body: 同上（Random Integer → Get → Destroy → Remove Index）
```

3. 编译 → 保存关卡（`Ctrl+S`）。

### Step 5 · 摆 10 个地面物资候选点
1. 拖 `BP_LootItem` 到关卡，按 §2.2 摆，实例改名 `G1`~`G10`。
2. 每个实例 Details 设 `Item Data` = 表里的 DA。
3. 同样查四件套；别贴墙放（墙边 ≤60cm 角色站不进射线起点）、别放台阶上。

### Step 6 · PIE 验收随机与内容
1. 连开 PIE **5 次**，每次看关卡里实际留下几个箱子/物资：应稳定为 5 箱 + 6 物资，且分布不同。
2. 任选一个留下的箱子走近按 `E`：读条起 → 出货/空箱正常 → 变暗灰 → 重复按 E 被拦截。
3. 多次重开搜同一位置的箱子：出物组合要变（R3 掷骰生效）。
4. 多开几次直到看到 C5 稀有箱被留下（约 62.5%），搜它要能出 `DA_RelicCore`；普通箱 C3 不出。

### Step 7 · 全量巡检（R9 的「不刷墙可拾取」）
对**全部 8 + 10 个候选点**（不只是被留下的）：
1. 三方向靠近按 E：读条能起 = 射线命中；任一方向 MISS → 往开阔处挪 50~100cm。
2. 底部贴地、不悬空、不半埋；地面物资不在台阶/载具碰撞体里。
3. 背包塞满时搜箱 → 物资掉在容器旁且**能捡起来**（埋地就后续给 Spawn Location Z+80）。
4. 把实际 Location 回填 §6。

### Step 8 · 收尾
- 保存关卡 + 蓝图；检查 `__ExternalActors__` 没进暂存区；群里说一声摆完了。

---

## 5. 验收清单（做完逐条勾）

- [ ] 8 箱 + 10 地面物资候选点全部摆好、命名 C1~C8 / G1~G10
- [ ] 关卡蓝图随机保留逻辑编译通过：每局稳定留 5 箱 + 6 物资
- [ ] 重开 PIE 5 次，留下的点位组合不同
- [ ] 8 个候选点 `LootTableNew` 已按 T1~T4 配好，Chance/Min/Max 无越界
- [ ] 同箱重开 PIE 5 次，出物组合 ≥2 种（随机种类/数量生效）
- [ ] C5 稀有箱能出 RelicCore，C3 普通箱不出（等级差异生效）
- [ ] 全部候选点离墙 ≥100cm，三方向按 E 均能命中（不刷墙/可拾取）
- [ ] 地面物资 E 可拾取；超重掉地的物资可回收
- [ ] 箱子搜完变暗、重复搜刮被拦截（R2 回归）
- [ ] PIE 日志无新报错；坐标已回填 §6
- [ ] `__ExternalActors__` 未入暂存区

---

## 6. 坐标回填表（PIE 验收后填）

| 点位 | 构件锚点 | 实际 Location (X,Y,Z) | 模板 | 巡检结果 |
| --- | --- | --- | --- | --- |
| C1 | `WB_House_Skylight` |  | T1 |  |
| C2 | `SM_B_CoreReactor_01` |  | T2 |  |
| C3 | `WB_Box_Tall` |  | T3 |  |
| C4 | `WB_Vehicle_Truck` |  | T3 |  |
| C5 | `SM_EnergyCoreTower` |  | T4 |  |
| C6 | `WB_Catwalk` |  | T3 |  |
| C7 | `WB_House_Step` |  | T1 |  |
| C8 | `SM_B_HallColumn_01` |  | T3 |  |
| G1~G10 | 见 §2.2 |  | — |  |

---

## 7. 风险与回退

1. **共享关卡冲突**：改前群里约窗口；改后留在 `dev-xu`，别直接推 main。
2. **`__ExternalActors__` 不提交**：关卡里的 Actor 会生成外部文件，全部留本地。
3. **R1 模型替换**：正式模型到位后只改 Mesh 与 Icon，点位与 LootTable 不用重做。
4. **掉地埋箱**：若掉地物资看不见，需回 `BP_LootContainer` 把 Spawn Location 的 Z+80（下一轮改动）。
5. **稀有箱不保底**：C5 每局 62.5% 出现。若实机体验差，给 C5 加 Actor Tag `Keep`，关卡蓝图里先把带 `Keep` 的实例从随机池剔除（不 Destroy），再对剩余 7 个做 4 选删。
6. **`Get All Actors of Class` 时机**：关卡蓝图 BeginPlay 跑在所有 Actor 初始化之后，拿得到全部候选点；若实测拿到 0 个，改成 `Delay 0.1s` 后再取。
