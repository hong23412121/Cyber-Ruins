#pragma once

#include "CoreMinimal.h"
#include "AI/CyberEnemyAIController.h"
#include "CyberAuditorAIController.generated.h"

class UAnimMontage;
class APawn;
class ACyberAuditorAIController;
class UMaterialInterface;
class UStaticMesh;
class UStaticMeshComponent;

/**
 * 审计官相位（设定：Dormant 潜伏 → Harass 力场骚扰 → Execute 狂暴清算）。
 * Core/Types 的 BP 枚举 E_AuditorPhase 同名对应——BP 侧系统（对局/撤离）用 BP 枚举，C++ 状态机用本枚举。
 * Dormant = 召唤前的潜伏，由刷怪侧负责（背包价值超阈值才生成），AIC 出生即 Harass。
 */
UENUM(BlueprintType)
enum class ECyberAuditorPhase : uint8
{
	Harass UMETA(DisplayName = "力场期（打不死，伤害转击退）"),
	PodReturn UMETA(DisplayName = "回舱期（满额/贿赂后回舱45s）"),
	Execute UMETA(DisplayName = "狂暴期（240s力场碎，可击杀）")
};

/** 审计官攻击类型（蒙太奇选型，方案 §九：拳击/反手=普通近战，范围攻击=AOE，勾取臂=偷最贵遗物） */
enum class EAuditorAttackType : uint8
{
	Punch,
	Backhand,
	AOE,
	Grab
};

/** 审计官死亡广播：撤离系统接（开 E8 清算之门）、掉落系统接（T4 审计核心 + 追缴遗物） */
DECLARE_DYNAMIC_MULTICAST_DELEGATE_OneParam(FOnAuditorKilled, ACyberAuditorAIController*, Auditor);

/**
 * 审计官 AIController（终局大 BOSS，方案 §九）：
 * - 力场期（Harass，0~240s）：TryReceiveHit 不扣血——伤害转累计击退值，满 KnockbackThreshold 回舱 PodReturnSeconds 秒
 * - 勾取臂：HandleAttackHit 的 bIsGrab 分支 → OnGrabSteal 蓝图事件（BP 实现里调目标 BPI_InventoryHolder
 *   移除最贵遗物）→ StoreStolenRelic 回填暂存；贿赂 AcceptBribe → 回舱脱身（狂暴期不吃贿赂）
 * - 240s（对局时间）力场碎：EnterExecutePhase（对局系统就绪后外部调；灰盒 bAutoPhaseTimer 自 Possess 起倒计时）
 *   → 正常生命（Health 资产烘焙 350）+ 狂暴（移速 × BerserkSpeedMultiplier）
 * - 死亡：掉落 T4 审计核心 + 暂存遗物 + OnAuditorKilled 广播（撤离/掉落系统 BP 绑定）
 * - 攻击蒙太奇：Punch/Backhand/AOE/Grab 四套（commandlet 烘焙，生效帧 UCyberAttackHitAnimNotify 结算）
 */
UCLASS()
class CYBERRUIN_API ACyberAuditorAIController : public ACyberEnemyAIController
{
	GENERATED_BODY()

public:
	ACyberAuditorAIController();

	virtual void OnPossess(APawn* InPawn) override;

	/** 力场期不扣血：伤害转击退值满值回舱；狂暴期走普通扣血（350 血 = 玩家 18 发） */
	virtual bool TryReceiveHit(AActor* Attacker, float HitRange, int32 Damage) override;

	/** 攻击生效帧结算：勾取臂命中 → 偷取钩子；其余走基类距离判定 */
	virtual void HandleAttackHit(float HitRange, int32 Damage, bool bIsAOE, float AoeRadius, bool bIsGrab) override;

	/** 引擎伤害入口：力场期伤害转击退值（与 TryReceiveHit 同规则）；狂暴期走普通扣血 */
	virtual void HandlePawnDamaged(AActor* DamagedActor, float Damage, const UDamageType* DamageType, AController* InstigatedBy, AActor* DamageCauser) override;

	/** 240s 力场碎（对局系统就绪后由其调用；灰盒 bAutoPhaseTimer 自动触发） */
	UFUNCTION(BlueprintCallable, Category = "AI|审计官")
	void EnterExecutePhase();

	/** 贿赂脱身：玩家丢遗物后由物资侧调用 → 回舱（狂暴期不吃贿赂） */
	UFUNCTION(BlueprintCallable, Category = "AI|审计官")
	void AcceptBribe();

	/** 勾取臂偷取回填：BP 侧 OnGrabSteal 里调背包接口移除最贵遗物后，把遗物标识回填暂存（死亡时掉落返还） */
	UFUNCTION(BlueprintCallable, Category = "AI|审计官")
	void StoreStolenRelic(FName RelicId);

	/** 暂存的被抢遗物（死亡时掉落返还） */
	UFUNCTION(BlueprintPure, Category = "AI|审计官")
	const TArray<FName>& GetStolenRelics() const { return StolenRelics; }

	/** 勾取臂命中钩子：BP 实现里调目标的 BPI_InventoryHolder 移除最贵遗物 → StoreStolenRelic 回填暂存 */
	UFUNCTION(BlueprintImplementableEvent, Category = "AI|审计官")
	void OnGrabSteal(APawn* Target);

	/** 死亡广播：撤离系统接（开 E8 清算之门）、掉落系统接（审计核心 + 追缴遗物） */
	UPROPERTY(BlueprintAssignable, Category = "AI|审计官")
	FOnAuditorKilled OnAuditorKilled;

	// ---------- 攻击蒙太奇（commandlet 烘焙；正式动画到位后换蒙太奇内容即可，代码不动） ----------
	UPROPERTY(EditAnywhere, Category = "AI|审计官")
	TObjectPtr<UAnimMontage> PunchMontage = nullptr;

	UPROPERTY(EditAnywhere, Category = "AI|审计官")
	TObjectPtr<UAnimMontage> BackhandMontage = nullptr;

	UPROPERTY(EditAnywhere, Category = "AI|审计官")
	TObjectPtr<UAnimMontage> AoeMontage = nullptr;

	UPROPERTY(EditAnywhere, Category = "AI|审计官")
	TObjectPtr<UAnimMontage> GrabMontage = nullptr;

	// ---------- AOE 红圈预警（12-13 用户定稿：参考光遇冥龙——出招亮圈，生效帧熄灭） ----------
	/** 预警圈材质（commandlet 烘焙接线：陈昊天 M_WarningRig） */
	UPROPERTY(EditAnywhere, Category = "AI|审计官")
	TObjectPtr<UMaterialInterface> AoeTelegraphMaterial = nullptr;

	/** 预警圈网格（commandlet 烘焙接线：引擎 BasicShapes/Cylinder 压扁成地面圆盘） */
	UPROPERTY(EditAnywhere, Category = "AI|审计官")
	TObjectPtr<UStaticMesh> AoeTelegraphMesh = nullptr;

	/** 预警圈半径(cm)：与烘焙进 AOE 蒙太奇生效帧通知的 AoeRadius 同源（commandlet 同一处设置） */
	UPROPERTY(EditAnywhere, Category = "AI|审计官")
	float AoeTelegraphRadius = 900.f;

	// ---------- 力场/回舱/狂暴参数（全部可调） ----------
	/** 击退值满值（力场期累计受伤达此值回舱）：玩家单发 20 → 5 发回舱 */
	UPROPERTY(EditAnywhere, Category = "AI|审计官")
	float KnockbackThreshold = 100.f;

	/** 回舱时长(s)：满值/贿赂后回舱这么久再来 */
	UPROPERTY(EditAnywhere, Category = "AI|审计官")
	float PodReturnSeconds = 45.f;

	/** 狂暴移速倍率（240s 力场碎后） */
	UPROPERTY(EditAnywhere, Category = "AI|审计官")
	float BerserkSpeedMultiplier = 1.5f;

	/** 灰盒自动相位计时（Possess 起 AutoPhaseDelay 秒后自动力场碎）；对局系统就绪后置 false 改外部调 EnterExecutePhase */
	UPROPERTY(EditAnywhere, Category = "AI|审计官")
	bool bAutoPhaseTimer = true;

	/** 自动力场碎延迟(s)：设定值 = 对局 240s */
	UPROPERTY(EditAnywhere, Category = "AI|审计官")
	float AutoPhaseDelay = 240.f;

	/** 当前相位（调试/UI 可读） */
	UPROPERTY(BlueprintReadOnly, Category = "AI|审计官")
	ECyberAuditorPhase Phase = ECyberAuditorPhase::Harass;

	/** 力场是否还在（false = 可击杀） */
	UPROPERTY(BlueprintReadOnly, Category = "AI|审计官")
	bool bForceFieldActive = true;

	/** 力场期累计击退值（调试可读） */
	UPROPERTY(BlueprintReadOnly, Category = "AI|审计官")
	float KnockbackAccum = 0.f;

	// ---------- 攻击选型冷却锚点（AuditorAttackTask 读；世界秒，负值 = 从未出招） ----------
	UPROPERTY(BlueprintReadOnly, Category = "AI|审计官")
	float LastPunchTime = -1000.f;

	UPROPERTY(BlueprintReadOnly, Category = "AI|审计官")
	float LastBackhandTime = -1000.f;

	UPROPERTY(BlueprintReadOnly, Category = "AI|审计官")
	float LastAoeTime = -1000.f;

	UPROPERTY(BlueprintReadOnly, Category = "AI|审计官")
	float LastGrabTime = -1000.f;

	/** 播放攻击蒙太奇（命中结算由蒙太奇生效帧通知回调；返回是否成功播出） */
	bool PlayAttackMontage(EAuditorAttackType Type);

protected:
	virtual void Die() override;

private:
	/** 回舱（相位瞬移回出生点 + 行为暂停 PodReturnSeconds 秒；贿赂/击退满值共用） */
	void EnterPodReturn(bool bByBribery);

	/** 回舱期满：按力场状态回对应相位并恢复行为 */
	void ExitPodReturn();

	FTimerHandle PodTimer;
	FTimerHandle PhaseTimer;

	/** 勾取臂暂存的被抢遗物标识（死亡时掉落返还；BP 侧回填） */
	TArray<FName> StolenRelics;

	/** AOE 红圈预警：出招亮（脚底地面圆盘，半径=判定圈），生效帧/回舱/死亡熄灭 */
	void ShowAoeTelegraph();
	void HideAoeTelegraph();

	/** 预警圆盘组件（懒建，随 Pawn 销毁） */
	UPROPERTY(Transient)
	TObjectPtr<UStaticMeshComponent> AoeTelegraphComp = nullptr;
};
