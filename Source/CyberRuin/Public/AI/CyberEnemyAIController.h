#pragma once

#include "CoreMinimal.h"
#include "AIController.h"
#include "AI/StateTreeEnemyEvents.h"
#include "CyberEnemyAIController.generated.h"

class UAIPerceptionComponent;
class UAnimSequence;
class UAnimationAsset;
class UBlendSpace;
class UAnimSingleNodeInstance;
class UStateTree;
class UStateTreeAIComponent;

/**
 * 怪物 AIController C++ 基类（方案 §3.3）：
 * - 默认挂 UStateTreeAIComponent 并接入 AIC 的 Brain 槽：Possess 时引擎自动启动逻辑，
 *   StateTree 资产由派生 BP 在细节面板指定（EnemyStateTree）
 * - 默认挂 AIPerception + 视觉感知（C++ 配置，无需蓝图连线）：
 *   看见/丢失目标时自动向 StateTree 发送 Event.Enemy.Seen / Event.Enemy.Lost 事件
 * - 默认配好 RVO 群体避让（CrowdFollowing）：分离开启 + Medium 质量（方案 §3.3 参数）
 * - FreezeLogic / UnfreezeLogic = 过场动画冻结/恢复全场怪：Pause 保留状态不重置
 * - HomeLocation 记录出生点（leash 判断基准），CurrentTarget/bCanSeeTarget 供调试与 UI 读取
 * - 战斗底座：Health + TryReceiveHit(距离击中判定，玩家侧攻击时调) + Die(死亡动画冻末帧，留尸数秒后销毁)；
 *   LastAttackTime 是近战出招时刻，由近战任务写入、攻击冷却条件（AttackReady）读取
 *
 * 派生 BP 只需一步：指定 EnemyStateTree 资产。
 */
UCLASS()
class CYBERRUIN_API ACyberEnemyAIController : public AAIController
{
	GENERATED_BODY()

public:
	ACyberEnemyAIController();

	virtual void OnPossess(APawn* InPawn) override;
	virtual void Tick(float DeltaSeconds) override;

	/** 怪物行为 StateTree 资产：哨兵/掠食者/裁决者各指定自己的（ST_Sentinel / ST_Predator / ST_Arbiter） */
	UPROPERTY(EditAnywhere, Category = "AI")
	TObjectPtr<UStateTree> EnemyStateTree;

	/** 出生点（leash 判断基准，StateTree 的"离家过远"条件直接读） */
	UPROPERTY(BlueprintReadOnly, Category = "AI")
	FVector HomeLocation = FVector::ZeroVector;

	/** 感知当前目标（调试 / UI 可读） */
	UPROPERTY(BlueprintReadOnly, Category = "AI")
	TObjectPtr<AActor> CurrentTarget = nullptr;

	/** 当前是否看得见目标（调试 / UI 可读） */
	UPROPERTY(BlueprintReadOnly, Category = "AI")
	bool bCanSeeTarget = false;

	/** 裁决者护盾是否已破（盾血耗尽时写 true；守盾警戒→追杀转换门槛读它。一次性盾：破了永远保持破，无重铸） */
	UPROPERTY(BlueprintReadWrite, Category = "AI")
	bool bShieldBroken = false;

	/** 护盾血量上限（0 = 无盾；裁决者烘焙 300 = 玩家单发 20 × 15 发破盾）。盾在 = 伤害由盾吸收不进血量，破盾后走 Health */
	UPROPERTY(EditAnywhere, Category = "AI|战斗")
	float ShieldHealthMax = 0.f;

	/** 当前护盾血量（OnPossess 初始化满盾；一次性盾只减不回——12-22 用户定稿删除重铸） */
	UPROPERTY(BlueprintReadOnly, Category = "AI|战斗")
	float ShieldHealth = 0.f;

	/** 敌我不分（故障体专用）：感知把其他活怪也当目标——普通怪保持只认玩家（方案 §11 集成约束的故障体例外） */
	UPROPERTY(EditAnywhere, Category = "AI")
	bool bTargetOtherEnemies = false;

	/** 无视遮挡锁定（掠食者专用，12-22 用户定稿"只受感知位置影响，不受视觉遮挡影响"）：
	 * 目标丢失翻转时不清目标不发 EnemyLost——追击穿墙跟活体位置；放弃条件只剩 Tick 的距家超 RelentlessLeashDistance */
	UPROPERTY(EditAnywhere, Category = "AI")
	bool bRelentlessPursuit = false;

	/** relentless 追击距离(cm)：距家超此值放弃锁定（清目标+发 EnemyLost 回待机）；掠食者烘 20000（12-22 用户定稿） */
	UPROPERTY(EditAnywhere, Category = "AI|战斗")
	float RelentlessLeashDistance = 20000.f;

	/** 血量（资产按怪烘焙，玩家基准 100 血+100 盾：普通哨兵80/掠食者50，小BOSS裁决者150，终局大BOSS审计官350；正式 Gameplay 血量接入后迁移对接） */
	UPROPERTY(EditAnywhere, Category = "AI|战斗")
	float Health = 80.f;

	/** 是否已死亡（死亡后感知回调/步态驱动全停，StateTree 已 StopLogic） */
	UPROPERTY(BlueprintReadOnly, Category = "AI|战斗")
	bool bDead = false;

	/** 上次出招时刻（世界秒，负值 = 从未出招；近战任务写，AttackReady 冷却条件读） */
	UPROPERTY(BlueprintReadOnly, Category = "AI|战斗")
	float LastAttackTime = -1000.f;

	/** 测试用：玩家贴近 250cm 内自动每 1.5s 挨一刀（伤害见 DebugHitDamage；玩家侧攻击就绪后关） */
	UPROPERTY(EditAnywhere, Category = "AI|Debug")
	bool bDebugAutoTakeHit = false;

	/** 调试挨刀单次伤害（默认 25：哨兵 80 血 = 4 刀死，约 6 秒看完整受击→死亡链路） */
	UPROPERTY(EditAnywhere, Category = "AI|Debug")
	int32 DebugHitDamage = 25;

	/** 冻结行为（过场动画/教学暂停）：StateTree 暂停（保留状态）+ 停止移动 */
	UFUNCTION(BlueprintCallable, Category = "AI")
	void FreezeLogic();

	/** 恢复行为：从暂停处继续 */
	UFUNCTION(BlueprintCallable, Category = "AI")
	void UnfreezeLogic();

	/** 灰盒表现：主行动动画一次性播放（掠食者=背刺击 / 裁决者=开火），播完自动恢复跑动混合 */
	UFUNCTION(BlueprintCallable, Category = "表现")
	void PlayPrimaryAction();

	/** 灰盒表现：副行动动画一次性播放（12-16 故障体新模型攻2，乱拳任务双招随机），播完自动恢复跑动混合 */
	UFUNCTION(BlueprintCallable, Category = "表现")
	void PlaySecondaryAction();

	/** 灰盒表现：受击表现（裁决者护盾被破等），播完自动恢复跑动混合 */
	UFUNCTION(BlueprintCallable, Category = "表现")
	void PlayHitReact();

	/** 是否有一次性动作正在播放（裁决者开火节流用） */
	UFUNCTION(BlueprintPure, Category = "表现")
	bool IsActionPlaying() const { return ActionRemaining > 0.f; }

	/** 距离击中判定（玩家侧攻击时调）：攻击者距本怪 HitRange 内才算命中——扣血、播受击；血量归零转死亡。返回是否命中（派生类可改写：审计官力场期伤害转击退） */
	UFUNCTION(BlueprintCallable, Category = "AI|战斗")
	virtual bool TryReceiveHit(AActor* Attacker, float HitRange = 250.f, int32 Damage = 1);

	/**
	 * 攻击生效帧结算（蒙太奇 UCyberAttackHitAnimNotify 回调）：对当前目标按距离判定，
	 * 命中后调 BPI_Damageable.ApplyDamage 真实扣血（目标未实现接口则保持日志）。派生类可改写：审计官勾取臂命中 → 偷取钩子。
	 */
	virtual void HandleAttackHit(float HitRange, int32 Damage, bool bIsAOE, float AoeRadius, bool bIsGrab);

	/** 灰盒步态：单节点跑动混合空间（空 = 网格走 ABP 路线，本类不做动画驱动） */
	UPROPERTY(EditAnywhere, Category = "表现")
	TObjectPtr<UBlendSpace> LocomotionBlendSpace;

	/** 灰盒步态播放速率（裁决者 0.8 沉重 / 掠食者 0.9 鬼祟 / 默认 1.0） */
	UPROPERTY(EditAnywhere, Category = "表现")
	float LocomotionPlayRate = 1.f;

	/** 主行动动画（掠食者背刺 / 裁决者开火；审计官 ABP 模式下为蒙太奇），由 PlayPrimaryAction 播 */
	UPROPERTY(EditAnywhere, Category = "表现")
	TObjectPtr<UAnimationAsset> PrimaryActionAnim;

	/** 副行动动画（12-16 故障体攻2；空 = 无副招，PlaySecondaryAction 空播自动跳过），由 PlaySecondaryAction 播 */
	UPROPERTY(EditAnywhere, Category = "表现")
	TObjectPtr<UAnimationAsset> SecondaryActionAnim;

	/** 受击动画（破盾等；审计官 ABP 模式下为蒙太奇），由 PlayHitReact 播 */
	UPROPERTY(EditAnywhere, Category = "表现")
	TObjectPtr<UAnimationAsset> HitReactAnim;

	/** 死亡动画（血量归零时播，非循环播完引擎自动冻末帧；审计官 ABP 模式下为蒙太奇，播完停动画定格） */
	UPROPERTY(EditAnywhere, Category = "表现")
	TObjectPtr<UAnimationAsset> DeathAnim;

protected:
	UPROPERTY(VisibleAnywhere, Category = "AI")
	TObjectPtr<UStateTreeAIComponent> StateTreeComp;

protected:
	/** 死亡收尾：停行为/停移动/播死亡动画冻末帧，留尸 CorpseLifespanSeconds 秒后销毁（派生类可扩展：审计官死亡广播掉落/开 E8） */
	virtual void Die();

	/** 一次性播放动画/蒙太奇（单节点模式）：非循环播完 Tick 自动恢复跑动混合；上一发没播完则跳过（审计官攻击蒙太奇共用此通路） */
	void PlayOneShot(UAnimationAsset* Anim, float PlayRate = 1.f);

	/**
	 * 引擎伤害入口（玩家武器走 UGameplayStatics::ApplyDamage → OnTakeAnyDamage）：弹道已判定命中，
	 * 直接进扣血链路（派生类可改写：审计官力场期伤害转击退）。与 TryReceiveHit 的距离判定通路并存。
	 */
	UFUNCTION()
	virtual void HandlePawnDamaged(AActor* DamagedActor, float Damage, const UDamageType* DamageType, AController* InstigatedBy, AActor* DamageCauser);

private:
	/** 感知回调：写目标状态 + 向 StateTree 发事件（Seen 带目标载荷，Lost 清状态） */
	UFUNCTION()
	void HandleTargetPerceptionUpdated(AActor* Actor, FAIStimulus Stimulus);

	/** "看见敌人"事件载荷（成员存续，避免悬垂视图） */
	UPROPERTY()
	FStateTreeEnemySeenPayload SeenPayload;

	/** 一次性动作剩余时长（>0 = 动作播放中，Tick 里倒数归零后恢复跑动混合） */
	float ActionRemaining = 0.f;

	/** ABP 模式死亡蒙太奇播放中（Tick 归零时停动画定格末帧，防 ABP 回 Idle 状态机"诈尸"） */
	bool bDeathMontagePlaying = false;

	/** 扣血并处理后果（受击动画 / 死亡），供 TryReceiveHit 与调试通路共用 */
	void ApplyHit(int32 Damage);

	/** 尸体留存时长(s)：死亡动画播完后冻末帧躺这段时间再销毁（灰盒不做淡出） */
	static constexpr float CorpseLifespanSeconds = 5.f;

	/** 留尸倒计时（>0 = 尸体期；死亡动画播放期间为 0） */
	float CorpseRemaining = 0.f;

	/** 调试自动挨刀计时器（bDebugAutoTakeHit 用，离范围即重置满弦） */
	float DebugHitTimer = 1.5f;

	USkeletalMeshComponent* GetEnemyMesh() const;
	UAnimSingleNodeInstance* GetSingleNodeAnim() const;
};
