#include "AI/CyberRandomEnemyDirector.h"

#include "AI/CyberAIFunctionLibrary.h"
#include "AI/PatrolRouteComponent.h"
#include "Components/CapsuleComponent.h"
#include "Engine/PointLight.h"
#include "Engine/TargetPoint.h"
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

	/** 层归属判定容差：|ActorZ - 地板Z| < 此值算该层锚点 */
	constexpr float LayerZTolerance = 2500.f;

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

	// 默认池子（12-22 用户定稿：掠食者移出池子改固定刷——顶层/二层各 1 只 relentless 追杀）
	TopPool = { ECyberSpawnerEnemy::Glitch, ECyberSpawnerEnemy::SwarmHive, ECyberSpawnerEnemy::Sentinel };
	MidPool = { ECyberSpawnerEnemy::Glitch, ECyberSpawnerEnemy::SwarmHive, ECyberSpawnerEnemy::Sentinel,
		ECyberSpawnerEnemy::Arbiter };
}

void ACyberRandomEnemyDirector::BeginPlay()
{
	Super::BeginPlay();

	UWorld* World = GetWorld();
	if (!World)
	{
		return;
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

	// ---------- 类型预算（12-22 用户定稿：故障体互殴清场实锤"所有怪没等主角打先被故障体打死"后控量）----------
	// 抽到预算耗尽的类型 → 换池内还有预算的；池内全耗尽 → 本层提前收工。
	// 预算合计 63 = 普通怪总数（顶层 24 + 二层 39），裁决者预算沿用 MaxArbiterPerMatch。
	int32 GlitchLeft = GlitchBudget;
	int32 SwarmLeft = SwarmBudget;
	int32 SentinelLeft = SentinelBudget;
	int32 ArbiterLeft = MaxArbiterPerMatch;
	const auto BudgetLeft = [&GlitchLeft, &SwarmLeft, &SentinelLeft, &ArbiterLeft](ECyberSpawnerEnemy Type) -> int32
	{
		switch (Type)
		{
		case ECyberSpawnerEnemy::Glitch:    return GlitchLeft;
		case ECyberSpawnerEnemy::SwarmHive: return SwarmLeft;
		case ECyberSpawnerEnemy::Sentinel:  return SentinelLeft;
		case ECyberSpawnerEnemy::Arbiter:   return ArbiterLeft;
		default:                            return 0;
		}
	};
	const auto ConsumeBudget = [&GlitchLeft, &SwarmLeft, &SentinelLeft, &ArbiterLeft](ECyberSpawnerEnemy Type)
	{
		switch (Type)
		{
		case ECyberSpawnerEnemy::Glitch:    --GlitchLeft;    break;
		case ECyberSpawnerEnemy::SwarmHive: --SwarmLeft;     break;
		case ECyberSpawnerEnemy::Sentinel:  --SentinelLeft;  break;
		case ECyberSpawnerEnemy::Arbiter:   --ArbiterLeft;   break;
		default:                                             break;
		}
	};
	// 预算感知抽类型：先均匀抽，抽到耗尽的从池内还有预算的里重抽；全耗尽返回 false
	const auto TryDrawType = [&BudgetLeft](const TArray<ECyberSpawnerEnemy>& Pool, ECyberSpawnerEnemy& OutType) -> bool
	{
		if (Pool.Num() <= 0)
		{
			return false;
		}
		const ECyberSpawnerEnemy Drawn = Pool[FMath::RandRange(0, Pool.Num() - 1)];
		if (BudgetLeft(Drawn) > 0)
		{
			OutType = Drawn;
			return true;
		}
		TArray<ECyberSpawnerEnemy> Available;
		for (const ECyberSpawnerEnemy Candidate : Pool)
		{
			if (BudgetLeft(Candidate) > 0)
			{
				Available.Add(Candidate);
			}
		}
		if (Available.Num() <= 0)
		{
			return false;
		}
		OutType = Available[FMath::RandRange(0, Available.Num() - 1)];
		return true;
	};

	// ---------- 按宝箱布防（用户定稿：每个宝箱周围 1~2 只，不再密密麻麻） ----------
	int32 TopSpawned = 0;
	int32 MidSpawned = 0;
	const auto SpawnAroundLoot = [&](const TArray<FVector>& Containers,
		const TArray<ECyberSpawnerEnemy>& Pool, int32& OutCount)
	{
		for (const FVector& Chest : Containers)
		{
			const int32 Count = FMath::RandRange(MinEnemiesPerLoot, MaxEnemiesPerLoot);
			for (int32 i = 0; i < Count; ++i)
			{
				ECyberSpawnerEnemy Type;
				if (!TryDrawType(Pool, Type))
				{
					return; // 预算耗尽
				}
				ConsumeBudget(Type);
				FVector Point;
				if (Type == ECyberSpawnerEnemy::Sentinel)
				{
					// 哨兵：第二批刷（先记出生点，巡逻点届时生成）
					if (FindSpawnPoint(TArray<FVector>{ Chest }, Point, 2200.f))
					{
						PendingSentinelPoints.Add(Point);
					}
				}
				else if (FindSpawnPoint(TArray<FVector>{ Chest }, Point, Type == ECyberSpawnerEnemy::Arbiter ? 1600.f : 2200.f))
				{
					SpawnEnemy(Type, Point);
				}
				++OutCount;
			}
		}
	};
	SpawnAroundLoot(TopContainers, TopPool, TopSpawned);
	SpawnAroundLoot(MidContainers, MidPool, MidSpawned);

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
	UE_LOG(LogTemp, Display, TEXT("[Director] 本局布防：顶层 %d / 二层 %d（哨兵 %d 第二批）/ 审计官 1"),
		TopSpawned, MidSpawned, SentinelsToSpawn.Num());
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

void ACyberRandomEnemyDirector::AttachBlueGlow(AActor* Container) const
{
	UWorld* World = GetWorld();
	if (!World || !Container)
	{
		return;
	}
	// 已带蓝光则不重复附加
	TArray<AActor*> Attached;
	Container->GetAttachedActors(Attached);
	for (const AActor* Child : Attached)
	{
		if (Child && Child->GetClass() == APointLight::StaticClass())
		{
			return;
		}
	}
	const FVector GlowLoc = Container->GetActorLocation() + FVector(0.f, 0.f, 180.f);
	APointLight* Light = World->SpawnActor<APointLight>(GlowLoc, FRotator::ZeroRotator);
	if (!Light)
	{
		return;
	}
	Light->AttachToActor(Container, FAttachmentTransformRules::KeepWorldTransform);
	Light->Tags.Add(FName(TEXT("LootBlueGlow")));
#if WITH_EDITOR
	Light->SetActorLabel(TEXT("LootBlueGlow"));
#endif
	if (UPointLightComponent* LC = Light->FindComponentByClass<UPointLightComponent>())
	{
		LC->SetIntensity(8.0f);
		LC->SetAttenuationRadius(1400.f);
		LC->SetLightColor(FLinearColor(0.22f, 0.62f, 1.0f));
		LC->SetCastShadows(false);
		LC->SetSourceRadius(30.f);
	}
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

	// 0) 清理地图残留的红色信标柱/球（R9_Beacon_Pole*/Ball*，旧布防标记，随机重排后会变成孤立红柱）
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

	// 1) 收集现有锚点（用于随机重排中心）与分层宝箱
	TArray<FVector> TopCenters, MidCenters;
	TArray<AActor*> TopBoxes, MidBoxes, BottomBoxes, Items;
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
	for (TActorIterator<AActor> It(World, ItemClass); It; ++It)
	{
		AActor* Item = *It;
		Items.Add(Item);
		const float Z = Item->GetActorLocation().Z;
		if (FMath::Abs(Z - TopFloorZ) < LayerZTolerance) TopCenters.Add(Item->GetActorLocation());
		else if (FMath::Abs(Z - MidFloorZ) < LayerZTolerance) MidCenters.Add(Item->GetActorLocation());
	}

	// 2) 地下二层禁止宝箱
	for (AActor* Box : BottomBoxes)
	{
		if (IsValid(Box)) Box->Destroy();
	}

	// 3) 顶层/二层补齐或裁剪宝箱数量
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
			if (Centers.Num() > 0) Centers.Add(Centers[FMath::RandRange(0, Centers.Num() - 1)]);
		}
	};
	AdjustBoxes(TopBoxes, TopCenters, TopLootCount, TopFloorZ);
	AdjustBoxes(MidBoxes, MidCenters, MidLootCount, MidFloorZ);

	// 4) 统一尺寸（约 160×159×92cm，游戏内正常装备箱大小）+ 淡蓝辉光 + 每局随机重排
	TArray<FVector> Placed;
	const auto PlaceLoot = [&](AActor* Box, const TArray<FVector>& Centers, float FloorZ)
	{
		if (!IsValid(Box)) return;
		Box->SetActorScale3D(FVector(LootContainerScale));
		AttachBlueGlow(Box);
		FVector Best = FVector::ZeroVector;
		for (int32 Attempt = 0; Attempt < 48; ++Attempt)
		{
			const FVector Center = Centers.Num() > 0
				? Centers[FMath::RandRange(0, Centers.Num() - 1)]
				: FVector(0.f, 0.f, FloorZ);
			const FVector Desired(
				Center.X + FMath::RandRange(-5500.f, 5500.f),
				Center.Y + FMath::RandRange(-5500.f, 5500.f),
				FloorZ);
			FNavLocation Proj;
			if (!NavSys->ProjectPointToNavigation(Desired, Proj, FVector(2000.f, 2000.f, 2000.f)))
			{
				continue;
			}
			if (FMath::Abs(Proj.Location.Z - FloorZ) >= LayerZTolerance)
			{
				continue;
			}
			if (bHasStart && FVector::Dist2D(Proj.Location, StartLoc) < PlayerStartSafeRadius)
			{
				continue;
			}
			bool bTooClose = false;
			for (const FVector& P : Placed)
			{
				if (FVector::Dist2D(P, Proj.Location) < MinLootSpacing)
				{
					bTooClose = true;
					break;
				}
			}
			if (bTooClose) continue;
			const FVector CheckCenter = Proj.Location + FVector(0.f, 0.f, 60.f);
			if (World->OverlapBlockingTestByChannel(CheckCenter, FQuat::Identity, ECC_Pawn,
				FCollisionShape::MakeSphere(240.f)))
			{
				continue;
			}
			Best = Proj.Location;
			break;
		}
		if (!Best.IsZero())
		{
			Box->SetActorLocation(Best + FVector(0.f, 0.f, 10.f));
			Placed.Add(Best);
		}
	};
	for (AActor* Box : TopBoxes) PlaceLoot(Box, TopCenters, TopFloorZ);
	for (AActor* Box : MidBoxes) PlaceLoot(Box, MidCenters, MidFloorZ);

	// 5) 散落物资按 4 倍角色尺度放大（mesh 相对缩放 0.3 -> 1.7，约 242×174×148cm）并避开出生点安全圈
	for (AActor* Item : Items)
	{
		if (!IsValid(Item)) continue;
		if (UStaticMeshComponent* ItemMesh = Item->FindComponentByClass<UStaticMeshComponent>())
		{
			ItemMesh->SetRelativeScale3D(FVector(1.7f));
		}
		const FVector Loc = Item->GetActorLocation();
		if (bHasStart && FMath::Abs(Loc.Z - TopFloorZ) < LayerZTolerance
			&& FVector::Dist2D(Loc, StartLoc) < PlayerStartSafeRadius)
		{
			FVector Dir = Loc - StartLoc;
			Dir.Z = 0.f;
			if (Dir.IsNearlyZero()) Dir = FVector(1.f, 0.f, 0.f);
			Item->SetActorLocation(StartLoc + Dir.GetSafeNormal() * (PlayerStartSafeRadius + 600.f));
		}
	}
	UE_LOG(LogTemp, Display, TEXT("[Director] 战利品随机化：顶层 %d 箱 / 二层 %d 箱 / 地下二层宝箱 %d 已清空"),
		TopBoxes.Num(), MidBoxes.Num(), BottomBoxes.Num());
}

bool ACyberRandomEnemyDirector::FindSpawnPoint(const TArray<FVector>& Anchors, FVector& OutPoint, float Radius) const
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

	FVector StartLoc;
	const bool bHasStart = GetPlayerStartLocation(StartLoc);

	// 随机挑锚点 → 周围导航可达随机点 → 同层校验 → 投影校验 → 碰撞占位校验。
	// 同层校验（12-22 修，恢复随机布防前必修）：GetRandomReachablePointInRadius 沿导航多边形 BFS 扩展，
	// 半径只算水平距离不管 Z，经楼梯能爬到别的楼层——蜂群（二层锚点抽到）刷在顶层实锤。
	// 可达 ≠ 同层：|点Z-锚点Z| ≥ LayerZTolerance(2500) 判跨层弃点重试（层间距 ~9900/17100，同层抖动几百内）。
	for (int32 Attempt = 0; Attempt < SpawnAttempts; ++Attempt)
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
