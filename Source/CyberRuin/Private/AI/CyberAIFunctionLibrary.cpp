#include "AI/CyberAIFunctionLibrary.h"

#include "Engine/World.h"
#include "GameFramework/Actor.h"
#include "GameFramework/Pawn.h"
#include "NavigationSystem.h"
#include "UObject/UnrealType.h"

namespace
{
	UNavigationSystemV1* GetNavSys(const UObject* ContextObject)
	{
		UWorld* World = ContextObject ? ContextObject->GetWorld() : nullptr;
		return World ? FNavigationSystem::GetCurrent<UNavigationSystemV1>(World) : nullptr;
	}
}

bool UCyberAIFunctionLibrary::WarpToNearestNavigable(AActor* Actor, float SearchRadius)
{
	if (!Actor)
	{
		return false;
	}
	UNavigationSystemV1* NavSys = GetNavSys(Actor);
	if (!NavSys)
	{
		return false;
	}

	const FVector From = Actor->GetActorLocation();
	FNavLocation Out;

	// 先试原地投影（多数卡死只差一步），失败再随机找近旁可达点
	if (NavSys->ProjectPointToNavigation(From, Out) ||
		NavSys->GetRandomPointInNavigableRadius(From, SearchRadius, Out))
	{
		return Actor->TeleportTo(Out.Location, Actor->GetActorRotation());
	}
	return false;
}

bool UCyberAIFunctionLibrary::ValidateSpawnPoint(const UObject* WorldContextObject, const FVector& Desired, FVector& OutSpawn)
{
	UNavigationSystemV1* NavSys = GetNavSys(WorldContextObject);
	if (!NavSys)
	{
		return false;
	}

	FNavLocation Out;
	if (NavSys->ProjectPointToNavigation(Desired, Out))
	{
		OutSpawn = Out.Location;
		return true;
	}

	UE_LOG(LogTemp, Warning, TEXT("[赛博遗迹AI] 刷怪点不在导航网格上，跳过刷怪: %s"), *Desired.ToString());
	return false;
}

bool UCyberAIFunctionLibrary::GetFlankPoint(const AActor* Target, float FlankDistance, float SampleArcDegrees, FVector& OutPoint)
{
	if (!Target)
	{
		return false;
	}
	UNavigationSystemV1* NavSys = GetNavSys(Target);
	if (!NavSys)
	{
		return false;
	}

	// 目标背后扇形上取 7 个候选：从正背后（180°）中心向外对称外扩，投影到导航网格，
	// 取第一个成功的（背后死角优先）。注意 SampleArcDegrees 是半弧：取样范围 180°±SampleArcDegrees。
	const FVector TargetLocation = Target->GetActorLocation();
	const FVector Facing = Target->GetActorForwardVector().GetSafeNormal2D();
	const float HalfArc = FMath::Max(SampleArcDegrees, 1.f);

	for (int32 CandidateIndex = 0; CandidateIndex < 7; ++CandidateIndex)
	{
		// 顺序：0°→±1/3 弧→±2/3 弧→±整弧，正背后永远最先试
		const int32 Ring = (CandidateIndex + 1) / 2;
		const float Sign = (CandidateIndex % 2 == 0) ? 1.f : -1.f;
		const float Degrees = 180.f + Sign * Ring * (HalfArc / 3.f);
		const FVector Candidate = TargetLocation + Facing.RotateAngleAxis(Degrees, FVector::UpVector).GetSafeNormal2D() * FlankDistance;

		FNavLocation Out;
		// 投影距离校验：投影点离候选 >150cm 说明被墙/箱子挤到了障碍另一侧的 navmesh（穿墙投影），
		// 走过去必然绕大圈甚至贴墙卡住——弃用，换下一个候选
		if (NavSys->ProjectPointToNavigation(Candidate, Out)
			&& FVector::Dist2D(Out.Location, Candidate) <= 150.f)
		{
			OutPoint = Out.Location;
			return true;
		}
	}
	return false;
}

bool UCyberAIFunctionLibrary::ApplyDamageToActor(AActor* Target, float Amount, AActor* Causer)
{
	if (!Target || Amount <= 0.f)
	{
		return false;
	}

	// BPI_Damageable 是蓝图接口（无 C++ 侧 UInterface）：动态加载接口类，按名在目标类上找接口函数实现
	static UClass* DamageableInterface = LoadObject<UClass>(nullptr, TEXT("/Game/Core/Interfaces/BPI_Damageable.BPI_Damageable_C"));
	if (!DamageableInterface || !Target->GetClass()->ImplementsInterface(DamageableInterface))
	{
		return false;
	}

	UFunction* Fn = Target->FindFunction(TEXT("ApplyDamage"));
	if (!Fn || Fn->ParmsSize <= 0)
	{
		return false;
	}

	// 参数缓冲按函数参数布局填充（签名探查实锤：double Amount + Actor Causer；按属性类型自适应，兼容签名微调）
	uint8* Parms = (uint8*)FMemory::Malloc(Fn->ParmsSize);
	FMemory::Memzero(Parms, Fn->ParmsSize);
	for (TFieldIterator<FProperty> It(Fn); It; ++It)
	{
		FProperty* Prop = *It;
		if (Prop->HasAnyPropertyFlags(CPF_ReturnParm))
		{
			continue;
		}
		if (FDoubleProperty* DoubleProp = CastField<FDoubleProperty>(Prop))
		{
			DoubleProp->SetPropertyValue_InContainer(Parms, static_cast<double>(Amount));
		}
		else if (FFloatProperty* FloatProp = CastField<FFloatProperty>(Prop))
		{
			FloatProp->SetPropertyValue_InContainer(Parms, Amount);
		}
		else if (FIntProperty* IntProp = CastField<FIntProperty>(Prop))
		{
			IntProp->SetPropertyValue_InContainer(Parms, FMath::RoundToInt(FMath::Max(Amount, 1.f)));
		}
		else if (FObjectProperty* ObjProp = CastField<FObjectProperty>(Prop))
		{
			ObjProp->SetObjectPropertyValue_InContainer(Parms, Causer);
		}
	}
	Target->ProcessEvent(Fn, Parms);
	FMemory::Free(Parms);
	return true;
}

FName UCyberAIFunctionLibrary::StealMostValuableItem(APawn* Target)
{
	if (!Target)
	{
		return NAME_None;
	}

	// 1. 目标 Pawn 上的背包组件（探查实锤：BP_Player.BP_InventoryComponent，ObjectProperty）
	FObjectProperty* CompProp = FindFProperty<FObjectProperty>(Target->GetClass(), TEXT("BP_InventoryComponent"));
	UObject* CompObj = CompProp ? CompProp->GetObjectPropertyValue_InContainer(Target) : nullptr;
	if (!CompObj)
	{
		UE_LOG(LogTemp, Display, TEXT("[审计官] %s 没有背包组件，勾取臂落空"), *GetNameSafe(Target));
		return NAME_None;
	}

	// 2. 背包 Items 数组（ST_InventoryItem{ ItemData(SoftObject→DA_LootItemBase), Quantity(int) }）
	FArrayProperty* ItemsProp = FindFProperty<FArrayProperty>(CompObj->GetClass(), TEXT("Items"));
	FStructProperty* ElemStructProp = ItemsProp ? CastField<FStructProperty>(ItemsProp->Inner) : nullptr;
	FSoftObjectProperty* DataProp = ElemStructProp ? FindFProperty<FSoftObjectProperty>(ElemStructProp->Struct, TEXT("ItemData")) : nullptr;
	FIntProperty* QtyProp = ElemStructProp ? FindFProperty<FIntProperty>(ElemStructProp->Struct, TEXT("Quantity")) : nullptr;
	if (!ItemsProp || !ElemStructProp || !DataProp || !QtyProp)
	{
		UE_LOG(LogTemp, Display, TEXT("[审计官] %s 的背包结构与预期不符（缺 Items/ItemData/Quantity），勾取臂落空"), *GetNameSafe(Target));
		return NAME_None;
	}

	FScriptArrayHelper ItemsHelper(ItemsProp, ItemsProp->ContainerPtrToValuePtr<void>(CompObj));

	// 3. 遍历找总价值最高的一件（DA_LootItemBase.Value × Quantity）
	UObject* BestItemData = nullptr;
	int32 BestQuantity = 0;
	int64 BestTotalValue = 0;
	for (int32 Index = 0; Index < ItemsHelper.Num(); ++Index)
	{
		uint8* Elem = ItemsHelper.GetRawPtr(Index);
		UObject* ItemData = DataProp->GetPropertyValue_InContainer(Elem).LoadSynchronous();
		if (!ItemData)
		{
			continue;
		}
		FUInt64Property* ValueProp = FindFProperty<FUInt64Property>(ItemData->GetClass(), TEXT("Value"));
		const int64 ItemValue = ValueProp ? static_cast<int64>(ValueProp->GetPropertyValue_InContainer(ItemData)) : 0;
		const int32 Quantity = FMath::Max(QtyProp->GetPropertyValue_InContainer(Elem), 1);
		const int64 TotalValue = ItemValue * Quantity;
		if (TotalValue > BestTotalValue)
		{
			BestTotalValue = TotalValue;
			BestItemData = ItemData;
			BestQuantity = Quantity;
		}
	}

	if (!BestItemData)
	{
		UE_LOG(LogTemp, Display, TEXT("[审计官] %s 背包是空的，勾取臂落空"), *GetNameSafe(Target));
		return NAME_None;
	}

	// 4. 调 BP_InventoryComponent.RemoveItem(Item, Count) 移除（蓝图函数反射调用）
	UFunction* RemoveFn = CompObj->FindFunction(TEXT("RemoveItem"));
	if (!RemoveFn)
	{
		UE_LOG(LogTemp, Display, TEXT("[审计官] %s 的背包没有 RemoveItem 函数，勾取臂落空"), *GetNameSafe(Target));
		return NAME_None;
	}

	uint8* Parms = (uint8*)FMemory::Malloc(RemoveFn->ParmsSize);
	FMemory::Memzero(Parms, RemoveFn->ParmsSize);
	for (TFieldIterator<FProperty> It(RemoveFn); It; ++It)
	{
		FProperty* Prop = *It;
		if (Prop->HasAnyPropertyFlags(CPF_ReturnParm))
		{
			continue;
		}
		if (FObjectProperty* ObjProp = CastField<FObjectProperty>(Prop))
		{
			ObjProp->SetObjectPropertyValue_InContainer(Parms, BestItemData);
		}
		else if (FIntProperty* IntProp = CastField<FIntProperty>(Prop))
		{
			IntProp->SetPropertyValue_InContainer(Parms, BestQuantity);
		}
	}
	CompObj->ProcessEvent(RemoveFn, Parms);
	FMemory::Free(Parms);

	UE_LOG(LogTemp, Warning, TEXT("[审计官] 勾取臂从 %s 背包抢走最贵物品 %s ×%d（总价 %lld）"),
		*GetNameSafe(Target), *BestItemData->GetName(), BestQuantity, BestTotalValue);
	return BestItemData->GetFName();
}
