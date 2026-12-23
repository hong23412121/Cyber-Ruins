#pragma once

#include "CoreMinimal.h"
#include "Kismet/BlueprintFunctionLibrary.h"
#include "CyberItemUseLibrary.generated.h"

/**
 * 背包物资使用效果库（用户定稿：物资必须有可感知的使用效果）。
 * 0=MedGel 医疗凝胶 / 1=Battery 电池 / 2=Chip 神经芯片 / 3=Core 能量核心
 */
UCLASS()
class CYBERRUIN_API UCyberItemUseLibrary : public UBlueprintFunctionLibrary
{
	GENERATED_BODY()

public:
	/** 使用背包第 Index 种物资，扣存档数量并立即生效；返回给玩家的中文提示 */
	UFUNCTION(BlueprintCallable, Category = "Inventory|Use")
	static FString UseBagItem(int32 Index);

	/** 向背包添加第 Index 种物资（走 TryAddItem 并触发自动同步）；返回中文提示 */
	UFUNCTION(BlueprintCallable, Category = "Inventory|Use")
	static FString AddBagItem(int32 Index, int32 Count);

	/**
	 * 安全扣除背包中指定物资（替代 BP_InventoryComponent.RemoveItem 的循环内删除缺陷）。
	 * 兼容 ST_InventoryItem 蓝图 UDT 字段名带 GUID 后缀，逆序扣减避免索引错位，成功后触发 EV_AutoSyncBag。
	 */
	UFUNCTION(BlueprintCallable, Category = "Inventory")
	static bool RemoveItemSafe(UObject* Inventory, UObject* Item, int32 Count);

#if WITH_EDITOR
	/** 编辑器内执行 Build Paths 烘焙导航数据块（避免运行时重建 20s 卡顿）；仅编辑器有效 */
	UFUNCTION(BlueprintCallable, Category = "Editor")
	static bool BuildNavigationPaths(UObject* WorldContextObject);
#endif
};
