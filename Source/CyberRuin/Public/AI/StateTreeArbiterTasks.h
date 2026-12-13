#pragma once

#include "CoreMinimal.h"
#include "Tasks/StateTreeAITask.h"
#include "StateTreeArbiterTasks.generated.h"

class AAIController;
class AActor;

/** 守盾警戒任务的实例数据 */
USTRUCT()
struct CYBERRUIN_API FStateTreeArbiterGuardTaskInstanceData
{
	GENERATED_BODY()

	/** 由 AI Schema 自动绑定的上下文 */
	UPROPERTY(EditAnywhere, Category = "Context")
	TObjectPtr<AAIController> AIController = nullptr;

	/** 离岗超过此距离走回岗位点(cm)（12-12 用户定稿 2500：500 对 x2 地图太短） */
	UPROPERTY(EditAnywhere, Category = "Parameter")
	float ReturnDistance = 2500.f;

	/** 开火距离(cm)：目标可见且更近则视为在射程内（12-12 ×2：原1200对4倍玩家/2倍地图太近） */
	UPROPERTY(EditAnywhere, Category = "Parameter")
	float FireRange = 2400.f;

	/** 命中距离(cm)：出膛瞬间目标超出此距离算落空（比 FireRange 短一截，极限射程有擦弹观感；灰盒约定，正式弹道由 Gameplay 层接管） */
	UPROPERTY(EditAnywhere, Category = "Parameter")
	float FireHitRange = 2000.f;

	/** 单发伤害（对玩家）：玩家基准 100 血 + 100 盾——远程压制 10/发 @1s */
	UPROPERTY(EditAnywhere, Category = "Parameter")
	int32 FireDamage = 10;

	/** 调试：持续可见多少秒自动破盾（真破盾事件由 Gameplay 层接手后可关） */
	UPROPERTY(EditAnywhere, Category = "Parameter")
	float DebugBreakSeconds = 6.f;

	/** 运行期：开火日志节流 */
	UPROPERTY(Transient)
	float LastFireLogTime = -1.f;

	/** 运行期：目标连续可见累计（调试自动破盾用） */
	UPROPERTY(Transient)
	float VisibleAccum = 0.f;
};

/**
 * 守盾警戒（方案 §11.4 裁决者默认态）：站在岗位上，目标可见就面朝并在射程内"开火"（测试期打日志）；
 * 盾未破永远不主动追（追杀转换由 IsShieldBroken 条件门槛控制）；
 * 离岗超距走回岗位点；调试模式连续贴近可见 DebugBreakSeconds 秒自动破盾，形成"守盾→追杀→回岗"可观测循环。
 */
USTRUCT(Meta = (DisplayName = "守盾警戒 (Arbiter Guard)", Category = "AI|Arbiter"))
struct CYBERRUIN_API FStateTreeArbiterGuardTask : public FStateTreeAITaskBase
{
	GENERATED_BODY()

	using FInstanceDataType = FStateTreeArbiterGuardTaskInstanceData;

	FStateTreeArbiterGuardTask();

	virtual const UStruct* GetInstanceDataType() const override { return FInstanceDataType::StaticStruct(); }

	virtual EStateTreeRunStatus EnterState(FStateTreeExecutionContext& Context, const FStateTreeTransitionResult& Transition) const override;
	virtual EStateTreeRunStatus Tick(FStateTreeExecutionContext& Context, const float DeltaTime) const override;
};

/** 追杀开火任务的实例数据（12-13 补：破盾追击期同款远程压制——原追杀态无攻击转换，"只追不打"用户实锤） */
USTRUCT()
struct CYBERRUIN_API FStateTreeArbiterFireTaskInstanceData
{
	GENERATED_BODY()

	/** 由 AI Schema 自动绑定的上下文 */
	UPROPERTY(EditAnywhere, Category = "Context")
	TObjectPtr<AAIController> AIController = nullptr;

	/** 开火射程(cm)：与守盾同款（树级 TargetInRange 门槛同值） */
	UPROPERTY(EditAnywhere, Category = "Parameter")
	float FireRange = 2400.f;

	/** 命中距离(cm)：出膛瞬间目标超出此距离算落空 */
	UPROPERTY(EditAnywhere, Category = "Parameter")
	float FireHitRange = 2000.f;

	/** 单发伤害（对玩家）：远程压制 10/发 @1s */
	UPROPERTY(EditAnywhere, Category = "Parameter")
	int32 FireDamage = 10;
};

/**
 * 追杀开火（12-13 补）：破盾追击期的单发开火——停移动、面向目标、走守盾同款开火管线
 * （枪口 socket → 弹道线 → 生成 BP_ArbiterBullet → 距离命中判定），动画播完 Succeeded 回追杀。
 * 出招时写 AIC->LastAttackTime（追杀→开火的 AttackReady 1s 冷却条件读它）。
 */
USTRUCT(Meta = (DisplayName = "追杀开火 (Arbiter Fire)", Category = "AI|Arbiter"))
struct CYBERRUIN_API FStateTreeArbiterFireTask : public FStateTreeAITaskBase
{
	GENERATED_BODY()

	using FInstanceDataType = FStateTreeArbiterFireTaskInstanceData;

	FStateTreeArbiterFireTask();

	virtual const UStruct* GetInstanceDataType() const override { return FInstanceDataType::StaticStruct(); }

	virtual EStateTreeRunStatus EnterState(FStateTreeExecutionContext& Context, const FStateTreeTransitionResult& Transition) const override;
	virtual EStateTreeRunStatus Tick(FStateTreeExecutionContext& Context, const float DeltaTime) const override;
};
