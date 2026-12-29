#include "AI/CyberAIFunctionLibrary.h"
#include "Items/CyberItemUseLibrary.h"

#include "Engine/World.h"
#include "GameFramework/Actor.h"
#include "GameFramework/Character.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "GameFramework/Controller.h"
#include "GameFramework/DamageType.h"
#include "GameFramework/Pawn.h"
#include "Kismet/GameplayStatics.h"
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

	// 三步：原地紧投影（150 窗口）→ 原地宽投影（500 窗口——12-22 哨兵实锤站在 ~90cm 高的大道具顶上：
	// 紧窗口水平够不着网格、GetRandomPointInNavigableRadius 默认垂直窗口 250 也够不着胶囊中心 → 全灭）→
	// 随机可达点兜底
	if (NavSys->ProjectPointToNavigation(From, Out, FVector(150.f, 150.f, 1000.f)) ||
		NavSys->ProjectPointToNavigation(From, Out, FVector(500.f, 500.f, 1000.f)) ||
		NavSys->GetRandomPointInNavigableRadius(From, SearchRadius, Out))
	{
		// 悬浮怪（Flying 模式）解卡传送保持自身高度：投影点在地面 NavMesh 平面，
		// 直接传会把悬空怪拉回地面（观感 = 落地 + 闪现）
		FVector TargetLoc = Out.Location;
		if (const ACharacter* Char = Cast<ACharacter>(Actor))
		{
			if (Char->GetCharacterMovement() && Char->GetCharacterMovement()->MovementMode == MOVE_Flying)
			{
				TargetLoc.Z = From.Z;
			}
		}
		return Actor->TeleportTo(TargetLoc, Actor->GetActorRotation());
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
	// 12-13 距离回退：整圈全被挡（背后是墙/NavMesh 边界，小测试关卡高发）时依次收缩 70%/50%/35% 圈再试，
	// 全灭才报失败——固定单圈取样时"绕后取点失败"刷屏，掠食者永远进不了背刺（12-13 日志实锤）
	const FVector TargetLocation = Target->GetActorLocation();
	const FVector Facing = Target->GetActorForwardVector().GetSafeNormal2D();
	const float HalfArc = FMath::Max(SampleArcDegrees, 1.f);
	static constexpr float DistanceScales[] = { 1.f, 0.7f, 0.5f, 0.35f };

	for (const float DistanceScale : DistanceScales)
	{
		const float RingDistance = FlankDistance * DistanceScale;
		for (int32 CandidateIndex = 0; CandidateIndex < 7; ++CandidateIndex)
		{
			// 顺序：0°→±1/3 弧→±2/3 弧→±整弧，正背后永远最先试
			const int32 Ring = (CandidateIndex + 1) / 2;
			const float Sign = (CandidateIndex % 2 == 0) ? 1.f : -1.f;
			const float Degrees = 180.f + Sign * Ring * (HalfArc / 3.f);
			const FVector Candidate = TargetLocation + Facing.RotateAngleAxis(Degrees, FVector::UpVector).GetSafeNormal2D() * RingDistance;

			FNavLocation Out;
			// 投影距离校验：投影点离候选 >150cm 说明被墙/箱子挤到了障碍另一侧的 navmesh（穿墙投影），
			// 走过去必然绕大圈甚至贴墙卡住——弃用，换下一个候选。
			// 显式大窗口 (150,150,1000)：引擎默认只有 (50,50,250)，而候选点 Z = 目标 Actor 位置（胶囊中心，
			// x4 玩家离地约 +380）——超 250 窗口则所有候选投影必败 = "背后全被挡"假象（12-13 引擎源码实锤，
			// 掠食者绕后从没成功过的真因，与背后有没有网格无关）
			if (NavSys->ProjectPointToNavigation(Candidate, Out, FVector(150.f, 150.f, 1000.f))
				&& FVector::Dist2D(Out.Location, Candidate) <= 150.f)
			{
				OutPoint = Out.Location;
				return true;
			}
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

	// 击退（12-12 用户定稿：血量系统就绪前的受击反馈）：目标被弹离攻击者，视觉可感知"被打到了"。
	// 不依赖伤害接口——接口未实现（玩家侧血量未做）也照弹
	if (Causer)
	{
		if (ACharacter* CharTarget = Cast<ACharacter>(Target))
		{
			const FVector KnockDir = (Target->GetActorLocation() - Causer->GetActorLocation()).GetSafeNormal2D();
			CharTarget->LaunchCharacter(KnockDir * 800.f + FVector(0.f, 0.f, 200.f), true, true);
		}
	}

	// BPI_Damageable 是蓝图接口（无 C++ 侧 UInterface）：动态加载接口类，按名在目标类上找接口函数实现
	static UClass* DamageableInterface = LoadObject<UClass>(nullptr, TEXT("/Game/Core/Interfaces/BPI_Damageable.BPI_Damageable_C"));
	if (!DamageableInterface || !Target->GetClass()->ImplementsInterface(DamageableInterface))
	{
		// 引擎伤害兜底（12-22 用户实锤：故障体敌我不分打其他怪不掉血——怪没实现 BPI_Damageable）：
		// 走 UGameplayStatics::ApplyDamage → 怪的 OnTakeAnyDamage → HandlePawnDamaged → ApplyHit 真扣血。
		// 玩家实现接口走蓝图通路；怪走本通路——怪打怪伤害闭环（审计官力场/裁决者护盾照常各自接管）
		AController* InstigatorController = nullptr;
		if (const APawn* CauserPawn = Cast<APawn>(Causer))
		{
			InstigatorController = CauserPawn->GetController();
		}
		UGameplayStatics::ApplyDamage(Target, Amount, InstigatorController, Causer, UDamageType::StaticClass());
		return true;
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

	// 2. 背包 Items 数组（ST_InventoryItem{ ItemData, Quantity }）
	// 注意：ST_InventoryItem 是蓝图 UserDefinedStruct，运行期 FProperty 名带 GUID 后缀
	//（实锤 ItemData_2_80371C... / Quantity_5_9F86...），精确按 "ItemData" 查会恒为空，故按前缀匹配。
	auto FindUDTFieldByPrefix = [](const UStruct* S, const TCHAR* Prefix) -> FProperty*
	{
		if (!S) return nullptr;
		for (TFieldIterator<FProperty> It(S); It; ++It)
		{
			if (It->GetName().StartsWith(Prefix)) return *It;
		}
		return nullptr;
	};
	FArrayProperty* ItemsProp = FindFProperty<FArrayProperty>(CompObj->GetClass(), TEXT("Items"));
	FStructProperty* ElemStructProp = ItemsProp ? CastField<FStructProperty>(ItemsProp->Inner) : nullptr;
	FProperty* DataProp = ElemStructProp ? FindUDTFieldByPrefix(ElemStructProp->Struct, TEXT("ItemData")) : nullptr;
	FSoftObjectProperty* DataSoftProp = CastField<FSoftObjectProperty>(DataProp);
	FObjectProperty* DataObjProp = CastField<FObjectProperty>(DataProp);
	FIntProperty* QtyProp = CastField<FIntProperty>(ElemStructProp ? FindUDTFieldByPrefix(ElemStructProp->Struct, TEXT("Quantity")) : nullptr);
	if (!ItemsProp || !ElemStructProp || (!DataSoftProp && !DataObjProp) || !QtyProp)
	{
		UE_LOG(LogTemp, Warning, TEXT("[审计官] %s 的背包结构与预期不符（Items=%s, Elem=%s, ItemDataSoft=%d, ItemDataObj=%d, Quantity=%s），勾取臂落空"),
			*GetNameSafe(Target),
			ItemsProp ? *ItemsProp->GetClass()->GetName() : TEXT("null"),
			ElemStructProp ? *GetNameSafe(ElemStructProp->Struct) : TEXT("null"),
			DataSoftProp ? 1 : 0, DataObjProp ? 1 : 0,
			QtyProp ? *QtyProp->GetClass()->GetName() : TEXT("null"));
		if (ElemStructProp)
		{
			for (TFieldIterator<FProperty> It(ElemStructProp->Struct); It; ++It)
			{
				UE_LOG(LogTemp, Display, TEXT("[审计官]   ST 字段 %s : %s"), *It->GetName(), *It->GetClass()->GetName());
			}
		}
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
		UObject* ItemData = DataSoftProp
			? DataSoftProp->GetPropertyValue_InContainer(Elem).LoadSynchronous()
			: DataObjProp->GetObjectPropertyValue_InContainer(Elem);
		if (!ItemData)
		{
			continue;
		}
		FUInt64Property* ValueU64 = FindFProperty<FUInt64Property>(ItemData->GetClass(), TEXT("Value"));
		FIntProperty* ValueInt = FindFProperty<FIntProperty>(ItemData->GetClass(), TEXT("Value"));
		FDoubleProperty* ValueDbl = FindFProperty<FDoubleProperty>(ItemData->GetClass(), TEXT("Value"));
		const int64 ItemValue = ValueU64 ? static_cast<int64>(ValueU64->GetPropertyValue_InContainer(ItemData))
			: ValueInt ? static_cast<int64>(ValueInt->GetPropertyValue_InContainer(ItemData))
			: ValueDbl ? static_cast<int64>(ValueDbl->GetPropertyValue_InContainer(ItemData)) : 0;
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

	// 4. 复用背包安全扣减（与 BP_InventoryComponent.RemoveItem 同一条 C++ 底层路径）
	if (!UCyberItemUseLibrary::RemoveItemSafe(CompObj, BestItemData, BestQuantity))
	{
		return NAME_None;
	}

	UE_LOG(LogTemp, Warning, TEXT("[审计官] 勾取臂从 %s 背包抢走最贵物品 %s ×%d（总价 %lld）"),
		*GetNameSafe(Target), *BestItemData->GetName(), BestQuantity, BestTotalValue);
	return BestItemData->GetFName();
}

namespace
{
	/** 当前正在被长按 E 搜索的物资箱 → 搜索者（仅蜂群读取，普通怪物不感知） */
	TMap<TWeakObjectPtr<const AActor>, TWeakObjectPtr<AActor>> GActiveLootSearches;
}

void UCyberAIFunctionLibrary::NotifyLootSearchStarted(AActor* LootContainer, AActor* Searcher)
{
	if (!IsValid(LootContainer) || !IsValid(Searcher))
	{
		return;
	}
	GActiveLootSearches.Add(LootContainer, Searcher);
	UE_LOG(LogTemp, Display, TEXT("[开箱联动] %s 开始搜索，附近蜂群被吸引"), *LootContainer->GetName());
}

void UCyberAIFunctionLibrary::NotifyLootSearchStopped(AActor* LootContainer)
{
	if (!IsValid(LootContainer))
	{
		return;
	}
	GActiveLootSearches.Remove(LootContainer);
}

bool UCyberAIFunctionLibrary::IsLootBeingSearched(const AActor* LootContainer, AActor*& OutSearcher)
{
	OutSearcher = nullptr;
	if (!IsValid(LootContainer))
	{
		return false;
	}
	if (const TWeakObjectPtr<AActor>* Found = GActiveLootSearches.Find(LootContainer))
	{
		if (Found->IsValid())
		{
			OutSearcher = Found->Get();
			return true;
		}
		GActiveLootSearches.Remove(LootContainer);
	}
	return false;
}
