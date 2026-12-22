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
};
