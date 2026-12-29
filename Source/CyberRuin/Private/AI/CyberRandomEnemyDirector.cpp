#include "AI/CyberRandomEnemyDirector.h"

#include "AI/CyberAIFunctionLibrary.h"
#include "AI/PatrolRouteComponent.h"
#include "AI/SwarmHive.h"
#include "UI/LootHoldInteractManager.h"
#include "Components/CapsuleComponent.h"
#include "Engine/PointLight.h"
#include "Engine/TargetPoint.h"
#include "NavMesh/NavMeshBoundsVolume.h"
#include "EngineUtils.h"
#include "Engine/World.h"
#include "Components/PointLightComponent.h"
#include "Components/StaticMeshComponent.h"
#include "GameFramework/Pawn.h"
#include "GameFramework/PlayerStart.h"
#include "NavigationSystem.h"
#include "TimerManager.h"

namespace
{
	/** EnemyType → 怪壳 BP 资产路径（与 CyberEnemySpawner 同源表） */
	const TCHAR* GetDirectorEnemyAssetPath(ECyberSpawnerEnemy Type)
	{
		switch (Type)
		{
		case ECyberSpawnerEnemy::Sentinel:  return TEXT("/Game/XuTang/BP_Enemy_Sentinel.BP_Enemy_Sentinel_C");
		case ECyberSpawnerEnemy::Predator:  return TEXT("/Game/XuTang/BP_Enemy_Predator.BP_Enemy_Predator_C");
		case ECyberSpawnerEnemy::Arbiter:   return TEXT("/Game/XuTang/BP_Enemy_Arbiter.BP_Enemy_Arbiter_C");
		case ECyberSpawnerEnemy::Glitch:    return TEXT("/Game/XuTang/BP_Enemy_Glitch.BP_Enemy_Glitch_C");
		case ECyberSpawnerEnemy::Auditor:   return TEXT("/Game/XuTang/BP_Enemy_Auditor.BP_Enemy_Auditor_C");
		case ECyberSpawnerEnemy::SwarmHive: return TEXT("/Game/XuTang/BP_SwarmHive.BP_SwarmHive_C");
		default:                            return nullptr;
		}
	}

	/** 层地板高度（12-16 探查实锤：顶层 6270 / 二(地下一)层 -3662 / 地下二层 -20758） */
	constexpr float TopFloorZ = 6270.f;
	constexpr float MidFloorZ = -3662.f;
	constexpr float BottomFloorZ = -20758.f;

	/** 层归属判定容差：收紧到 400cm，避免命中夹层平台/天桥造成箱子悬浮在楼层之间 */
	constexpr float LayerZTolerance = 400.f;

	/** 战利品锚点路径 */
	const TCHAR* const LootContainerAssetPath = TEXT("/Game/XuTang/Items/BP_LootContainer.BP_LootContainer_C");
	const TCHAR* const LootItemAssetPath = TEXT("/Game/XuTang/Items/BP_LootItem.BP_LootItem_C");

	/** 大范围投影 + 常规校验：PlayerStart 悬空 11m（徐的摆放），默认投影搜索范围
	 * （NavData DefaultQueryExtent，百 cm 级）够不着 1170cm 垂直差 → 先 2000cm 立方体投影到导航面再走 ValidateSpawnPoint */
	bool ValidateSpawnPointWideExtent(const UObject* WorldContext, const FVector& Desired, FVector& OutPoint)
	{
		UNavigationSystemV1* NavSys = FNavigationSystem::GetCurrent<UNavigationSystemV1>(WorldContext->GetWorld());
		if (!NavSys)
		{
			return false;
		}
		FNavLocation Projected;
		if (!NavSys->ProjectPointToNavigation(Desired, Projected, FVector(2000.f, 2000.f, 2000.f)))
		{
			return false;
		}
		return UCyberAIFunctionLibrary::ValidateSpawnPoint(WorldContext, Projected.Location, OutPoint);
	}
}

ACyberRandomEnemyDirector::ACyberRandomEnemyDirector()
{
	PrimaryActorTick.bCanEverTick = false;

	// 12-29 用户定稿：普通怪与物资箱完全解绑、正常巡逻；蜂群仅通过「绑定物资箱」生成
	TopPool = { ECyberSpawnerEnemy::Glitch, ECyberSpawnerEnemy::Sentinel, ECyberSpawnerEnemy::Arbiter };
	MidPool = { ECyberSpawnerEnemy::Glitch, ECyberSpawnerEnemy::Sentinel, ECyberSpawnerEnemy::Arbiter };
}

void ACyberRandomEnemyDirector::BeginPlay()
{
	Super::BeginPlay();

	UWorld* World = GetWorld();
	if (!World)
	{
		return;
	}

	// 12-23 切图加载优化：BeginPlay 正处于 LoadMap 同步帧，此时导航网格尚未就绪，
	// 同步执行 RandomizeLoot + 刷怪会长时间卡住“深入探索”切图。
	// 导航改为运行时异步生成后，轮询等待导航构建完成再布防（带超时兜底），全程不阻塞切图。
	TWeakObjectPtr<ACyberRandomEnemyDirector> WeakThis(this);
	FTimerDelegate PollDelegate;
	float Elapsed = 0.f;
	PollDelegate.BindLambda([WeakThis, Elapsed]() mutable
	{
		if (!WeakThis.IsValid()) return;
		UWorld* W = WeakThis->GetWorld();
		UNavigationSystemV1* NavSys = W ? FNavigationSystem::GetCurrent<UNavigationSystemV1>(W) : nullptr;
		Elapsed += 0.4f;
		const bool bNavReady = NavSys && !NavSys->IsNavigationBeingBuiltOrLocked(WeakThis.Get());
		if (bNavReady || Elapsed >= 45.f)
		{
			if (W) W->GetTimerManager().ClearTimer(WeakThis->StartupTimerHandle);
			UE_LOG(LogTemp, Display, TEXT("[Director] 导航就绪（等待 %.1fs，ready=%d），开始布防"), Elapsed, bNavReady ? 1 : 0);
			WeakThis->RunDirector();
		}
	});
	World->GetTimerManager().SetTimer(StartupTimerHandle, PollDelegate, 0.4f, true, FMath::Max(StartupDelay, 0.05f));
}

void ACyberRandomEnemyDirector::RunDirector()
{
	if (bDirectorStarted) return;
	bDirectorStarted = true;
	const double T0 = FPlatformTime::Seconds();
	UWorld* World = GetWorld();
	if (!World)
	{
		return;
	}

	// 长按 E 开箱管理器（靠近提示 + 3 秒长按 + 仅蜂群联动）
	{
		bool bHasHoldMgr = false;
		for (TActorIterator<ALootHoldInteractManager> It(World); It; ++It) { bHasHoldMgr = true; break; }
		if (!bHasHoldMgr)
		{
			World->SpawnActor<ALootHoldInteractManager>();
		}
	}

	// ===== 12-17 隔离测试模式：三批（哨兵+故障体 / 掠食者+蜂群 / 裁决者+审计官）12-22 全部验收通过 =====
	// 已改 false 恢复随机布防（12-22 用户定稿大规模版：顶层 25 / 二层 50 / 底层审计官居中）。
	// 隔离代码保留备查——再要单怪验证改回 true 即可。
	static constexpr bool bIsolationTestMode = false;
	if (bIsolationTestMode)
	{
		DebugSpawnBesidePlayerStart();
		return;
	}

	// ---------- 每局随机重排战利品（统一尺寸/蓝辉光/地下二层禁箱/出生点保护） ----------
	if (bRandomizeLoot)
	{
		RandomizeLoot();
	}

	// ---------- 锚点收集（各层战利品位置，运行时找——徐挪箱子无需改配置） ----------
	TArray<FVector> TopContainers, TopItems, MidContainers, MidItems;
	CollectAnchors(TopFloorZ, TopContainers, TopItems);
	CollectAnchors(MidFloorZ, MidContainers, MidItems);
	TArray<FVector> TopAnchors = TopContainers;  TopAnchors.Append(TopItems);
	TArray<FVector> MidAnchors = MidContainers;  MidAnchors.Append(MidItems);
	UE_LOG(LogTemp, Display, TEXT("[Director] 锚点：顶层 %d（箱 %d）/ 二层 %d（箱 %d）"),
		TopAnchors.Num(), TopContainers.Num(), MidAnchors.Num(), MidContainers.Num());

	// ---------- 类型预算（12-29 用户定稿：普通怪全层独立巡逻，与物资箱彻底解绑） ----------
	int32 GlitchLeft = GlitchBudget;
	int32 SwarmLeft = 0; // SwarmHive 不再作为普通怪独立刷，仅由绑定物资箱生成
	int32 SentinelLeft = SentinelBudget;
	int32 ArbiterLeft = MaxArbiterPerMatch;

	int32 TopSpawned = 0;
	int32 MidSpawned = 0;
	int32 FailedPoints = 0;
	SpawnRoamingEnemies(TopFloorZ, TopPool, TopRoamingEnemyCount,
		GlitchLeft, SwarmLeft, SentinelLeft, ArbiterLeft, TopSpawned, FailedPoints);
	SpawnRoamingEnemies(MidFloorZ, MidPool, MidRoamingEnemyCount,
		GlitchLeft, SwarmLeft, SentinelLeft, ArbiterLeft, MidSpawned, FailedPoints);

	// ---------- 仅蜂群与物资箱有联系：在部分箱子旁放绑定蜂巢 ----------
	UClass* BoxClass = LoadObject<UClass>(nullptr, LootContainerAssetPath);
	TArray<AActor*> TopBoxes, MidBoxes;
	if (BoxClass)
	{
		for (TActorIterator<AActor> It(World, BoxClass); It; ++It)
		{
			const float Z = It->GetActorLocation().Z;
			if (FMath::Abs(Z - TopFloorZ) < LayerZTolerance) TopBoxes.Add(*It);
			else if (FMath::Abs(Z - MidFloorZ) < LayerZTolerance) MidBoxes.Add(*It);
		}
	}
	SpawnLootBoundHives(TopBoxes, TopLootHiveCount);
	SpawnLootBoundHives(MidBoxes, MidLootHiveCount);

	// ---------- 掠食者固定刷（12-22 用户定稿："掠食者不属于普通怪了"）——顶层/二层各 1 只 ----------
	// relentless 追杀（锁定无视遮挡 + 距家 20000 放弃）在 AIC 层实现，BP_AIC_Predator 烘开
	{
		FVector PredatorPoint;
		if (FindSpawnPoint(TopAnchors, PredatorPoint))
		{
			SpawnEnemy(ECyberSpawnerEnemy::Predator, PredatorPoint);
		}
		if (FindSpawnPoint(MidAnchors, PredatorPoint))
		{
			SpawnEnemy(ECyberSpawnerEnemy::Predator, PredatorPoint);
		}
	}

	// 底层审计官：固定 1 只站第三层中心（12-22 用户定稿 8544,-4987,-18970）。
	// 大范围投影贴导航：底层地板有高差（中心 ~-18970 vs 旧探查值 -20762），默认 250cm 窗口可能够不着
	{
		FVector AuditorPoint;
		if (ValidateSpawnPointWideExtent(this, AuditorSpawnPoint, AuditorPoint))
		{
			SpawnEnemy(ECyberSpawnerEnemy::Auditor, AuditorPoint);
		}
		else
		{
			UE_LOG(LogTemp, Warning, TEXT("[Director] 审计官出生点投影失败（第三层中心无导航？），本局不刷"));
		}
	}

	// ---------- 第二批：哨兵 + 独立巡逻点（用户定稿分批次） ----------
	const TArray<FVector> SentinelsToSpawn = PendingSentinelPoints;
	const auto SpawnSentinelWave = [this, SentinelsToSpawn]()
	{
		for (const FVector& Point : SentinelsToSpawn)
		{
			SpawnSentinelWithPatrol(Point);
		}
	};
	if (SecondWaveDelay > 0.f)
	{
		GetWorldTimerManager().SetTimerForNextTick([SpawnSentinelWave, Delay = SecondWaveDelay, World]()
		{
			FTimerHandle WaveTimer;
			World->GetTimerManager().SetTimer(WaveTimer, SpawnSentinelWave, Delay, false);
		});
	}
	else
	{
		SpawnSentinelWave();
	}
	UE_LOG(LogTemp, Display, TEXT("[Director] 本局布防：顶层巡逻 %d / 二层巡逻 %d（哨兵 %d 独立路线）/ 失败点 %d / 掠食者 2 / 审计官 1 / 绑定蜂巢 %d+%d，耗时 %.2fs"),
		TopSpawned, MidSpawned, SentinelsToSpawn.Num(), FailedPoints, TopLootHiveCount, MidLootHiveCount, FPlatformTime::Seconds() - T0);
}

void ACyberRandomEnemyDirector::DebugSpawnBesidePlayerStart()
{
	UWorld* World = GetWorld();
	if (!World)
	{
		return;
	}

	// 世界第一个 PlayerStart（徐的摆放，Z 悬空 11m 也没事——投影导航会落到顶层地板）
	APlayerStart* Start = nullptr;
	for (TActorIterator<APlayerStart> It(World); It; ++It)
	{
		Start = *It;
		break;
	}
	if (!Start)
	{
		UE_LOG(LogTemp, Warning, TEXT("[Director] 隔离测试：关卡里没有 PlayerStart，没刷"));
		return;
	}

	const FVector StartLoc = Start->GetActorLocation();
	UE_LOG(LogTemp, Display, TEXT("[Director] 隔离测试：出生点 %s，旁刷 裁决者（前方 8m）+ 审计官（右方 8m）"),
		*StartLoc.ToCompactString());

	// 裁决者：出生点前方 8m（悬浮怪，随机布防走同款 SpawnEnemy，无特殊要求）
	FVector ArbiterPoint;
	if (ValidateSpawnPointWideExtent(this, StartLoc + Start->GetActorForwardVector() * 800.f, ArbiterPoint))
	{
		SpawnEnemy(ECyberSpawnerEnemy::Arbiter, ArbiterPoint);
	}
	else
	{
		UE_LOG(LogTemp, Warning, TEXT("[Director] 隔离测试：裁决者点投影失败（出生点前方无导航？）"));
	}

	// 审计官：出生点右方 8m（正式布防在底层中心，隔离测试就近刷验证行为链，home/Leash 以此点为准）
	FVector AuditorPoint;
	if (ValidateSpawnPointWideExtent(this, StartLoc + Start->GetActorRightVector() * 800.f, AuditorPoint))
	{
		SpawnEnemy(ECyberSpawnerEnemy::Auditor, AuditorPoint);
	}
	else
	{
		UE_LOG(LogTemp, Warning, TEXT("[Director] 隔离测试：审计官点投影失败（出生点右方无导航？）"));
	}
}

UClass* ACyberRandomEnemyDirector::ResolveEnemyClass(ECyberSpawnerEnemy Type) const
{
	const TCHAR* AssetPath = GetDirectorEnemyAssetPath(Type);
	UClass* EnemyClass = AssetPath ? LoadObject<UClass>(nullptr, AssetPath) : nullptr;
	if (!EnemyClass)
	{
		UE_LOG(LogTemp, Warning, TEXT("[Director] 找不到怪壳资产 %s（commandlet 烘焙产物缺失？）"),
			AssetPath ? AssetPath : TEXT("(未知类型)"));
	}
	return EnemyClass;
}

void ACyberRandomEnemyDirector::CollectAnchors(float FloorZ, TArray<FVector>& OutContainers, TArray<FVector>& OutItems) const
{
	UWorld* World = GetWorld();
	if (!World)
	{
		return;
	}

	UClass* ContainerClass = LoadObject<UClass>(nullptr, TEXT("/Game/XuTang/Items/BP_LootContainer.BP_LootContainer_C"));
	UClass* ItemClass = LoadObject<UClass>(nullptr, TEXT("/Game/XuTang/Items/BP_LootItem.BP_LootItem_C"));
	for (TActorIterator<AActor> It(World, ContainerClass); It; ++It)
	{
		if (FMath::Abs(It->GetActorLocation().Z - FloorZ) < LayerZTolerance)
		{
			OutContainers.Add(It->GetActorLocation());
		}
	}
	for (TActorIterator<AActor> It(World, ItemClass); It; ++It)
	{
		if (FMath::Abs(It->GetActorLocation().Z - FloorZ) < LayerZTolerance)
		{
			OutItems.Add(It->GetActorLocation());
		}
	}
}

bool ACyberRandomEnemyDirector::GetPlayerStartLocation(FVector& OutLoc) const
{
	UWorld* World = GetWorld();
	if (!World)
	{
		return false;
	}
	for (TActorIterator<APlayerStart> It(World); It; ++It)
	{
		OutLoc = It->GetActorLocation();
		return true;
	}
	return false;
}

void ACyberRandomEnemyDirector::RandomizeLoot()
{
	UWorld* World = GetWorld();
	UNavigationSystemV1* NavSys = World ? FNavigationSystem::GetCurrent<UNavigationSystemV1>(World) : nullptr;
	UClass* ContainerClass = LoadObject<UClass>(nullptr, LootContainerAssetPath);
	UClass* ItemClass = LoadObject<UClass>(nullptr, LootItemAssetPath);
	if (!World || !NavSys || !ContainerClass || !ItemClass)
	{
		return;
	}

	FVector StartLoc;
	const bool bHasStart = GetPlayerStartLocation(StartLoc);

	// 0) 清理地图残留的红色信标柱/球（R9_Beacon_Pole*/Ball*）
	int32 RemovedBeacons = 0;
	for (TActorIterator<AActor> It(World); It; ++It)
	{
		AActor* A = *It;
		if (!A) continue;
		bool bIsBeacon = A->GetName().StartsWith(TEXT("R9_Beacon_"));
#if WITH_EDITOR
		if (!bIsBeacon)
		{
			bIsBeacon = A->GetActorLabel().StartsWith(TEXT("R9_Beacon_"));
		}
#endif
		if (bIsBeacon)
		{
			A->Destroy();
			++RemovedBeacons;
		}
	}
	if (RemovedBeacons > 0)
	{
		UE_LOG(LogTemp, Display, TEXT("[Director] 已清理 %d 个残留红色信标柱/球"), RemovedBeacons);
	}

	// 1) 收集宝箱锚点；把散落 BP_LootItem 统一转成 BP_LootContainer（模型/尺寸/交互一致）
	TArray<FVector> TopCenters, MidCenters;
	TArray<AActor*> TopBoxes, MidBoxes, BottomBoxes;
	for (TActorIterator<AActor> It(World, ContainerClass); It; ++It)
	{
		AActor* Box = *It;
		const float Z = Box->GetActorLocation().Z;
		if (FMath::Abs(Z - BottomFloorZ) < LayerZTolerance)
		{
			BottomBoxes.Add(Box);
		}
		else if (FMath::Abs(Z - TopFloorZ) < LayerZTolerance)
		{
			TopBoxes.Add(Box);
			TopCenters.Add(Box->GetActorLocation());
		}
		else if (FMath::Abs(Z - MidFloorZ) < LayerZTolerance)
		{
			MidBoxes.Add(Box);
			MidCenters.Add(Box->GetActorLocation());
		}
	}
	TArray<AActor*> LegacyItems;
	for (TActorIterator<AActor> It(World, ItemClass); It; ++It)
	{
		LegacyItems.Add(*It);
	}
	for (AActor* Item : LegacyItems)
	{
		if (!IsValid(Item)) continue;
		const FVector Loc = Item->GetActorLocation();
		const FRotator Rot = Item->GetActorRotation();
		const float Z = Loc.Z;
		if (FMath::Abs(Z - BottomFloorZ) < LayerZTolerance)
		{
			Item->Destroy();
			continue;
		}
		FActorSpawnParameters P;
		P.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
		AActor* NewBox = World->SpawnActor<AActor>(ContainerClass, Loc, Rot, P);
		if (NewBox)
		{
			if (FMath::Abs(Z - TopFloorZ) < LayerZTolerance)
			{
				TopBoxes.Add(NewBox);
				TopCenters.Add(Loc);
			}
			else if (FMath::Abs(Z - MidFloorZ) < LayerZTolerance)
			{
				MidBoxes.Add(NewBox);
				MidCenters.Add(Loc);
			}
		}
		Item->Destroy();
	}

	// 2) 地下二层禁止宝箱 + 清理不属于任何楼层的游离箱（悬空装饰箱等）
	for (AActor* Box : BottomBoxes)
	{
		if (IsValid(Box)) Box->Destroy();
	}
	TArray<AActor*> StrayBoxes;
	for (TActorIterator<AActor> It(World, ContainerClass); It; ++It)
	{
		const float Z = (*It)->GetActorLocation().Z;
		if (FMath::Abs(Z - TopFloorZ) >= LayerZTolerance
			&& FMath::Abs(Z - MidFloorZ) >= LayerZTolerance
			&& FMath::Abs(Z - BottomFloorZ) >= LayerZTolerance)
		{
			StrayBoxes.Add(*It);
		}
	}
	for (AActor* Box : StrayBoxes)
	{
		if (IsValid(Box)) Box->Destroy();
	}

	// 3) 顶层/二层按目标数量补齐或裁剪
	const auto AdjustBoxes = [&](TArray<AActor*>& Boxes, TArray<FVector>& Centers, int32 Target, float FloorZ)
	{
		while (Boxes.Num() > Target)
		{
			AActor* Extra = Boxes.Pop();
			if (IsValid(Extra)) Extra->Destroy();
		}
		while (Boxes.Num() < Target)
		{
			FActorSpawnParameters Params;
			Params.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
			AActor* Box = World->SpawnActor<AActor>(ContainerClass, FVector(0.f, 0.f, FloorZ), FRotator::ZeroRotator, Params);
			if (!Box) break;
			Boxes.Add(Box);
			if (Centers.Num() > 0)
			{
				const FVector RandomCenter = Centers[FMath::RandRange(0, Centers.Num() - 1)];
				Centers.Add(RandomCenter);
			}
		}
	};
	AdjustBoxes(TopBoxes, TopCenters, TopLootCount, TopFloorZ);
	AdjustBoxes(MidBoxes, MidCenters, MidLootCount, MidFloorZ);

	// 4) 统一模型缩放（Mesh 相对 1.45 × Actor 5.0）、Actor 尺度、淡蓝辉光
	const auto NormalizeBox = [&](AActor* Box)
	{
		if (!IsValid(Box)) return;
		Box->SetActorScale3D(FVector(LootContainerScale));
		if (UStaticMeshComponent* Mesh = Box->FindComponentByClass<UStaticMeshComponent>())
		{
			Mesh->SetRelativeScale3D(FVector(1.45f));
		}
	};

	// 5) 全图均匀布点（严格同层地面射线贴地，杜绝夹层悬浮）
	const auto PlaceLoot = [&](const TArray<AActor*>& Boxes, float FloorZ)
	{
		const int32 Target = Boxes.Num();
		if (Target <= 0) return;

		TArray<FVector> Candidates;
		int32 RejProj = 0, RejLayer = 0, RejStart = 0, RejOverlap = 0;
		SampleFloorCandidates(FloorZ, Boxes, Candidates, RejProj, RejLayer, RejStart, RejOverlap);
		UE_LOG(LogTemp, Display, TEXT("[Director] 战利品层 Z=%.0f 候选 %d（拒绝：射线 %d / 跨层 %d / 出生点 %d / 碰撞 %d）"),
			FloorZ, Candidates.Num(), RejProj, RejLayer, RejStart, RejOverlap);
		if (Candidates.Num() <= 0)
		{
			UE_LOG(LogTemp, Warning, TEXT("[Director] 战利品层 Z=%.0f 无有效地面候选点，保留原位"), FloorZ);
			for (AActor* Box : Boxes) NormalizeBox(Box);
			return;
		}

		// 最远点贪心：首点随机，后续选“到已选点最小距离”最大的候选（扰动保证每局不同）
		TArray<FVector> BestSelected;
		float Spacing = FMath::Max(50.f, MinLootSpacing);
		for (int32 Relax = 0; Relax < 6 && BestSelected.Num() < Target; ++Relax, Spacing = FMath::Max(50.f, Spacing * 0.6f))
		{
			TArray<FVector> Selected;
			Selected.Add(Candidates[FMath::RandRange(0, Candidates.Num() - 1)]);
			while (Selected.Num() < Target)
			{
				int32 BestIdx = -1;
				float BestScore = -1.f;
				for (int32 i = 0; i < Candidates.Num(); ++i)
				{
					const FVector& C = Candidates[i];
					float MinD = FLT_MAX;
					for (const FVector& S : Selected)
					{
						const float D = FVector::Dist2D(C, S);
						if (D < Spacing) { MinD = -1.f; break; }
						MinD = FMath::Min(MinD, D);
					}
					if (MinD < 0.f) continue;
					const float Score = MinD * FMath::FRandRange(0.85f, 1.15f);
					if (Score > BestScore) { BestScore = Score; BestIdx = i; }
				}
				if (BestIdx < 0) break;
				Selected.Add(Candidates[BestIdx]);
			}
			if (Selected.Num() > BestSelected.Num()) BestSelected = Selected;
		}
		const TArray<FVector>& Selected = BestSelected;

		for (int32 i = 0; i < Target; ++i)
		{
			FVector Spot;
			if (i < Selected.Num()) Spot = Selected[i];
			else if (Selected.Num() > 0)
			{
				const FVector& Base = Selected[i % Selected.Num()];
				Spot = Base + FVector(FMath::FRandRange(-400.f, 400.f), FMath::FRandRange(-400.f, 400.f), 0.f);
			}
			else continue;
			// 贴地：直接放置射线命中面（不再额外抬高导致悬空）
			Boxes[i]->SetActorLocation(Spot);
			NormalizeBox(Boxes[i]);
		}
		float MinX = FLT_MAX, MaxX = -FLT_MAX, MinY = FLT_MAX, MaxY = -FLT_MAX;
		for (const FVector& S : Selected)
		{
			MinX = FMath::Min(MinX, S.X); MaxX = FMath::Max(MaxX, S.X);
			MinY = FMath::Min(MinY, S.Y); MaxY = FMath::Max(MaxY, S.Y);
		}
		UE_LOG(LogTemp, Display, TEXT("[Director] 战利品层 Z=%.0f：%d 箱，覆盖 X[%.0f,%.0f] Y[%.0f,%.0f]（跨度 %.0f×%.0f m）"),
			FloorZ, Selected.Num(), MinX, MaxX, MinY, MaxY, (MaxX - MinX) / 100.f, (MaxY - MinY) / 100.f);
	};
	PlaceLoot(TopBoxes, TopFloorZ);
	PlaceLoot(MidBoxes, MidFloorZ);
	UE_LOG(LogTemp, Display, TEXT("[Director] 战利品随机化：顶层 %d 箱 / 二层 %d 箱 / 合计 %d 箱 / 地下二层宝箱 %d 已清空"),
		TopBoxes.Num(), MidBoxes.Num(), TopBoxes.Num() + MidBoxes.Num(), BottomBoxes.Num());
}

bool ACyberRandomEnemyDirector::FindSpawnPoint(const TArray<FVector>& Anchors, FVector& OutPoint, float Radius, int32 MaxAttempts) const
{
	if (Anchors.Num() <= 0)
	{
		return false;
	}

	UWorld* World = GetWorld();
	UNavigationSystemV1* NavSys = FNavigationSystem::GetCurrent<UNavigationSystemV1>(World);
	if (!NavSys || !World)
	{
		return false;
	}

	// Radius=0 用贴箱半径（裁决者守箱）；池怪/掠食者传 FloorSpreadRadius 全层散布
	const float UseRadius = Radius > 0.f ? Radius : SpawnRadius;
	const int32 Attempts = MaxAttempts > 0 ? MaxAttempts : SpawnAttempts;

	FVector StartLoc;
	const bool bHasStart = GetPlayerStartLocation(StartLoc);

	// 随机挑锚点 → 周围导航可达随机点 → 同层校验 → 投影校验 → 碰撞占位校验。
	// 同层校验（12-22 修，恢复随机布防前必修）：GetRandomReachablePointInRadius 沿导航多边形 BFS 扩展，
	// 半径只算水平距离不管 Z，经楼梯能爬到别的楼层——蜂群（二层锚点抽到）刷在顶层实锤。
	// 可达 ≠ 同层：|点Z-锚点Z| ≥ LayerZTolerance(2500) 判跨层弃点重试（层间距 ~9900/17100，同层抖动几百内）。
	for (int32 Attempt = 0; Attempt < Attempts; ++Attempt)
	{
		const FVector& Anchor = Anchors[FMath::RandRange(0, Anchors.Num() - 1)];
		FNavLocation RandomPoint;
		if (NavSys->GetRandomReachablePointInRadius(Anchor, UseRadius, RandomPoint))
		{
			if (FMath::Abs(RandomPoint.Location.Z - Anchor.Z) >= LayerZTolerance)
			{
				continue; // 跨层点：BFS 经楼梯爬层了，重抽
			}
			FVector Validated;
			if (UCyberAIFunctionLibrary::ValidateSpawnPoint(this, RandomPoint.Location, Validated))
			{
				// 出生点安全半径：不让怪物蹲守主角出生点
				if (bHasStart && FVector::Dist2D(Validated, StartLoc) < PlayerStartSafeRadius)
				{
					continue;
				}
				// 碰撞占位校验（12-22 用户要求"不要生成在碰撞体里"）：标准敌胶囊扫掠——
				// 被静态物/箱子/先刷的怪挡住就弃点重试；逐只顺序生成 → 后刷的自动避开先刷的
				const FVector CapsuleCenter = Validated + FVector(0.f, 0.f, 330.f);
				if (World->OverlapBlockingTestByChannel(CapsuleCenter, FQuat::Identity, ECC_Pawn,
					FCollisionShape::MakeCapsule(130.f, 330.f)))
				{
					continue;
				}
				OutPoint = Validated;
				return true;
			}
		}
	}

	// 导航块未加载兜底：向下射线找锚点周围本层地板（与战利品布点同款），
	// 保证 200 箱×2~3 只把守怪全部落位，不因 World Partition 局部导航缺失而漏刷。
	FCollisionQueryParams TraceParams(SCENE_QUERY_STAT(GuardFloorTrace), false);
	for (int32 Attempt = 0; Attempt < Attempts; ++Attempt)
	{
		const FVector& Anchor = Anchors[FMath::RandRange(0, Anchors.Num() - 1)];
		const float Angle = FMath::FRandRange(0.f, 2.f * PI);
		const float Dist = FMath::FRandRange(350.f, UseRadius);
		const float X = Anchor.X + FMath::Cos(Angle) * Dist;
		const float Y = Anchor.Y + FMath::Sin(Angle) * Dist;
		FHitResult Hit;
		if (!World->LineTraceSingleByChannel(Hit,
			FVector(X, Y, Anchor.Z + 2500.f), FVector(X, Y, Anchor.Z - 2500.f),
			ECC_WorldStatic, TraceParams) || !Hit.bBlockingHit || Hit.ImpactNormal.Z < 0.6f)
		{
			continue;
		}
		// 与锚点同层同高（±150cm，排除箱顶 ~418cm）
		if (FMath::Abs(Hit.ImpactPoint.Z - Anchor.Z) >= 150.f)
		{
			continue;
		}
		if (bHasStart && FVector::Dist2D(Hit.ImpactPoint, StartLoc) < PlayerStartSafeRadius)
		{
			continue;
		}
		const FVector CapsuleCenter = Hit.ImpactPoint + FVector(0.f, 0.f, 330.f);
		if (World->OverlapBlockingTestByChannel(CapsuleCenter, FQuat::Identity, ECC_Pawn,
			FCollisionShape::MakeCapsule(130.f, 330.f)))
		{
			continue;
		}
		OutPoint = Hit.ImpactPoint;
		return true;
	}
	return false;
}

AActor* ACyberRandomEnemyDirector::SpawnEnemy(ECyberSpawnerEnemy Type, const FVector& Point) const
{
	UWorld* World = GetWorld();
	UClass* EnemyClass = ResolveEnemyClass(Type);
	if (!World || !EnemyClass)
	{
		return nullptr;
	}

	// 掠食者全局上限（与 Spawner 同规则）：全场活体计数，超出不刷（数量-1，日志说明）
	if (Type == ECyberSpawnerEnemy::Predator && PredatorGlobalLimit > 0
		&& CountAlivePredators() >= PredatorGlobalLimit)
	{
		UE_LOG(LogTemp, Warning, TEXT("[Director] 掠食者单局上限 %d 已满，本只跳过"), PredatorGlobalLimit);
		return nullptr;
	}

	// 出生 Z = 导航面 + 胶囊半高：ValidateSpawnPoint 返回的是地面点，直接刷 = 胶囊中心贴地半埋地里
	// （12-16 用户 PIE 实锤"怪卡地里"；烘焙管线重贴同款公式 Z=导航面+半高）。蜂群 hive 无胶囊不抬。
	FVector SpawnLocation = Point;
	if (const APawn* PawnCDO = Cast<APawn>(EnemyClass->GetDefaultObject()))
	{
		if (const UCapsuleComponent* Capsule = PawnCDO->FindComponentByClass<UCapsuleComponent>())
		{
			SpawnLocation.Z += Capsule->GetUnscaledCapsuleHalfHeight();
		}
	}

	FActorSpawnParameters Params;
	Params.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AdjustIfPossibleButAlwaysSpawn;
	AActor* Spawned = World->SpawnActor<AActor>(EnemyClass, SpawnLocation, FRotator::ZeroRotator, Params);
	if (Spawned)
	{
		// 引擎 AutoPossessAI 默认 PlacedInWorld（Pawn.cpp:153-155 实锤）：运行时 SpawnActor 的 pawn
		// 不自动挂 AIController——摆放怪（测试关）自动 possess、动态刷的没有 = 不巡逻不追不攻（12-17 实锤）。
		// 手动补挂：spawn AIControllerClass + Possess，OnPossess → StateTree 自启动链照常走
		if (APawn* SpawnedPawn = Cast<APawn>(Spawned))
		{
			SpawnedPawn->SpawnDefaultController();
			UE_LOG(LogTemp, Display, TEXT("[Director] %s AI=%s"), *Spawned->GetName(), *GetNameSafe(SpawnedPawn->GetController()));
		}
		UE_LOG(LogTemp, Display, TEXT("[Director] 生成 %s @ %s"),
			*Spawned->GetName(), *Spawned->GetActorLocation().ToCompactString());
	}
	return Spawned;
}

void ACyberRandomEnemyDirector::SpawnSentinelWithPatrol(const FVector& Point)
{
	AActor* Sentinel = SpawnEnemy(ECyberSpawnerEnemy::Sentinel, Point);
	APawn* SentinelPawn = Sentinel ? Cast<APawn>(Sentinel) : nullptr;
	if (SentinelPawn)
	{
		BuildPatrolRoute(SentinelPawn);
	}
}

void ACyberRandomEnemyDirector::BuildPatrolRoute(APawn* SentinelPawn) const
{
	UPatrolRouteComponent* Route = SentinelPawn->FindComponentByClass<UPatrolRouteComponent>();
	UWorld* World = SentinelPawn->GetWorld();
	UNavigationSystemV1* NavSys = World ? FNavigationSystem::GetCurrent<UNavigationSystemV1>(World) : nullptr;
	if (!Route || !World || !NavSys)
	{
		UE_LOG(LogTemp, Warning, TEXT("[Director] 哨兵 %s 无巡逻组件或导航系统，巡逻点未生成"),
			*GetNameSafe(SentinelPawn));
		return;
	}

	// 独立巡逻点（用户定稿 ≥3 个）：哨兵周围 4~12m 环带导航随机点，两两间距校验（方案 §3.4）。
	// 手动填 Points（非空 → 组件的自动抓取不触发，保证哨兵间路线互不混点）
	TArray<FVector> Candidates;
	// 先清空：运行时新刷哨兵的组件可能已自动抓取全场 TargetPoint，避免各哨兵巡逻点互相累积
	Route->Points.Reset();
	for (int32 i = 0; i < SentinelPatrolPointCount; ++i)
	{
		for (int32 Attempt = 0; Attempt < 10; ++Attempt)
		{
			FNavLocation RandomPoint;
			if (!NavSys->GetRandomReachablePointInRadius(
				SentinelPawn->GetActorLocation(),
				FMath::RandRange(SentinelPatrolMinDist, SentinelPatrolMaxDist),
				RandomPoint))
			{
				continue;
			}
			// 跨层拒绝（12-22 修，同 FindSpawnPoint）：巡逻点同样可能经楼梯爬层；
			// 哨兵 Z 含胶囊半高 330，同层差 ~330 << 2500 容差，跨层 ≥9900 必被拦
			if (FMath::Abs(RandomPoint.Location.Z - SentinelPawn->GetActorLocation().Z) >= LayerZTolerance)
			{
				continue;
			}
			// 两两间距 ≥ 最小距离（避免巡逻点挤成一坨）
			bool bFarEnough = true;
			for (const FVector& Existing : Candidates)
			{
				if (FVector::Dist2D(Existing, RandomPoint.Location) < SentinelPatrolMinDist)
				{
					bFarEnough = false;
					break;
				}
			}
			if (bFarEnough)
			{
				Candidates.Add(RandomPoint.Location);
				break;
			}
		}
	}

	for (const FVector& Point : Candidates)
	{
		ATargetPoint* PatrolPoint = World->SpawnActor<ATargetPoint>(Point, FRotator::ZeroRotator);
		if (PatrolPoint)
		{
			Route->Points.Add(PatrolPoint);
		}
	}
	UE_LOG(LogTemp, Display, TEXT("[Director] 哨兵 %s 巡逻点 ×%d 已接（独立路线）"),
		*GetNameSafe(SentinelPawn), Route->Points.Num());
}

int32 ACyberRandomEnemyDirector::CountAlivePredators() const
{
	UWorld* World = GetWorld();
	UClass* PredatorClass = ResolveEnemyClass(ECyberSpawnerEnemy::Predator);
	if (!World || !PredatorClass)
	{
		return 0;
	}
	int32 Count = 0;
	for (TActorIterator<AActor> It(World, PredatorClass); It; ++It)
	{
		if (IsValid(*It))
		{
			++Count;
		}
	}
	return Count;
}


void ACyberRandomEnemyDirector::SampleFloorCandidates(float FloorZ, const TArray<AActor*>& IgnoreActors,
	TArray<FVector>& OutCandidates, int32& OutRejProj, int32& OutRejLayer, int32& OutRejStart, int32& OutRejOverlap) const
{
	UWorld* World = GetWorld();
	if (!World) return;
	FVector NavMin(-92490.f, -82597.f, -25000.f), NavMax(63386.f, 63313.f, 35000.f);
	for (TActorIterator<ANavMeshBoundsVolume> It(World); It; ++It)
	{
		FVector Origin, Extent;
		It->GetActorBounds(false, Origin, Extent);
		NavMin.X = Origin.X - Extent.X; NavMin.Y = Origin.Y - Extent.Y;
		NavMax.X = Origin.X + Extent.X; NavMax.Y = Origin.Y + Extent.Y;
		break;
	}
	NavMin.X += 1500.f; NavMin.Y += 1500.f;
	NavMax.X -= 1500.f; NavMax.Y -= 1500.f;

	FVector StartLoc;
	const bool bHasStart = GetPlayerStartLocation(StartLoc);
	FCollisionQueryParams TraceParams(SCENE_QUERY_STAT(Big5FloorTrace), false);
	for (AActor* B : IgnoreActors)
	{
		if (IsValid(B)) TraceParams.AddIgnoredActor(B);
	}
	const auto IsValidSpot = [&](const FVector& Desired, FVector& OutSpot) -> bool
	{
		FHitResult Hit;
		// 射线窗口收紧到 ±1200cm，只打本层地板；夹层平台与上层结构不会被误认
		if (!World->LineTraceSingleByChannel(Hit,
			FVector(Desired.X, Desired.Y, FloorZ + 1200.f),
			FVector(Desired.X, Desired.Y, FloorZ - 1200.f),
			ECC_WorldStatic, TraceParams) || !Hit.bBlockingHit || Hit.ImpactNormal.Z < 0.85f)
		{
			++OutRejProj; return false;
		}
		// 同层硬校验：350cm 内，过滤 -2465 / 5611 等夹层命中
		if (FMath::Abs(Hit.ImpactPoint.Z - FloorZ) >= 350.f) { ++OutRejLayer; return false; }
		if (bHasStart && FVector::Dist2D(Hit.ImpactPoint, StartLoc) < PlayerStartSafeRadius) { ++OutRejStart; return false; }
		if (World->OverlapBlockingTestByChannel(Hit.ImpactPoint + FVector(0.f, 0.f, 350.f), FQuat::Identity,
			ECC_Pawn, FCollisionShape::MakeSphere(280.f))) { ++OutRejOverlap; return false; }
		OutSpot = Hit.ImpactPoint;
		return true;
	};

	constexpr int32 Grid = 40;
	const float StepX = (NavMax.X - NavMin.X) / Grid;
	const float StepY = (NavMax.Y - NavMin.Y) / Grid;
	for (int32 gx = 0; gx < Grid; ++gx)
	{
		for (int32 gy = 0; gy < Grid; ++gy)
		{
			const FVector Desired(
				NavMin.X + StepX * (gx + FMath::FRandRange(0.1f, 0.9f)),
				NavMin.Y + StepY * (gy + FMath::FRandRange(0.1f, 0.9f)),
				FloorZ);
			FVector Spot;
			if (IsValidSpot(Desired, Spot)) OutCandidates.Add(Spot);
		}
	}
	for (int32 Attempt = 0; OutCandidates.Num() < 600 && Attempt < 2500; ++Attempt)
	{
		const FVector Desired(FMath::FRandRange(NavMin.X, NavMax.X), FMath::FRandRange(NavMin.Y, NavMax.Y), FloorZ);
		FVector Spot;
		if (IsValidSpot(Desired, Spot)) OutCandidates.Add(Spot);
	}
}

void ACyberRandomEnemyDirector::SpawnRoamingEnemies(float FloorZ, const TArray<ECyberSpawnerEnemy>& Pool, int32 TargetCount,
	int32& GlitchLeft, int32& SwarmLeft, int32& SentinelLeft, int32& ArbiterLeft, int32& OutSpawned, int32& OutFailed)
{
	if (TargetCount <= 0 || Pool.Num() <= 0) return;
	UWorld* World = GetWorld();
	if (!World) return;

	TArray<FVector> Candidates;
	int32 R1 = 0, R2 = 0, R3 = 0, R4 = 0;
	SampleFloorCandidates(FloorZ, TArray<AActor*>(), Candidates, R1, R2, R3, R4);
	if (Candidates.Num() <= 0)
	{
		UE_LOG(LogTemp, Warning, TEXT("[Director] 巡逻怪层 Z=%.0f 无有效候选点"), FloorZ);
		return;
	}
	// 洗牌后均匀取点，怪物分布与物资箱位置无关
	for (int32 i = Candidates.Num() - 1; i > 0; --i) Candidates.Swap(i, FMath::RandRange(0, i));

	const auto BudgetLeft = [&](ECyberSpawnerEnemy T) -> int32
	{
		switch (T)
		{
		case ECyberSpawnerEnemy::Glitch: return GlitchLeft;
		case ECyberSpawnerEnemy::SwarmHive: return SwarmLeft;
		case ECyberSpawnerEnemy::Sentinel: return SentinelLeft;
		case ECyberSpawnerEnemy::Arbiter: return ArbiterLeft;
		default: return 0;
		}
	};
	const auto Consume = [&](ECyberSpawnerEnemy T)
	{
		switch (T)
		{
		case ECyberSpawnerEnemy::Glitch: --GlitchLeft; break;
		case ECyberSpawnerEnemy::SwarmHive: --SwarmLeft; break;
		case ECyberSpawnerEnemy::Sentinel: --SentinelLeft; break;
		case ECyberSpawnerEnemy::Arbiter: --ArbiterLeft; break;
		default: break;
		}
	};

	const int32 Limit = FMath::Min(TargetCount, Candidates.Num());
	for (int32 i = 0; i < Limit; ++i)
	{
		TArray<ECyberSpawnerEnemy> Available;
		for (const ECyberSpawnerEnemy T : Pool) if (BudgetLeft(T) > 0) Available.Add(T);
		if (Available.Num() <= 0) break;
		const ECyberSpawnerEnemy Type = Available[FMath::RandRange(0, Available.Num() - 1)];
		Consume(Type);
		const FVector& Point = Candidates[i];
		if (Type == ECyberSpawnerEnemy::Sentinel)
		{
			PendingSentinelPoints.Add(Point);
			++OutSpawned;
		}
		else if (SpawnEnemy(Type, Point))
		{
			++OutSpawned;
		}
		else
		{
			++OutFailed;
		}
	}
}

void ACyberRandomEnemyDirector::SpawnLootBoundHives(const TArray<AActor*>& Boxes, int32 Count)
{
	UWorld* World = GetWorld();
	UClass* HiveClass = ResolveEnemyClass(ECyberSpawnerEnemy::SwarmHive);
	if (!World || !HiveClass || Boxes.Num() <= 0 || Count <= 0) return;

	TArray<AActor*> Shuffled = Boxes;
	for (int32 i = Shuffled.Num() - 1; i > 0; --i) Shuffled.Swap(i, FMath::RandRange(0, i));
	const int32 Limit = FMath::Min(Count, Shuffled.Num());
	int32 Spawned = 0;
	for (int32 i = 0; i < Limit; ++i)
	{
		AActor* Box = Shuffled[i];
		if (!IsValid(Box)) continue;
		const FVector Anchor = Box->GetActorLocation();
		FVector BestPoint = FVector::ZeroVector;
		bool bFound = false;
		// 在箱旁 700~1300cm 找同层贴地点（排除箱顶与楼层夹层）
		for (int32 Attempt = 0; Attempt < 12 && !bFound; ++Attempt)
		{
			const float Ang = FMath::FRandRange(0.f, 2.f * PI);
			const float Dist = FMath::FRandRange(700.f, 1300.f);
			const float X = Anchor.X + FMath::Cos(Ang) * Dist;
			const float Y = Anchor.Y + FMath::Sin(Ang) * Dist;
			FHitResult Hit;
			FCollisionQueryParams Params(SCENE_QUERY_STAT(HiveFloorTrace), false);
			Params.AddIgnoredActor(Box);
			if (World->LineTraceSingleByChannel(Hit, FVector(X, Y, Anchor.Z + 800.f), FVector(X, Y, Anchor.Z - 800.f),
				ECC_WorldStatic, Params) && Hit.bBlockingHit && Hit.ImpactNormal.Z > 0.85f
				&& FMath::Abs(Hit.ImpactPoint.Z - Anchor.Z) < 350.f)
			{
				BestPoint = Hit.ImpactPoint;
				bFound = true;
			}
		}
		if (!bFound) continue;
		FActorSpawnParameters P;
		P.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
		AActor* Hive = World->SpawnActor<AActor>(HiveClass, BestPoint, FRotator::ZeroRotator, P);
		if (ASwarmHive* Swarm = Cast<ASwarmHive>(Hive))
		{
			Swarm->bLootTriggeredOnly = true;
			Swarm->LinkedLoot = Box;
			++Spawned;
		}
	}
	UE_LOG(LogTemp, Display, TEXT("[Director] 绑定物资箱蜂巢生成 %d/%d（仅开箱触发）"), Spawned, Limit);
}
