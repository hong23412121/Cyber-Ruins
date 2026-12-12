#include "AI/CyberEnemySpawner.h"

#include "AI/CyberAIFunctionLibrary.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "GameFramework/Character.h"
#include "TimerManager.h"

namespace
{
	/** EnemyType → 怪壳 BP 资产路径（commandlet 烘焙产物） */
	const TCHAR* GetEnemyAssetPath(ECyberSpawnerEnemy Type)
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
}

ACyberEnemySpawner::ACyberEnemySpawner()
{
	PrimaryActorTick.bCanEverTick = false;
}

void ACyberEnemySpawner::BeginPlay()
{
	Super::BeginPlay();

	if (bAutoBegin)
	{
		BeginSpawning();
	}
}

void ACyberEnemySpawner::BeginSpawning()
{
	UWorld* World = GetWorld();
	if (!World || RemainingToSpawn > 0)
	{
		return;
	}

	RemainingToSpawn = SpawnCount;
	UE_LOG(LogTemp, Display, TEXT("[Spawner] %s 开始生成：%s ×%d（间隔 %.1fs，半径 %.0fcm）"),
		*GetName(), *UEnum::GetDisplayValueAsText(EnemyType).ToString(), SpawnCount, SpawnInterval, SpawnRadius);

	// 首只立即生成，后续按间隔错峰
	SpawnOne();
}

UClass* ACyberEnemySpawner::ResolveEnemyClass() const
{
	if (OverrideEnemyClass)
	{
		return OverrideEnemyClass;
	}

	const TCHAR* AssetPath = GetEnemyAssetPath(EnemyType);
	UClass* EnemyClass = AssetPath ? LoadObject<UClass>(nullptr, AssetPath) : nullptr;
	if (!EnemyClass)
	{
		UE_LOG(LogTemp, Warning, TEXT("[Spawner] %s 找不到怪壳资产 %s（commandlet 烘焙产物缺失？）"),
			*GetName(), AssetPath ? AssetPath : TEXT("(未知类型)"));
	}
	return EnemyClass;
}

int32 ACyberEnemySpawner::CountAliveEnemies(const UWorld* World, UClass* EnemyClass)
{
	if (!World || !EnemyClass)
	{
		return 0;
	}

	// 按传入怪类识别（IsA 覆盖其子类）；只数活体
	int32 Count = 0;
	for (TActorIterator<AActor> It(const_cast<UWorld*>(World), EnemyClass); It; ++It)
	{
		if (IsValid(*It))
		{
			++Count;
		}
	}
	return Count;
}

void ACyberEnemySpawner::SpawnOne()
{
	UWorld* World = GetWorld();
	if (!World || RemainingToSpawn <= 0)
	{
		return;
	}

	UClass* EnemyClass = ResolveEnemyClass();
	if (!EnemyClass)
	{
		RemainingToSpawn = 0;
		GetWorldTimerManager().ClearTimer(SpawnTimer);
		return;
	}

	// 掠食者单局上限（设定 2 只）：全场活体计数，多 Spawner 共享
	if (EnemyType == ECyberSpawnerEnemy::Predator && PredatorGlobalLimit > 0)
	{
		const int32 Alive = CountAliveEnemies(World, EnemyClass);
		if (Alive >= PredatorGlobalLimit)
		{
			UE_LOG(LogTemp, Warning, TEXT("[Spawner] %s 掠食者单局上限 %d 已满（全场活体 %d），本只跳过"),
				*GetName(), PredatorGlobalLimit, Alive);
			RemainingToSpawn = 0;
			GetWorldTimerManager().ClearTimer(SpawnTimer);
			return;
		}
	}

	// 出生点：Spawner 周围随机取点投影导航网格（投不上拒绝刷怪，防"出生即卡死"）
	FVector SpawnLocation = GetActorLocation();
	bool bValidPoint = false;
	if (!bRequireNavigableSpawn)
	{
		// 无 navmesh 校验模式（自动化测试环境）：直接用随机点
		SpawnLocation = GetActorLocation() + FVector(FMath::FRandRange(-SpawnRadius, SpawnRadius), FMath::FRandRange(-SpawnRadius, SpawnRadius), 0.f);
		bValidPoint = true;
	}
	else if (SpawnRadius <= 0.f)
	{
		bValidPoint = UCyberAIFunctionLibrary::ValidateSpawnPoint(this, SpawnLocation, SpawnLocation);
	}
	else
	{
		for (int32 Attempt = 0; Attempt < 5 && !bValidPoint; ++Attempt)
		{
			const FVector Candidate = GetActorLocation() + FVector(FMath::FRandRange(-SpawnRadius, SpawnRadius), FMath::FRandRange(-SpawnRadius, SpawnRadius), 0.f);
			bValidPoint = UCyberAIFunctionLibrary::ValidateSpawnPoint(this, Candidate, SpawnLocation);
		}
	}

	if (bValidPoint)
	{
		FActorSpawnParameters Params;
		Params.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AdjustIfPossibleButAlwaysSpawn;
		AActor* Spawned = World->SpawnActor<AActor>(EnemyClass, SpawnLocation, GetActorRotation(), Params);
		if (Spawned)
		{
			++SpawnedCount;
			UE_LOG(LogTemp, Display, TEXT("[Spawner] %s 生成 %s（%d/%d）"), *GetName(), *Spawned->GetName(), SpawnedCount, SpawnCount);
		}
	}
	else
	{
		UE_LOG(LogTemp, Warning, TEXT("[Spawner] %s 出生点投影失败（周围 %.0fcm 无导航网格），本只跳过"), *GetName(), SpawnRadius);
	}

	--RemainingToSpawn;
	if (RemainingToSpawn > 0)
	{
		if (SpawnInterval > 0.f)
		{
			GetWorldTimerManager().SetTimer(SpawnTimer, this, &ACyberEnemySpawner::SpawnOne, SpawnInterval, false);
		}
		else
		{
			SpawnOne(); // 间隔 0 = 同步连发（自动化测试环境无定时器 tick）
		}
	}
}
