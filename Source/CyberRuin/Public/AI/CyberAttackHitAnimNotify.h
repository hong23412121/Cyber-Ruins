#pragma once

#include "CoreMinimal.h"
#include "Animation/AnimNotifies/AnimNotify.h"
#include "CyberAttackHitAnimNotify.generated.h"

class USkeletalMeshComponent;

/**
 * 攻击生效帧通知（审计官蒙太奇攻击结算，方案 §九）：
 * 挂在攻击蒙太奇的"打击点"时间上，播放到该帧时回调出招者的 AIC 做一次命中与伤害结算——
 * 结算时机直接来自动画资产（对比：哨兵近战走 StrikeDelay 定时近似打击点）。
 * 换正式动画时只改蒙太奇里的通知参数（时间/距离/伤害），代码不动。
 * 参数烘焙进蒙太奇里的通知实例（每个攻击一份），编辑器里可直接调。
 */
UCLASS()
class CYBERRUIN_API UCyberAttackHitAnimNotify : public UAnimNotify
{
	GENERATED_BODY()

public:
	/** 命中判定距离(cm)：出招者与目标 2D 距离不超出此值才算命中 */
	UPROPERTY(EditAnywhere, Category = "Attack")
	float HitRange = 220.f;

	/** 单次命中伤害（对玩家）：玩家基准 100 血 + 100 盾——审计官近战 20/刀 */
	UPROPERTY(EditAnywhere, Category = "Attack")
	int32 Damage = 20;

	/** 是否范围攻击（AOE）：按 AoeRadius 判定，范围内皆命中 */
	UPROPERTY(EditAnywhere, Category = "Attack")
	bool bIsAOE = false;

	/** AOE 命中半径(cm)：仅 bIsAOE 时生效 */
	UPROPERTY(EditAnywhere, Category = "Attack")
	float AoeRadius = 320.f;

	/** 是否勾取臂：命中时触发偷取最贵遗物（AIC 的 OnGrabSteal 蓝图事件，BP 侧接背包接口） */
	UPROPERTY(EditAnywhere, Category = "Attack")
	bool bIsGrab = false;

	virtual void Notify(USkeletalMeshComponent* MeshComp, UAnimSequenceBase* Animation, const FAnimNotifyEventReference& EventReference) override;
};
