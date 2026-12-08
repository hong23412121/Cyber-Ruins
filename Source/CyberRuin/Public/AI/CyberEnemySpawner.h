#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "CyberEnemySpawner.generated.h"

class UCharacterMovementComponent;

/** 刷怪类型（对应 commandlet 烘焙的 /Game/XuTang/ 怪壳资产） */
UENUM(BlueprintType)
enum class ECyberSpawnerEnemy : uint8
{
	Sentinel UMETA(DisplayName = "哨兵"),
	Predator UMETA(DisplayName = "掠食者"),
	Arbiter UMETA(DisplayName = "裁决者"),
	Glitch UMETA(DisplayName = "故障体"),
	Auditor UMETA(DisplayName = "审计官"),
	SwarmHive UMETA(DisplayName = "蜂群巢")
};

/**
 * 怪物生成器（方案 §剩余缺口2：出生点/随机数量/掠食者单局上限）：
 * - 关卡里摆放，参数每图自配（数量/间隔/半径/类型）；BeginPlay 按参数逐只生成
 * - 出生点走 ValidateSpawnPoint（navmesh 投影，投不上的点拒绝刷怪防"出生即卡死"）
 * - 掠食者单局全局上限（设定 2 只）：生成前数全场活体，超出不生成——多 Spawner 共享上限
 * - OverrideEnemyClass 供自动化测试注入引擎类（不依赖 Content 资产跑测试）
 */
UCLASS()
class CYBERRUIN_API ACyberEnemySpawner : public AActor
{
	GENERATED_BODY()

public:
	ACyberEnemySpawner();

	/** 生成哪种怪（对应 /Game/XuTang/BP_Enemy_* 与 BP_SwarmHive） */
	UPROPERTY(EditAnywhere, Category = "刷怪")
	ECyberSpawnerEnemy EnemyType = ECyberSpawnerEnemy::Sentinel;

	/** 生成数量 */
	UPROPERTY(EditAnywhere, Category = "刷怪", meta = (ClampMin = 1))
	int32 SpawnCount = 1;

	/** 每只间隔(s)（错峰生成，避免同帧挤爆） */
	UPROPERTY(EditAnywhere, Category = "刷怪", meta = (ClampMin = 0.f))
	float SpawnInterval = 1.f;

	/** 出生点半径(cm)：Spawner 周围随机取点投影导航网格 */
	UPROPERTY(EditAnywhere, Category = "刷怪", meta = (ClampMin = 0.f))
	float SpawnRadius = 300.f;

	/** 掠食者单局全局上限（设定 2 只；0 = 不限制）：生成前数全场活体，超出不生成 */
	UPROPERTY(EditAnywhere, Category = "刷怪", meta = (ClampMin = 0))
	int32 PredatorGlobalLimit = 2;

	/** 开局自动生成（false = 等外部调 BeginSpawning，如对局系统按阶段触发） */
	UPROPERTY(EditAnywhere, Category = "刷怪")
	bool bAutoBegin = true;

	/** 出生点必须投影到导航网格（防"出生即卡死"；自动化测试环境无 navmesh 时关掉） */
	UPROPERTY(EditAnywhere, Category = "刷怪")
	bool bRequireNavigableSpawn = true;

	/** 测试注入用：非空则直接生成该类（自动化测试不依赖 Content 资产） */
	UPROPERTY(EditAnywhere, Category = "刷怪|Debug")
	TSubclassOf<AActor> OverrideEnemyClass;

	/** 开始生成（bAutoBegin=false 时由外部调用） */
	UFUNCTION(BlueprintCallable, Category = "刷怪")
	void BeginSpawning();

	/** 已生成数量（调试/对局系统可读） */
	UFUNCTION(BlueprintPure, Category = "刷怪")
	int32 GetSpawnedCount() const { return SpawnedCount; }

	/** 全场活体数量（上限判定用；按传入怪类 IsA 识别——生产传掠食者 BP 类，测试可注入引擎类） */
	UFUNCTION(BlueprintPure, Category = "刷怪")
	static int32 CountAliveEnemies(const UWorld* World, UClass* EnemyClass);

	virtual void BeginPlay() override;

private:
	/** 生成一只（掠食者超上限/出生点无效则跳过计入失败日志） */
	void SpawnOne();

	/** 按 EnemyType 加载怪壳 BP 类（OverrideEnemyClass 非空直接用） */
	UClass* ResolveEnemyClass() const;

	FTimerHandle SpawnTimer;

	int32 SpawnedCount = 0;

	/** 剩余待生成（含当前正在生成的一只） */
	int32 RemainingToSpawn = 0;
};
