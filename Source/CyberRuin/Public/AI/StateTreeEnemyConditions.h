#pragma once

#include "CoreMinimal.h"
#include "StateTreeConditionBase.h"
#include "StateTreeEnemyConditions.generated.h"

class AAIController;

/** 卡死判断条件的实例数据 */
USTRUCT()
struct CYBERRUIN_API FStateTreeIsStuckConditionInstanceData
{
	GENERATED_BODY()

	/** 由 AI Schema 自动绑定的上下文 */
	UPROPERTY(EditAnywhere, Category = "Context")
	TObjectPtr<AAIController> AIController = nullptr;
};

/**
 * 卡死判断（方案 §四）：直接读怪身上 AntiStuckComponent 的 bStuck。
 * 用于所有状态的最高优先转换（OnTick → 解卡状态）。
 */
USTRUCT(Meta = (DisplayName = "卡死判断 (Is Stuck)", Category = "AI|Patrol"))
struct CYBERRUIN_API FStateTreeIsStuckCondition : public FStateTreeConditionBase
{
	GENERATED_BODY()

	using FInstanceDataType = FStateTreeIsStuckConditionInstanceData;

	virtual const UStruct* GetInstanceDataType() const override { return FInstanceDataType::StaticStruct(); }

	virtual bool TestCondition(FStateTreeExecutionContext& Context) const override;
};

/** 离家过远条件的实例数据 */
USTRUCT()
struct CYBERRUIN_API FStateTreeIsFarFromHomeConditionInstanceData
{
	GENERATED_BODY()

	/** 由 AI Schema 自动绑定的上下文 */
	UPROPERTY(EditAnywhere, Category = "Context")
	TObjectPtr<AAIController> AIController = nullptr;

	/** 距离阈值(cm)：哨兵 1500，裁决者资产里改 3000 */
	UPROPERTY(EditAnywhere, Category = "Parameter")
	float MaxDistance = 1500.f;

	/** 取反（引擎内置条件同款）：true = 离家【不】过远才通过——12-17 漫游/待机兜底追击转换用，
	 * 防 Leash 拉回漫游后兜底又立即拉回追杀的死循环（"进入追杀"连刷实锤） */
	UPROPERTY(EditAnywhere, Category = "Parameter")
	bool bInvert = false;
};

/**
 * 离家过远判断（方案 §五 leash）：怪距出生点超过 MaxDistance 即通过。
 * 用于追击状态转回巡逻（哨兵教学定位，不追远）。
 */
USTRUCT(Meta = (DisplayName = "离家过远 (Is Far From Home)", Category = "AI|Patrol"))
struct CYBERRUIN_API FStateTreeIsFarFromHomeCondition : public FStateTreeConditionBase
{
	GENERATED_BODY()

	using FInstanceDataType = FStateTreeIsFarFromHomeConditionInstanceData;

	virtual const UStruct* GetInstanceDataType() const override { return FInstanceDataType::StaticStruct(); }

	virtual bool TestCondition(FStateTreeExecutionContext& Context) const override;
};

/** 有目标条件的实例数据 */
USTRUCT()
struct CYBERRUIN_API FStateTreeHasTargetConditionInstanceData
{
	GENERATED_BODY()

	UPROPERTY(EditAnywhere, Category = "Context")
	TObjectPtr<AAIController> AIController = nullptr;
};

/**
 * 有目标判断：AIC 的 CurrentTarget 非空即通过。
 * 掠食者索敌漫游重咬目标（背刺/游走结束后目标还在视野记忆里 → 立即再绕后）。
 */
USTRUCT(Meta = (DisplayName = "有目标 (Has Target)", Category = "AI|Common"))
struct CYBERRUIN_API FStateTreeHasTargetCondition : public FStateTreeConditionBase
{
	GENERATED_BODY()

	using FInstanceDataType = FStateTreeHasTargetConditionInstanceData;

	virtual const UStruct* GetInstanceDataType() const override { return FInstanceDataType::StaticStruct(); }

	virtual bool TestCondition(FStateTreeExecutionContext& Context) const override;
};

/** 被玩家察觉条件的实例数据 */USTRUCT()
struct CYBERRUIN_API FStateTreeIsSpottedConditionInstanceData
{
	GENERATED_BODY()

	UPROPERTY(EditAnywhere, Category = "Context")
	TObjectPtr<AAIController> AIController = nullptr;

	/** 玩家多近内角色面朝它即算"被察觉"(cm) */
	UPROPERTY(EditAnywhere, Category = "Parameter")
	float SpotRadius = 1200.f;

	/** 玩家视线半角(度)：以角色朝向为轴的视线锥内即被察觉（绑角色不绑相机） */
	UPROPERTY(EditAnywhere, Category = "Parameter")
	float SpotHalfAngleDegrees = 60.f;

	/** 贴身锁定距离：玩家与怪距离小于此值时不判被察觉（背刺扑击发动后转身面对也拦不住，只有走位能躲）；0 = 不启用 */
	UPROPERTY(EditAnywhere, Category = "Parameter")
	float MinDistance = 0.f;
};

/**
 * 被玩家察觉判断（方案 §11.3 掠食者"被察觉"触发）：
 * 玩家在 SpotRadius 内、视线无遮挡、且怪处在**角色朝向**为轴的视线锥内 → 通过（绑角色不绑相机——
 * 第三人称里镜头回头看它不算"看见"，转身脸朝它才算，与背刺"背后 90° 扇形"判定源一致）。
 * 用于掠食者绕后途中被玩家转身看见 → 转"被发现"撤离。
 */
USTRUCT(Meta = (DisplayName = "被玩家察觉 (Is Spotted)", Category = "AI|Predator"))
struct CYBERRUIN_API FStateTreeIsSpottedCondition : public FStateTreeConditionBase
{
	GENERATED_BODY()

	using FInstanceDataType = FStateTreeIsSpottedConditionInstanceData;

	virtual const UStruct* GetInstanceDataType() const override { return FInstanceDataType::StaticStruct(); }

	virtual bool TestCondition(FStateTreeExecutionContext& Context) const override;
};

/** 护盾已破条件的实例数据 */
USTRUCT()
struct CYBERRUIN_API FStateTreeIsShieldBrokenConditionInstanceData
{
	GENERATED_BODY()

	UPROPERTY(EditAnywhere, Category = "Context")
	TObjectPtr<AAIController> AIController = nullptr;
};

/**
 * 护盾已破判断（方案 §11.4 裁决者）：读 AIC 的 bShieldBroken（Gameplay 层破盾时写入）。
 * 用于裁决者守盾警戒 → 追杀的转换门槛（配 HasTarget）：盾破 + 看见目标即追；
 * 破盾时目标不在视野则留在守盾态保持破盾（不秒回岗重铸白送满盾），看见即追。
 */
USTRUCT(Meta = (DisplayName = "护盾已破 (Is Shield Broken)", Category = "AI|Arbiter"))
struct CYBERRUIN_API FStateTreeIsShieldBrokenCondition : public FStateTreeConditionBase
{
	GENERATED_BODY()

	using FInstanceDataType = FStateTreeIsShieldBrokenConditionInstanceData;

	virtual const UStruct* GetInstanceDataType() const override { return FInstanceDataType::StaticStruct(); }

	virtual bool TestCondition(FStateTreeExecutionContext& Context) const override;
};

/** 目标在攻击距离内条件的实例数据 */
USTRUCT()
struct CYBERRUIN_API FStateTreeTargetInRangeConditionInstanceData
{
	GENERATED_BODY()

	/** 由 AI Schema 自动绑定的上下文 */
	UPROPERTY(EditAnywhere, Category = "Context")
	TObjectPtr<AAIController> AIController = nullptr;

	/** 进入攻击的距离门槛(cm)：目标贴到此距离内即可出招 */
	UPROPERTY(EditAnywhere, Category = "Parameter")
	float Range = 200.f;
};

/**
 * 目标在攻击距离内判断（方案 §五 哨兵攻击 / §九 审计官攻击）：
 * CurrentTarget 非空且距本怪 ≤ Range 才通过。
 * 与 AttackReady 组成追击 → 攻击转换的双条件（够近 + 冷却转好才出招）。
 */
USTRUCT(Meta = (DisplayName = "目标在攻击距离内 (Target In Range)", Category = "AI|Combat"))
struct CYBERRUIN_API FStateTreeTargetInRangeCondition : public FStateTreeConditionBase
{
	GENERATED_BODY()

	using FInstanceDataType = FStateTreeTargetInRangeConditionInstanceData;

	virtual const UStruct* GetInstanceDataType() const override { return FInstanceDataType::StaticStruct(); }

	virtual bool TestCondition(FStateTreeExecutionContext& Context) const override;
};

/** 目标超出射程条件的实例数据 */
USTRUCT()
struct CYBERRUIN_API FStateTreeTargetBeyondRangeConditionInstanceData
{
	GENERATED_BODY()

	/** 由 AI Schema 自动绑定的上下文 */
	UPROPERTY(EditAnywhere, Category = "Context")
	TObjectPtr<AAIController> AIController = nullptr;

	/** 超出此距离才算"够不着"(cm)：裁决者守盾警戒 2400 = 开火射程，目标更远就转追杀逼近 */
	UPROPERTY(EditAnywhere, Category = "Parameter")
	float Range = 2400.f;
};

/**
 * 目标超出射程判断（12-22 裁决者"够不着就追"）：CurrentTarget 非空且距本怪 > Range 才通过。
 * 用于裁决者守盾警戒 → 追杀的逼近转换：目标可见但超出开火射程 = 站着够不着，转追杀拉近再打。
 * 与 TargetInRange（≤ Range）互补：一个管"够得着就打"，一个管"够不着就追"。
 */
USTRUCT(Meta = (DisplayName = "目标超出射程 (Target Beyond Range)", Category = "AI|Combat"))
struct CYBERRUIN_API FStateTreeTargetBeyondRangeCondition : public FStateTreeConditionBase
{
	GENERATED_BODY()

	using FInstanceDataType = FStateTreeTargetBeyondRangeConditionInstanceData;

	virtual const UStruct* GetInstanceDataType() const override { return FInstanceDataType::StaticStruct(); }

	virtual bool TestCondition(FStateTreeExecutionContext& Context) const override;
};

/** 随机放行条件的实例数据 */
USTRUCT()
struct CYBERRUIN_API FStateTreeRandomChanceConditionInstanceData
{
	GENERATED_BODY()

	/** 放行概率(0~1)：每次求值独立掷骰 */
	UPROPERTY(EditAnywhere, Category = "Parameter", Meta = (ClampMin = "0.0", ClampMax = "1.0"))
	float Chance = 1.f;
};

/**
 * 随机放行（故障体"行为更随机"）：每次求值独立掷骰，概率 Chance 通过。
 * 用于故障体看见目标后"瞥一眼理不理"——35% 不理会继续晃悠，敌我不分+时机不可预测。
 */
USTRUCT(Meta = (DisplayName = "随机放行 (Random Chance)", Category = "AI|Glitch"))
struct CYBERRUIN_API FStateTreeRandomChanceCondition : public FStateTreeConditionBase
{
	GENERATED_BODY()

	using FInstanceDataType = FStateTreeRandomChanceConditionInstanceData;

	virtual const UStruct* GetInstanceDataType() const override { return FInstanceDataType::StaticStruct(); }

	virtual bool TestCondition(FStateTreeExecutionContext& Context) const override;
};

/** 攻击冷却就绪条件的实例数据 */
USTRUCT()
struct CYBERRUIN_API FStateTreeAttackReadyConditionInstanceData
{
	GENERATED_BODY()

	/** 由 AI Schema 自动绑定的上下文 */
	UPROPERTY(EditAnywhere, Category = "Context")
	TObjectPtr<AAIController> AIController = nullptr;

	/** 冷却时长(s)：距上次出招超过此值才允许再次攻击 */
	UPROPERTY(EditAnywhere, Category = "Parameter")
	float Cooldown = 1.8f;
};

/**
 * 攻击冷却就绪判断：距 AIC 上次出招时刻（LastAttackTime，近战任务出招时写入）已超过 Cooldown 才通过。
 * 防止贴脸状态下攻击态和追击态每帧互弹（收招即出招）——冷却内留在追击态绕着目标走位。
 */
USTRUCT(Meta = (DisplayName = "攻击冷却就绪 (Attack Ready)", Category = "AI|Combat"))
struct CYBERRUIN_API FStateTreeAttackReadyCondition : public FStateTreeConditionBase
{
	GENERATED_BODY()

	using FInstanceDataType = FStateTreeAttackReadyConditionInstanceData;

	virtual const UStruct* GetInstanceDataType() const override { return FInstanceDataType::StaticStruct(); }

	virtual bool TestCondition(FStateTreeExecutionContext& Context) const override;
};
