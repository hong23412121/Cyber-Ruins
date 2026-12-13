#pragma once

#include "CoreMinimal.h"
#include "Tasks/StateTreeAITask.h"
#include "StateTreeAuditorTasks.generated.h"

class AAIController;

/** 审计官攻击选型参数（距离 + 冷却，方案 §九） */
USTRUCT()
struct CYBERRUIN_API FStateTreeAuditorAttackTaskInstanceData
{
	GENERATED_BODY()

	/** 由 AI Schema 自动绑定的上下文 */
	UPROPERTY(EditAnywhere, Category = "Context")
	TObjectPtr<AAIController> AIController = nullptr;

	/** 拳击出招距离(cm) */
	UPROPERTY(EditAnywhere, Category = "Parameter")
	float PunchRange = 440.f;

	/** 拳击冷却(s)：20/刀 @1.8s（v2.4 数值表） */
	UPROPERTY(EditAnywhere, Category = "Parameter")
	float PunchCooldown = 1.8f;

	/** 反手出招距离(cm) */
	UPROPERTY(EditAnywhere, Category = "Parameter")
	float BackhandRange = 480.f;

	/** 反手冷却(s)：12-13 用户定稿 2.4→5→8——出招位 ~2.3s/个，5s 时反手每周期占 2 位把拳击饿死
	 *（"三个上级全冷却"的拳击窗口每轮仅 ~0.4s 宽，出招位总刚好滑过去）；8s = 勾取臂1+AOE1+反手1+拳击1-2 */
	UPROPERTY(EditAnywhere, Category = "Parameter")
	float BackhandCooldown = 8.f;

	/** AOE 出招距离(cm)：范围内群伤。12-13 用户定稿 640→900——压中距离风筝带（>900 才真安全） */
	UPROPERTY(EditAnywhere, Category = "Parameter")
	float AoeRange = 900.f;

	/** AOE 冷却(s)：12-13 用户定稿 6→10——大招节流，近战轮招有戏份 */
	UPROPERTY(EditAnywhere, Category = "Parameter")
	float AoeCooldown = 10.f;

	/** 勾取臂出招距离(cm)：命中偷最贵遗物 */
	UPROPERTY(EditAnywhere, Category = "Parameter")
	float GrabRange = 520.f;

	/** 勾取臂冷却(s)（偷取节流） */
	UPROPERTY(EditAnywhere, Category = "Parameter")
	float GrabCooldown = 10.f;

	/** 是否允许勾取臂（力场期专属：物资线背包接口未接线前也可先关） */
	UPROPERTY(EditAnywhere, Category = "Parameter")
	bool bAllowGrab = true;

	/** 是否允许 AOE（关掉 = 纯近战对照测试） */
	UPROPERTY(EditAnywhere, Category = "Parameter")
	bool bAllowAoe = true;
};

/**
 * 审计官攻击（方案 §九：距离+冷却选型 → 蒙太奇 → 生效帧结算 → 收招回追击）：
 * 进入时按优先级 勾取臂 > AOE > 反手 > 拳击 选一个"够近且冷却就绪"的类型播对应蒙太奇；
 * 命中与伤害结算由蒙太奇里的攻击生效帧通知（UCyberAttackHitAnimNotify）回调 AIC 完成，
 * 本任务只管选型、播放与收招（AIC 一次性动作倒计时归零 = Succeeded 回追击）。
 * 全类型都在冷却/距离外 → Failed（转换兜回追击继续贴身）。
 * 自包含零绑定。
 */
USTRUCT(Meta = (DisplayName = "审计官攻击 (Auditor Attack)", Category = "AI|Auditor"))
struct CYBERRUIN_API FStateTreeAuditorAttackTask : public FStateTreeAITaskBase
{
	GENERATED_BODY()

	using FInstanceDataType = FStateTreeAuditorAttackTaskInstanceData;

	FStateTreeAuditorAttackTask();

	virtual const UStruct* GetInstanceDataType() const override { return FInstanceDataType::StaticStruct(); }

	virtual EStateTreeRunStatus EnterState(FStateTreeExecutionContext& Context, const FStateTreeTransitionResult& Transition) const override;
	virtual EStateTreeRunStatus Tick(FStateTreeExecutionContext& Context, const float DeltaTime) const override;
};
