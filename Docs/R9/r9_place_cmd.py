r"""commandlet wrapper: 加载副本关卡后跑 v10 三层摆位脚本"""
import unreal
import runpy

LEVEL = "/Game/XuTang/WhiteBoxScene/WhiteBox_Level_XuTang"
ok = unreal.EditorLevelLibrary.load_level(LEVEL)
unreal.log("[R9_PLACE_CMD] load_level %s -> %s" % (LEVEL, ok))
unreal.log("[R9_PLACE_CMD] world=%s actors=%d" % (
    unreal.EditorLevelLibrary.get_editor_world(),
    len(unreal.EditorLevelLibrary.get_all_level_actors())))
runpy.run_path(r"D:\搜打撤\UE5_主角与物资_落地包\tools\r9_auto_place.py")
unreal.log("[R9_PLACE_CMD] wrapper done")
