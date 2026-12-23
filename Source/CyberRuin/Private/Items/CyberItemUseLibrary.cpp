#include "Items/CyberItemUseLibrary.h"

#include "GameFramework/CharacterMovementComponent.h"
#include "Engine/Engine.h"
#include "Engine/World.h"
#include "GameFramework/Pawn.h"
#include "GameFramework/SaveGame.h"
#include "Kismet/GameplayStatics.h"
#include "TimerManager.h"
#include "UObject/UnrealType.h"
#if WITH_EDITOR
#include "EditorBuildUtils.h"
#include "NavigationSystem.h"
#endif

namespace
{
	const TCHAR* const SaveSlot = TEXT("WangMoneySave");
	const TCHAR* const SaveClassPath = TEXT("/Game/Wang/Economy/BP_WangSaveGame.BP_WangSaveGame_C");
	const TCHAR* const CountFields[4] = {
		TEXT("MedGelCount"), TEXT("BatteryCount"), TEXT("ChipCount"), TEXT("CoreCount")
	};
	const TCHAR* const ItemNames[4] = {
		TEXT("医疗凝胶"), TEXT("电池"), TEXT("神经芯片"), TEXT("能量核心")
	};

	int32* FindIntProp(UObject* Obj, const TCHAR* Name)
	{
		if (!Obj) return nullptr;
		FProperty* Prop = Obj->GetClass()->FindPropertyByName(FName(Name));
		if (FIntProperty* IntProp = CastField<FIntProperty>(Prop))
		{
			return IntProp->ContainerPtrToValuePtr<int32>(Obj);
		}
		return nullptr;
	}

	float ReadFloatProp(UObject* Obj, const TCHAR* Name, bool& bOk)
	{
		bOk = false;
		if (!Obj) return 0.f;
		FProperty* Prop = Obj->GetClass()->FindPropertyByName(FName(Name));
		if (FFloatProperty* F = CastField<FFloatProperty>(Prop))
		{
			bOk = true;
			return F->GetPropertyValue_InContainer(Obj);
		}
		if (FDoubleProperty* D = CastField<FDoubleProperty>(Prop))
		{
			bOk = true;
			return static_cast<float>(D->GetPropertyValue_InContainer(Obj));
		}
		return 0.f;
	}

	void WriteFloatProp(UObject* Obj, const TCHAR* Name, float Value)
	{
		if (!Obj) return;
		FProperty* Prop = Obj->GetClass()->FindPropertyByName(FName(Name));
		if (FFloatProperty* F = CastField<FFloatProperty>(Prop))
		{
			F->SetPropertyValue_InContainer(Obj, Value);
		}
		else if (FDoubleProperty* D = CastField<FDoubleProperty>(Prop))
		{
			D->SetPropertyValue_InContainer(Obj, static_cast<double>(Value));
		}
	}
}

FString UCyberItemUseLibrary::UseBagItem(int32 Index)
{
	if (Index < 0 || Index > 3)
	{
		return TEXT("无效的物资");
	}

	UWorld* World = nullptr;
	if (GEngine)
	{
		for (const FWorldContext& Ctx : GEngine->GetWorldContexts())
		{
			if (Ctx.World() && Ctx.WorldType == EWorldType::PIE)
			{
				World = Ctx.World();
				break;
			}
			if (Ctx.World() && !World)
			{
				World = Ctx.World();
			}
		}
	}
	if (!World)
	{
		return TEXT("当前不在游戏中");
	}

	// 1) 读取存档并扣减对应物资数量
	USaveGame* SaveObj = UGameplayStatics::LoadGameFromSlot(SaveSlot, 0);
	UClass* SaveClass = LoadObject<UClass>(nullptr, SaveClassPath);
	if (!SaveObj || !SaveClass || !SaveObj->IsA(SaveClass))
	{
		return TEXT("未找到存档");
	}
	int32* Count = FindIntProp(SaveObj, CountFields[Index]);
	if (!Count || *Count <= 0)
	{
		return FString::Printf(TEXT("%s 数量不足"), ItemNames[Index]);
	}
	--(*Count);
	UGameplayStatics::SaveGameToSlot(SaveObj, SaveSlot, 0);

	// 2) 取玩家与血量/移速属性
	APawn* Player = UGameplayStatics::GetPlayerPawn(World, 0);
	bool bHasHealth = false, bHasMaxHealth = false;
	float Health = ReadFloatProp(Player, TEXT("Health"), bHasHealth);
	float MaxHealth = ReadFloatProp(Player, TEXT("MaxHealth"), bHasMaxHealth);
	UCharacterMovementComponent* Move = Player ? Player->FindComponentByClass<UCharacterMovementComponent>() : nullptr;

	FString Msg;
	switch (Index)
	{
	case 0: // 医疗凝胶：立即恢复 50 生命
	{
		const float Cap = (bHasMaxHealth && MaxHealth > 0.f) ? MaxHealth : 100.f;
		Health = FMath::Min(Cap, Health + 50.f);
		if (bHasHealth) WriteFloatProp(Player, TEXT("Health"), Health);
		Msg = FString::Printf(TEXT("使用%s：恢复 50 生命（当前 %.0f / %.0f）"), ItemNames[Index], Health, Cap);
		break;
	}
	case 1: // 电池：10 秒内移速 +250
	{
		if (Move)
		{
			const float OldSpeed = Move->MaxWalkSpeed;
			Move->MaxWalkSpeed = OldSpeed + 250.f;
			TWeakObjectPtr<UCharacterMovementComponent> WeakMove(Move);
			FTimerHandle Timer;
			World->GetTimerManager().SetTimer(Timer, [WeakMove, OldSpeed]()
			{
				if (WeakMove.IsValid())
				{
					WeakMove->MaxWalkSpeed = OldSpeed;
				}
			}, 10.f, false);
			Msg = TEXT("使用电池：10 秒内移速 +250");
		}
		else
		{
			Msg = TEXT("使用电池：移动加速");
		}
		break;
	}
	case 2: // 神经芯片：最大生命 +25 并回复 25
	{
		MaxHealth += 25.f;
		Health += 25.f;
		if (bHasMaxHealth) WriteFloatProp(Player, TEXT("MaxHealth"), MaxHealth);
		if (bHasHealth) WriteFloatProp(Player, TEXT("Health"), Health);
		Msg = TEXT("使用神经芯片：生命上限 +25，并回复 25 生命");
		break;
	}
	case 3: // 能量核心：生命回满 + 本局移速 +100
	{
		if (bHasHealth && bHasMaxHealth)
		{
			Health = MaxHealth;
			WriteFloatProp(Player, TEXT("Health"), Health);
		}
		if (Move) Move->MaxWalkSpeed += 100.f;
		Msg = TEXT("使用能量核心：生命回满，移速 +100");
		break;
	}
	default:
		Msg = TEXT("已使用");
		break;
	}

	if (GEngine)
	{
		GEngine->AddOnScreenDebugMessage(-1, 3.5f, FColor::Cyan, Msg);
	}
	UE_LOG(LogTemp, Display, TEXT("[UseBagItem] %s"), *Msg);
	return Msg;
}

FString UCyberItemUseLibrary::AddBagItem(int32 Index, int32 Count)
{
	if (Index < 0 || Index > 3 || Count <= 0)
	{
		return TEXT("无效的物资或数量");
	}

	UWorld* World = nullptr;
	if (GEngine)
	{
		for (const FWorldContext& Ctx : GEngine->GetWorldContexts())
		{
			if (Ctx.World() && Ctx.WorldType == EWorldType::PIE)
			{
				World = Ctx.World();
				break;
			}
			if (Ctx.World() && !World)
			{
				World = Ctx.World();
			}
		}
	}
	if (!World)
	{
		return TEXT("当前不在游戏中");
	}

	static const TCHAR* const ItemAssetPaths[4] = {
		TEXT("/Game/XuTang/Items/Data/DA_MedGel.DA_MedGel"),
		TEXT("/Game/XuTang/Items/Data/DA_MilitaryBattery.DA_MilitaryBattery"),
		TEXT("/Game/XuTang/Items/Data/DA_ProtoChip.DA_ProtoChip"),
		TEXT("/Game/XuTang/Items/Data/DA_RelicCore.DA_RelicCore")
	};
	UObject* ItemObj = LoadObject<UObject>(nullptr, ItemAssetPaths[Index]);
	APawn* Player = UGameplayStatics::GetPlayerPawn(World, 0);
	FObjectProperty* CompProp = Player ? FindFProperty<FObjectProperty>(Player->GetClass(), TEXT("BP_InventoryComponent")) : nullptr;
	UObject* CompObj = CompProp ? CompProp->GetObjectPropertyValue_InContainer(Player) : nullptr;
	if (!ItemObj || !CompObj)
	{
		return TEXT("背包组件或物资资产不可用");
	}

	// 反射调用 BP_InventoryComponent.TryAddItem(NewItem, Count)，成功路径自带 EV_AutoSyncBag 同步存档
	UFunction* AddFn = CompObj->FindFunction(TEXT("TryAddItem"));
	if (!AddFn)
	{
		return TEXT("背包没有 TryAddItem 函数");
	}
	uint8* Parms = (uint8*)FMemory::Malloc(AddFn->ParmsSize);
	FMemory::Memzero(Parms, AddFn->ParmsSize);
	for (TFieldIterator<FProperty> It(AddFn); It; ++It)
	{
		FProperty* Prop = *It;
		if (Prop->HasAnyPropertyFlags(CPF_ReturnParm)) continue;
		if (FObjectProperty* ObjProp = CastField<FObjectProperty>(Prop))
		{
			ObjProp->SetObjectPropertyValue_InContainer(Parms, ItemObj);
		}
		else if (FSoftObjectProperty* SoftProp = CastField<FSoftObjectProperty>(Prop))
		{
			SoftProp->SetPropertyValue_InContainer(Parms, FSoftObjectPtr(ItemObj));
		}
		else if (FIntProperty* IntProp = CastField<FIntProperty>(Prop))
		{
			IntProp->SetPropertyValue_InContainer(Parms, Count);
		}
	}
	CompObj->ProcessEvent(AddFn, Parms);
	FMemory::Free(Parms);

	const FString Msg = FString::Printf(TEXT("已添加 %s ×%d"), ItemNames[Index], Count);
	UE_LOG(LogTemp, Display, TEXT("[AddBagItem] %s"), *Msg);
	return Msg;
}

bool UCyberItemUseLibrary::RemoveItemSafe(UObject* Inventory, UObject* Item, int32 Count)
{
	if (!Inventory || !Item || Count <= 0)
	{
		return false;
	}

	// ST_InventoryItem 是蓝图 UserDefinedStruct，运行期字段名带 GUID 后缀
	//（如 ItemData_2_80371C... / Quantity_5_9F86...），必须按前缀匹配。
	auto FindUDTFieldByPrefix = [](const UStruct* S, const TCHAR* Prefix) -> FProperty*
	{
		if (!S) return nullptr;
		for (TFieldIterator<FProperty> It(S); It; ++It)
		{
			if (It->GetName().StartsWith(Prefix)) return *It;
		}
		return nullptr;
	};

	FArrayProperty* ItemsProp = FindFProperty<FArrayProperty>(Inventory->GetClass(), TEXT("Items"));
	FStructProperty* ElemStructProp = ItemsProp ? CastField<FStructProperty>(ItemsProp->Inner) : nullptr;
	FProperty* DataProp = ElemStructProp ? FindUDTFieldByPrefix(ElemStructProp->Struct, TEXT("ItemData")) : nullptr;
	FSoftObjectProperty* DataSoftProp = CastField<FSoftObjectProperty>(DataProp);
	FObjectProperty* DataObjProp = CastField<FObjectProperty>(DataProp);
	FIntProperty* QtyProp = CastField<FIntProperty>(ElemStructProp ? FindUDTFieldByPrefix(ElemStructProp->Struct, TEXT("Quantity")) : nullptr);
	if (!ItemsProp || !ElemStructProp || (!DataSoftProp && !DataObjProp) || !QtyProp)
	{
		UE_LOG(LogTemp, Warning, TEXT("[RemoveItemSafe] 背包 Items/ItemData/Quantity 结构不匹配，取消扣除"));
		return false;
	}

	FScriptArrayHelper ItemsHelper(ItemsProp, ItemsProp->ContainerPtrToValuePtr<void>(Inventory));
	auto GetItemData = [&](uint8* Elem) -> UObject*
	{
		return DataSoftProp
			? DataSoftProp->GetPropertyValue_InContainer(Elem).LoadSynchronous()
			: DataObjProp->GetObjectPropertyValue_InContainer(Elem);
	};

	// 1) 先核对总数量，不足时完全不改动数组
	int32 Total = 0;
	for (int32 Index = 0; Index < ItemsHelper.Num(); ++Index)
	{
		uint8* Elem = ItemsHelper.GetRawPtr(Index);
		if (GetItemData(Elem) == Item)
		{
			Total += FMath::Max(QtyProp->GetPropertyValue_InContainer(Elem), 0);
		}
	}
	if (Total < Count)
	{
		return false;
	}

	// 2) 逆序扣减：删除当前索引不会影响更低索引，避免 ForEachLoop 内 Remove Index 的迭代错位
	int32 Remaining = Count;
	for (int32 Index = ItemsHelper.Num() - 1; Index >= 0 && Remaining > 0; --Index)
	{
		uint8* Elem = ItemsHelper.GetRawPtr(Index);
		if (GetItemData(Elem) != Item)
		{
			continue;
		}
		const int32 Qty = QtyProp->GetPropertyValue_InContainer(Elem);
		if (Qty <= 0)
		{
			ItemsHelper.RemoveValues(Index, 1);
			continue;
		}
		if (Qty <= Remaining)
		{
			ItemsHelper.RemoveValues(Index, 1);
			Remaining -= Qty;
		}
		else
		{
			QtyProp->SetPropertyValue_InContainer(Elem, Qty - Remaining);
			Remaining = 0;
		}
	}
	if (Remaining > 0)
	{
		return false;
	}

	// 3) 与蓝图成功链一致：触发背包→存档同步（项目内暂无对象绑定 OnInventoryChanged）
	if (UFunction* SyncFn = Inventory->FindFunction(TEXT("EV_AutoSyncBag")))
	{
		Inventory->ProcessEvent(SyncFn, nullptr);
	}
	UE_LOG(LogTemp, Display, TEXT("[RemoveItemSafe] 从背包扣除 %s ×%d，剩余 %d 件"), *Item->GetName(), Count, ItemsHelper.Num());
	return true;
}

#if WITH_EDITOR
bool UCyberItemUseLibrary::BuildNavigationPaths(UObject* WorldContextObject)
{
	UWorld* World = WorldContextObject ? WorldContextObject->GetWorld() : nullptr;
	if (!World)
	{
		return false;
	}
	// World Partition 异步加载完成后有时仍残留 AsyncLoadLock(0x20)，导致 Build 被拒；先解除再烘焙
	if (UNavigationSystemV1* NavSys = FNavigationSystem::GetCurrent<UNavigationSystemV1>(World))
	{
		NavSys->RemoveNavigationBuildLock(ENavigationBuildLock::AsyncLoadLock,
			UNavigationSystemV1::ELockRemovalRebuildAction::NoRebuild);
	}
	return FEditorBuildUtils::EditorBuild(World, FBuildOptions::BuildAIPaths);
}
#endif
