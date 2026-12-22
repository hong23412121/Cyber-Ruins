#pragma once

#include "CoreMinimal.h"
#include "Tasks/StateTreeAITask.h"
#include "StateTreeGlitchTasks.generated.h"

class AAIController;

/** 随机漫游任务的实例数据 */
USTRUCT()
struct CYBERRUIN_API FStateTreeGlitchRoamTaskInstanceData
{
	GENERATED_BODY()

	/** 由 AI Schema 自动绑定的上下文 */
	UPROPERTY(EditAnywhere, Category = "Context")
	TObjectPtr<AAIController> AIController = nullptr;

	/** 漫游环带内径/外径(cm)：绕出生点（最深处守区）取随机点 */
	UPROPERTY(EditAnywhere, Category = "Parameter")
	float RoamInnerRadius = 1000.f;

	UPROPERTY(EditAnywhere, Category = "Parameter")
	float RoamOuterRadius = 2400.f;

	/** 到点后随机发呆时长上限(s)：0~此值随机——"行为更随机"的节奏来源 */
	UPROPERTY(EditAnywhere, Category = "Parameter")
	float IdleSecondsMax = 2.5f;

	/** 发呆时原地扫描角速度(度/秒)：0 = 站桩不转 */
	UPROPERTY(EditAnywhere, Category = "Parameter")
	float ScanDegreesPerSecond = 45.f;

	/** 发呆扫描摆幅(度)：左右张望各转此角度后折返（12-17 改：原持续单向旋转观感"转圈"诡异，
	 * 摆动折返像人转头张望） */
	UPROPERTY(EditAnywhere, Category = "Parameter")
	float ScanSwingDegrees = 60.f;

	/** 运行期：是否在发呆 */
	UPROPERTY(Transient)
	bool bIdling = false;

	/** 运行期：发呆剩余时长 */
	UPROPERTY(Transient)
	float IdleTimer = 0.f;

	/** 运行期：扫描方向（+1/-1 随机，到摆幅边界折返） */
	UPROPERTY(Transient)
	float ScanDirection = 1.f;

	/** 运行期：本次发呆累计扫描角度（折返判定用） */
	UPROPERTY(Transient)
	float ScanAccumulatedDegrees = 0.f;

	/** 运行期：上次发 MoveTo 的时刻（坏点重选节流） */
	UPROPERTY(Transient)
	float LastRequestTime = -1.f;
};

/**
 * 随机漫游（故障体默认态）：绕出生点环带随机点永续游走，到点后随机时长发呆 +
 * 随机方向原地扫描，再走下一点。点/发呆时长/扫描方向全随机——三重随机让行为不可预测。
 * 任务内自循环：到达/走不通冷却半秒后进入发呆，永不主动完成。
 */
USTRUCT(Meta = (DisplayName = "随机漫游 (Glitch Roam)", Category = "AI|Glitch"))
struct CYBERRUIN_API FStateTreeGlitchRoamTask : public FStateTreeAITaskBase
{
	GENERATED_BODY()

	using FInstanceDataType = FStateTreeGlitchRoamTaskInstanceData;

	FStateTreeGlitchRoamTask();

	virtual const UStruct* GetInstanceDataType() const override { return FInstanceDataType::StaticStruct(); }

	virtual EStateTreeRunStatus EnterState(FStateTreeExecutionContext& Context, const FStateTreeTransitionResult& Transition) const override;
	virtual EStateTreeRunStatus Tick(FStateTreeExecutionContext& Context, const float DeltaTime) const override;
};

/** 乱拳近战任务的实例数据 */
USTRUCT()
struct CYBERRUIN_API FStateTreeGlitchMeleeTaskInstanceData
{
	GENERATED_BODY()

	/** 由 AI Schema 自动绑定的上下文 */
	UPROPERTY(EditAnywhere, Category = "Context")
	TObjectPtr<AAIController> AIController = nullptr;

	/** 命中判定距离(cm)：出招后目标不超出此距离才算命中 */
	UPROPERTY(EditAnywhere, Category = "Parameter")
	float HitRange = 500.f;

	/** 单次命中伤害：对怪真实结算（TryReceiveHit 全链路），对玩家打日志待 Gameplay 层接 */
	UPROPERTY(EditAnywhere, Category = "Parameter")
	int32 Damage = 15;

	/** 出招延迟(s)：进入攻击后隔多久做命中判定（对上动画打击点，与哨兵 StrikeDelay 同源校准） */
	UPROPERTY(EditAnywhere, Category = "Parameter")
	float StrikeDelay = 0.35f;

	/** 运行期：是否已做过命中判定 */
	UPROPERTY(Transient)
	bool bStruck = false;

	/** 运行期：命中判定倒计时 */
	UPROPERTY(Transient)
	float StrikeTimer = 0.f;
};

/**
 * 乱拳近战（故障体攻击，敌我不分结算）：贴身出招——停移动、面向目标、播主行动动画，
 * StrikeDelay 打击点后结算：目标是怪 → 直接调对方 AIC 的 TryReceiveHit（真实扣血/受击动画/
 * 死亡链路全通；打审计官则其力场期伤害转击退——虚函数自然生效）；目标是玩家 → 打日志
 * （与其他怪一致，待 Gameplay 层接伤害）。动作播完 Succeeded 回追击。
 * 出招时写 AIC->LastAttackTime（AttackReady 冷却条件读它，冷却内不再进攻击态）。
 */
USTRUCT(Meta = (DisplayName = "乱拳近战 (Glitch Melee)", Category = "AI|Glitch"))
struct CYBERRUIN_API FStateTreeGlitchMeleeTask : public FStateTreeAITaskBase
{
	GENERATED_BODY()

	using FInstanceDataType = FStateTreeGlitchMeleeTaskInstanceData;

	FStateTreeGlitchMeleeTask();

	virtual const UStruct* GetInstanceDataType() const override { return FInstanceDataType::StaticStruct(); }

	virtual EStateTreeRunStatus EnterState(FStateTreeExecutionContext& Context, const FStateTreeTransitionResult& Transition) const override;
	virtual EStateTreeRunStatus Tick(FStateTreeExecutionContext& Context, const float DeltaTime) const override;
};
