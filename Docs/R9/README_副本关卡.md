# R9 自有副本关卡说明

本目录记录徐唐自己的 R9 白盒验收副本。共享关卡 `/Game/Mao/WhiteBoxScene/WhiteBox_Level` 未作为本提交内容。

## 副本关卡

- 关卡路径：`/Game/XuTang/WhiteBoxScene/WhiteBox_Level_XuTang`
- 来源：复制自本地已摆好 R9 的 `/Game/Mao/WhiteBoxScene/WhiteBox_Level`
- GameMode Override：`/Game/XuTang/Characters/BP_CyberGameMode`
- 内容：8 个 `BP_LootContainer`、10 个 `BP_LootItem`、16 个红色光柱 Actor
- 外部 Actor：完整复制，290 个文件，引用已指向 `/Game/__ExternalActors__/XuTang/WhiteBoxScene/WhiteBox_Level_XuTang`
- 红光材质：`/Game/XuTang/Materials/M_BeaconRed`

## 用法

1. 打开 `/Game/XuTang/WhiteBoxScene/WhiteBox_Level_XuTang`。
2. 在编辑器中按 Play 验收搜刮、拾取、红光引导与开箱灭灯。
3. 每局 PIE 自动随机需要注册 `r9_pie_auto_randomize.py` 回调；编辑器 Python 模式执行：

```python
import runpy; runpy.run_path(r"C:\Users\lenovo\Cyber-Ruins\Docs\R9\r9_pie_auto_randomize.py")
```

4. 需要重摆/换布局时，先退出 PIE，再运行 `r9_auto_place.py`；注意该脚本目前直接操作当前打开的编辑器关卡，执行前请确认打开的是徐唐副本关卡。

## 提交边界

- 提交：徐唐副本 `.umap`、徐唐外部 Actor、红光材质、R9 脚本与说明。
- 未提交：Mao 原关卡 `Content/Mao/WhiteBoxScene/WhiteBox_Level.umap`、Mao 外部 Actor、其它半成品或未相关改动。
- 打包 exe 后每局自动随机仍需要 C++ GameMode 方案；本副本只保证编辑器 PIE 验收可用。
