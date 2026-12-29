#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "AI/CyberEnemySpawner.h"
#include "CyberRandomEnemyDirector.generated.h"

class ATargetPoint;
class UPatrolRouteComponent;

/**
 * 关卡随机刷怪导演（12-16 用户定稿，WhiteBox_Level_XuTang 专用）：
 * 每次进图（BeginPlay）掷骰——点位/数量/种类每局都不同。
 *
 * 布局定稿（12-22 用户定稿二版：控故障体防互殴清场）：
 * - 顶层（玩家出生层 ~6270）：普通怪 24 + 掠食者固定 1 = 25
 * - 二层（~-3662）：普通怪 39 + 掠食者固定 1 = 40
 * - 类型预算（全局，合计 63 = 普通怪总数）：故障体 15 / 蜂群 15 / 哨兵 30 / 裁决者 3（守箱，二层）
 * - 掠食者非普通怪：不进池子固定刷 1+1，relentless 追杀（锁定无视遮挡 + 距家 20000 放弃）
 * - 底层（第三层，中心 8544,-4987,-18970）只有审计官 1 只站正中（不上两层）
 * - 哨兵第二批刷：每只独立生成 ≥3 个巡逻点（导航随机点，两两间距校验）接 PatrolRouteComponent
 * - 掠食者全局上限 2（与 Spawner 同规则）——恰好等于固定刷的 2 只，池子已无掠食者此为保险
 *
 * 随机点位：锚点=各层的战利品容器/物品位置（运行时收集，徐挪箱子无需改配置），
 * 出生点=锚点周围导航可达随机点（SpawnRadius 3000 贴锚点散布——12-22 用户定稿按锚点来，
 * 队友会调二层物资范围铺开）。
 * 校验链：同层 Z 校验（防 BFS 经楼梯跨层）→ 导航投影 → 碰撞占位胶囊扫掠（被占弃点重试）。
 * 由烘焙 commandlet 摆进关卡（SetupWhiteBoxLevel 每次删旧重摆导演，配置唯一来源=C++ 构造）。
 */
UCLASS()
class CYBERRUIN_API ACyberRandomEnemyDirector : public AActor
{
	GENERATED_BODY()

public:
	ACyberRandomEnemyDirector();

	virtual void BeginPlay() override;

	// ---------- 顶层 ----------
	UPROPERTY(EditAnywhere, Category = "刷怪|顶层")
	int32 TopMinCount = 24;

	UPROPERTY(EditAnywhere, Category = "刷怪|顶层")
	int32 TopMaxCount = 24;

	/** 顶层普通怪池（12-22 用户定稿：故障体/蜂群/哨兵——掠食者移出改固定刷，无裁决者无审计官） */
	UPROPERTY(EditAnywhere, Category = "刷怪|顶层")
	TArray<ECyberSpawnerEnemy> TopPool;

	// ---------- 二层 ----------
	UPROPERTY(EditAnywhere, Category = "刷怪|二层")
	int32 MidMinCount = 39;

	UPROPERTY(EditAnywhere, Category = "刷怪|二层")
	int32 MidMaxCount = 39;

	/** 二层普通怪池（12-22 用户定稿：故障体/蜂群/哨兵/裁决者——掠食者移出改固定刷） */
	UPROPERTY(EditAnywhere, Category = "刷怪|二层")
	TArray<ECyberSpawnerEnemy> MidPool;

	/** 裁决者每局上限（守箱 BOSS，12-23 随 200 箱×2~3 怪提升到 80） */
	UPROPERTY(EditAnywhere, Category = "刷怪|二层")
	int32 MaxArbiterPerMatch = 80;

	// ---------- 类型预算（全局，12-23 用户定稿：合计 600 = 200 箱 × 3 怪上界） ----------
	/** 故障体全局预算：互殴清场实锤（"所有怪没等主角打先被故障体打死"）后控量 */
	UPROPERTY(EditAnywhere, Category = "刷怪")
	int32 GlitchBudget = 120;

	/** 蜂群全局预算（坨） */
	UPROPERTY(EditAnywhere, Category = "刷怪")
	int32 SwarmBudget = 100;

	/** 哨兵全局预算 */
	UPROPERTY(EditAnywhere, Category = "刷怪")
	int32 SentinelBudget = 300;

	// ---------- 底层 ----------
	/** 审计官出生点（12-22 用户定稿第三层中心；运行时大范围投影导航贴地） */
	UPROPERTY(EditAnywhere, Category = "刷怪|底层")
	FVector AuditorSpawnPoint = FVector(8544.f, -4987.f, -18970.f);

	// ---------- 通用 ----------
	/** 锚点周围采样半径(cm)：随机点=锚点周围导航可达点（12-22 用户定稿按锚点散布——队友会调二层物资范围铺开） */
	UPROPERTY(EditAnywhere, Category = "刷怪")
	float SpawnRadius = 3000.f;

	/** 单只出生点采样重试次数 */
	UPROPERTY(EditAnywhere, Category = "刷怪")
	int32 SpawnAttempts = 10;

	/** 哨兵巡逻点数（用户定稿 ≥3） */
	UPROPERTY(EditAnywhere, Category = "刷怪")
	int32 SentinelPatrolPointCount = 3;

	/** 巡逻点离哨兵距离范围(cm)：方案 §3.4 巡逻点两两 4~12m */
	UPROPERTY(EditAnywhere, Category = "刷怪")
	float SentinelPatrolMinDist = 400.f;

	UPROPERTY(EditAnywhere, Category = "刷怪")
	float SentinelPatrolMaxDist = 1200.f;

	/** 第二批（哨兵+巡逻点）延迟(s)：0=第一批同帧后立即 */
	UPROPERTY(EditAnywhere, Category = "刷怪")
	float SecondWaveDelay = 0.f;

	// ---------- 战利品随机化 + 出生点保护（用户定稿） ----------
	/** 是否每局随机重排宝箱/物资位置（并统一尺寸、补蓝辉光、清理地下二层宝箱） */
	UPROPERTY(EditAnywhere, Category = "战利品")
	bool bRandomizeLoot = true;

	/** 物资箱分层数量（12-29 用户定稿：地面层多、地下一层十几个二十几个、地下二层不生成） */
	UPROPERTY(EditAnywhere, Category = "战利品")
	int32 TopLootCount = 140;

	UPROPERTY(EditAnywhere, Category = "战利品")
	int32 MidLootCount = 18;

	/** 宝箱统一 Actor Scale：主角实际缩放 4 倍（身高约 720cm），5.0 => 可见网格约 725×719×418cm（高度到角色胯骨/腰线） */
	UPROPERTY(EditAnywhere, Category = "战利品")
	float LootContainerScale = 5.0f;

	/** 旧字段保留兼容序列化：已取消「每箱把守怪」，怪物改为全层独立巡逻 */
	UPROPERTY(EditAnywhere, Category = "刷怪")
	int32 MinEnemiesPerLoot = 0;

	UPROPERTY(EditAnywhere, Category = "刷怪")
	int32 MaxEnemiesPerLoot = 0;

	/** 与物资箱解绑后，各层独立巡逻的普通怪总数 */
	UPROPERTY(EditAnywhere, Category = "刷怪")
	int32 TopRoamingEnemyCount = 85;

	UPROPERTY(EditAnywhere, Category = "刷怪")
	int32 MidRoamingEnemyCount = 35;

	/** 与物资箱联动的蜂巢数（仅这些蜂群会在玩家开箱时吸引过来） */
	UPROPERTY(EditAnywhere, Category = "刷怪")
	int32 TopLootHiveCount = 45;

	UPROPERTY(EditAnywhere, Category = "刷怪")
	int32 MidLootHiveCount = 8;

	/** 出生点安全半径(cm)：此范围内不刷怪、不放宝箱 */
	UPROPERTY(EditAnywhere, Category = "刷怪")
	float PlayerStartSafeRadius = 4000.f;

	/** 宝箱之间最小间距(cm)：箱子可见宽约 7.2m，9m 硬约束防重叠；候选不足时逐档放宽保底箱数 */
	UPROPERTY(EditAnywhere, Category = "战利品")
	float MinLootSpacing = 900.f;

	/** 进图后延迟启动布防(s)：让 LoadMap 先完成，避免导航/布防阻塞切图 */
	UPROPERTY(EditAnywhere, Category = "战利品")
	float StartupDelay = 0.35f;

private:
	/** 12-17 隔离测试（验收后删）：出生点旁固定刷 1 哨兵 + 1 故障体，验证可见/索敌/攻击链路 */
	void DebugSpawnBesidePlayerStart();

	/** 怪壳类映射（与 Spawner 同源表） */
	UClass* ResolveEnemyClass(ECyberSpawnerEnemy Type) const;

	/** 收集层锚点：该层的战利品容器/物品位置（|Z-FloorZ|<2500） */
	void CollectAnchors(float FloorZ, TArray<FVector>& OutContainers, TArray<FVector>& OutItems) const;

	/** 每局随机重排战利品：统一模型/尺寸/蓝辉光、全图最远点均匀布点、地下二层禁箱、出生点保护 */
	void RandomizeLoot();

	/** 延迟启动入口：LoadMap 完成后再随机布防，避免阻塞切图 */
	void RunDirector();

	/** 采样本层贴地合法候选点（地面射线+同层容差+出生点保护+碰撞校验），供物资箱/怪物共用 */
	void SampleFloorCandidates(float FloorZ, const TArray<AActor*>& IgnoreActors, TArray<FVector>& OutCandidates,
		int32& OutRejProj, int32& OutRejLayer, int32& OutRejStart, int32& OutRejOverlap) const;

	/** 怪物与物资箱解绑：按层均匀贴地刷独立巡逻怪 */
	void SpawnRoamingEnemies(float FloorZ, const TArray<ECyberSpawnerEnemy>& Pool, int32 TargetCount,
		int32& GlitchLeft, int32& SwarmLeft, int32& SentinelLeft, int32& ArbiterLeft, int32& OutSpawned, int32& OutFailed);

	/** 在选中的物资箱旁生成绑定蜂群（只有开该箱时蜂群才来） */
	void SpawnLootBoundHives(const TArray<AActor*>& Boxes, int32 Count);

	/** 取关卡玩家出生点（找不到返回 false） */
	bool GetPlayerStartLocation(FVector& OutLoc) const;

	/** 锚点数组周围取导航随机出生点（随机挑锚点→可达随机点→同层校验→投影校验→碰撞占位校验），
	 * Radius=0 用 SpawnRadius；失败 false */
	bool FindSpawnPoint(const TArray<FVector>& Anchors, FVector& OutPoint, float Radius = 0.f, int32 MaxAttempts = 0) const;

	/** 刷一只怪在指定点（掠食者全局上限内校验），失败 nullptr */
	AActor* SpawnEnemy(ECyberSpawnerEnemy Type, const FVector& Point) const;

	/** 第二批：刷哨兵+生成独立巡逻点接 PatrolRouteComponent */
	void SpawnSentinelWithPatrol(const FVector& Point);

	/** 给哨兵生成独立巡逻点（导航随机点，两两间距校验）并填进 PatrolRouteComponent */
	void BuildPatrolRoute(APawn* SentinelPawn) const;

	/** 全场掠食者活体计数（全局上限用） */
	int32 CountAlivePredators() const;

	/** 掠食者单局全局上限（与 Spawner 同规则；0 = 不限制） */
	static constexpr int32 PredatorGlobalLimit = 2;

	/** 第二批待刷哨兵出生点（第一批抽到哨兵时记点延迟刷） */
	TArray<FVector> PendingSentinelPoints;

	/** 启动等待导航的轮询句柄（就绪后清除，防止重复布防） */
	FTimerHandle StartupTimerHandle;

	/** 幂等保护：单局只布防一次 */
	bool bDirectorStarted = false;
};
