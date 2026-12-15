#pragma once

#include "CoreMinimal.h"
#include "Tasks/StateTreeAITask.h"
#include "StateTreePredatorTasks.generated.h"

class AAIController;

/** 索敌漫游任务的实例数据 */
USTRUCT()
struct CYBERRUIN_API FStateTreePredatorRoamTaskInstanceData
{
	GENERATED_BODY()

	/** 由 AI Schema 自动绑定的上下文 */
	UPROPERTY(EditAnywhere, Category = "Context")
	TObjectPtr<AAIController> AIController = nullptr;

	/** 漫游环带内径/外径(cm)：绕出生点随机可达点 */
	UPROPERTY(EditAnywhere, Category = "Parameter")
	float RoamInnerRadius = 1200.f;

	UPROPERTY(EditAnywhere, Category = "Parameter")
	float RoamOuterRadius = 2000.f;

	/** 运行期：上次发 MoveTo 的时刻（坏点重选节流） */
	UPROPERTY(Transient)
	float LastRequestTime = -1.f;
};

/**
 * 索敌漫游（方案 §11.3 掠食者默认态）：绕出生点环带随机可达点永续游走，等感知看见玩家。
 * 任务内自循环：到达/走不通冷却半秒后取下一个点，永不主动完成。
 */
USTRUCT(Meta = (DisplayName = "索敌漫游 (Predator Roam)", Category = "AI|Predator"))
struct CYBERRUIN_API FStateTreePredatorRoamTask : public FStateTreeAITaskBase
{
	GENERATED_BODY()

	using FInstanceDataType = FStateTreePredatorRoamTaskInstanceData;

	FStateTreePredatorRoamTask();

	virtual const UStruct* GetInstanceDataType() const override { return FInstanceDataType::StaticStruct(); }

	virtual EStateTreeRunStatus EnterState(FStateTreeExecutionContext& Context, const FStateTreeTransitionResult& Transition) const override;
	virtual EStateTreeRunStatus Tick(FStateTreeExecutionContext& Context, const float DeltaTime) const override;
};

/** 绕后接近任务的实例数据 */
USTRUCT()
struct CYBERRUIN_API FStateTreePredatorFlankTaskInstanceData
{
	GENERATED_BODY()

	UPROPERTY(EditAnywhere, Category = "Context")
	TObjectPtr<AAIController> AIController = nullptr;

	/** 绕后距离(cm)，方案 §12.1 初值 450 */
	UPROPERTY(EditAnywhere, Category = "Parameter")
	float FlankDistance = 2250.f;

	/** 背后取样半角(度)：取样范围 = 正背后 ± 此值（中心向外优先，见 GetFlankPoint） */
	UPROPERTY(EditAnywhere, Category = "Parameter")
	float SampleArcDegrees = 60.f;

	/** 到点判定半径(cm) */
	UPROPERTY(EditAnywhere, Category = "Parameter")
	float AcceptanceRadius = 800.f;

	/** 重寻路间隔(秒)：目标移动时绕后点跟着刷新 */
	UPROPERTY(EditAnywhere, Category = "Parameter")
	float RepathInterval = 0.5f;

	/** 运行期：当前绕后点与上次刷新时刻 */
	UPROPERTY(Transient)
	FVector FlankPoint = FVector::ZeroVector;

	UPROPERTY(Transient)
	float LastRepathTime = -1.f;

	/** 运行期：FlankPoint 是否有效（取样失败=无效，Tick 按间隔重试；
	 * 不再失败兜进背刺空冲——12-13 日志实锤：OnStateCompleted 不分成败，Failed 也进背刺） */
	UPROPERTY(Transient)
	bool bFlankPointValid = false;
};

/**
 * 绕后接近（方案 §11.3）：GetFlankPoint 取目标背后扇形点 → MoveTo，按间隔刷新跟随目标；
 * 到点 → Succeeded（转背刺判定）；取点失败/目标丢失 → Failed（回索敌漫游）。
 */
USTRUCT(Meta = (DisplayName = "绕后接近 (Predator Flank)", Category = "AI|Predator"))
struct CYBERRUIN_API FStateTreePredatorFlankTask : public FStateTreeAITaskBase
{
	GENERATED_BODY()

	using FInstanceDataType = FStateTreePredatorFlankTaskInstanceData;

	FStateTreePredatorFlankTask();

	virtual const UStruct* GetInstanceDataType() const override { return FInstanceDataType::StaticStruct(); }

	virtual EStateTreeRunStatus EnterState(FStateTreeExecutionContext& Context, const FStateTreeTransitionResult& Transition) const override;
	virtual EStateTreeRunStatus Tick(FStateTreeExecutionContext& Context, const float DeltaTime) const override;
};

/** 背刺判定任务的实例数据 */
USTRUCT()
struct CYBERRUIN_API FStateTreePredatorBackstabTaskInstanceData
{
	GENERATED_BODY()

	UPROPERTY(EditAnywhere, Category = "Context")
	TObjectPtr<AAIController> AIController = nullptr;

	/** 背刺距离上限(cm)，方案 §11.3 初值 160 */
	UPROPERTY(EditAnywhere, Category = "Parameter")
	float BackstabRange = 400.f;

	/** 背刺伤害（对玩家）：玩家基准 100 血 + 100 盾——刺客大伤害 35/次（3 次破盾） */
	UPROPERTY(EditAnywhere, Category = "Parameter")
	int32 Damage = 35;
};

/**
 * 贴身背刺（12-13 用户定稿重做：废弃"绕后取点→冲刺"刺客流程——识别到人直接追击，进圈即刺）：
 * 进背刺圈（≤BackstabRange）出刺：目标背后 110° 扇形全额背刺，正面/侧面半伤普通刺。
 * 出刺写 AIC->LastAttackTime（追击→背刺的 AttackReady 冷却条件读它）。
 */
USTRUCT(Meta = (DisplayName = "贴身背刺 (Predator Backstab)", Category = "AI|Predator"))
struct CYBERRUIN_API FStateTreePredatorBackstabTask : public FStateTreeAITaskBase
{
	GENERATED_BODY()

	using FInstanceDataType = FStateTreePredatorBackstabTaskInstanceData;

	FStateTreePredatorBackstabTask();

	virtual const UStruct* GetInstanceDataType() const override { return FInstanceDataType::StaticStruct(); }

	virtual EStateTreeRunStatus EnterState(FStateTreeExecutionContext& Context, const FStateTreeTransitionResult& Transition) const override;
};

/** 被发现游走任务的实例数据 */
USTRUCT()
struct CYBERRUIN_API FStateTreePredatorSpottedTaskInstanceData
{
	GENERATED_BODY()

	UPROPERTY(EditAnywhere, Category = "Context")
	TObjectPtr<AAIController> AIController = nullptr;

	/** 撤离时长(秒)：方案 §11.3 初值 3 */
	UPROPERTY(EditAnywhere, Category = "Parameter")
	float WanderSeconds = 3.f;

	/** 撤离距离(cm)：沿"玩家→掠食者"方向退 WanderRadius~2×WanderRadius */
	UPROPERTY(EditAnywhere, Category = "Parameter")
	float WanderRadius = 800.f;

	/** 运行期：已撤离时长与上次取点时刻 */
	UPROPERTY(Transient)
	float Elapsed = 0.f;

	UPROPERTY(Transient)
	float LastRequestTime = -1.f;
};

/**
 * 被发现掉头撤离（方案 §11.3 被发现态，PIE 反馈修订）：沿"玩家→掠食者"方向退 WanderSeconds 秒后回索敌漫游
 * 重新找时机；不再围玩家转圈游走（围着转圈在观感上就是"在离我不远的地方晃悠还不来偷背"）。
 * 期间目标丢失 → Failed 兜底。
 */
USTRUCT(Meta = (DisplayName = "被发现撤离 (Predator Spotted)", Category = "AI|Predator"))
struct CYBERRUIN_API FStateTreePredatorSpottedTask : public FStateTreeAITaskBase
{
	GENERATED_BODY()

	using FInstanceDataType = FStateTreePredatorSpottedTaskInstanceData;

	FStateTreePredatorSpottedTask();

	virtual const UStruct* GetInstanceDataType() const override { return FInstanceDataType::StaticStruct(); }

	virtual EStateTreeRunStatus EnterState(FStateTreeExecutionContext& Context, const FStateTreeTransitionResult& Transition) const override;
	virtual EStateTreeRunStatus Tick(FStateTreeExecutionContext& Context, const float DeltaTime) const override;
};
