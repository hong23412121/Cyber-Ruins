#pragma once

#include "CoreMinimal.h"
#include "Commandlets/Commandlet.h"
#include "CyberRuinBuildAssetsCommandlet.generated.h"

/**
 * 怪物 AI 资产程序化构建命令（方案 §11 落地）：
 *   UnrealEditor-Cmd.exe CyberRuin.uproject -run=CyberRuinBuildAssets -unattended -nullrhi
 * 产出（全部在 /Game/XuTang/，重复执行幂等覆盖）：
 *   1. ST_Sentinel + BP_AIC_Sentinel + BP_Enemy_Sentinel —— 哨兵（巡逻/追击/攻击/解卡，方案 §11.2）
 *   2. ST_Predator + BP_AIC_Predator + BP_Enemy_Predator —— 掠食者（索敌漫游/绕后/背刺/被发现，§11.3）
 *   3. ST_Arbiter + BP_AIC_Arbiter + BP_Enemy_Arbiter —— 裁决者（守盾警戒/追杀/解卡，§11.4，调试自动破盾；开火带距离命中判定）
 *   4. ST_Auditor + BP_AIC_Auditor + BP_Enemy_Auditor —— 审计官（§九：索敌待机/追击/攻击选型/解卡 + 力场/回舱/240s狂暴/勾取臂 AIC）
 *   5. AM_Auditor_Punch / Backhand / AOE / Grab —— 审计官攻击蒙太奇 ×4（生效帧 UCyberAttackHitAnimNotify 结算，参数烘焙进通知实例）
 *   6. BP_Drone + BP_SwarmHive —— 蜂群（DroneClass 赋值 + 无人机可见网格体，§七）
 *   7. BS_Sentinel_Patrol / BS_Predator_Prowl / BS_Arbiter_Plod / BS_Auditor_Stride —— 程序生成"纯走"混合空间（§十四 步态差异化），
 *      四怪怪壳统一切单节点模式由 AIC Tick 驱动（ABP_Unarmed 对 AI Pawn 不产步行姿态，实机发现后弃用，正式 AnimBP 到位后由模型侧接管）
 *   8. ST_Glitch + BP_AIC_Glitch + BP_Enemy_Glitch —— 故障体（C 区最深处：随机漫游/追击/乱拳/解卡，敌我不分
 *      bTargetOtherEnemies——可攻击玩家也可攻击其他怪，怪对怪伤害走 TryReceiveHit 真实结算）+ BS_Glitch_Stagger
 */
/**
 * 单怪灰盒表现包（步态差异化）：跑动混合空间 + 播放速率 + 主行动/受击/死亡动画。
 * LocomotionBlendSpace 为空 = 走 ABP 路线，非空 = 怪壳切单节点模式。
 * 动画类型放宽为 UAnimationAsset：四怪灰盒是 AnimSequence，审计官 ABP 模式是蒙太奇。
 */
struct FMonsterVisuals
{
	TObjectPtr<class UBlendSpace> LocomotionBlendSpace;
	float LocomotionPlayRate = 1.f;
	TObjectPtr<class UAnimationAsset> PrimaryActionAnim;
	/** 副行动动画（12-16 故障体新模型攻2）：空 = 无副招 */
	TObjectPtr<class UAnimationAsset> SecondaryActionAnim;
	TObjectPtr<class UAnimationAsset> HitReactAnim;
	TObjectPtr<class UAnimationAsset> DeathAnim;
};

/** 审计官攻击蒙太奇四件套（BuildEnemyAIC 烘焙进 AIC CDO） */
struct FAuditorMontageSet
{
	class UAnimMontage* Punch = nullptr;
	class UAnimMontage* Backhand = nullptr;
	class UAnimMontage* Aoe = nullptr;
	class UAnimMontage* Grab = nullptr;
};

UCLASS()
class UCyberRuinBuildAssetsCommandlet : public UCommandlet
{
	GENERATED_BODY()

public:
	UCyberRuinBuildAssetsCommandlet();

	virtual int32 Main(const FString& Params) override;

private:
	/** 依赖探查（-run=CyberRuinBuildAssets -ProbeDeps）：反射打印 main 侧接口签名/枚举值/基类属性，只读不写 */
	static int32 ProbeDependencies();

private:
	/** 建 ST_Sentinel 资产（巡逻/追击/解卡，自包含任务零绑定），返回资产指针 */
	class UStateTree* BuildSentinelStateTree();

	/** 建 ST_Predator 资产（索敌漫游/绕后接近/背刺判定/被发现游走/解卡，§11.3） */
	class UStateTree* BuildPredatorStateTree();

	/** 建 ST_Arbiter 资产（守盾警戒/追杀/解卡，§11.4：盾不破不追、追杀离家 30m 折返） */
	class UStateTree* BuildArbiterStateTree();

	/** 建 ST_Auditor 资产（索敌待机/追击/攻击选型/解卡——审计官完整行为，攻击由 AuditorAttackTask 按距离+冷却选蒙太奇） */
	class UStateTree* BuildAuditorStateTree();

	/** 建 ST_Glitch 资产（随机漫游/追击/乱拳/解卡——故障体：敌我不分+行为随机，漫游 leash 20m 守最深处） */
	class UStateTree* BuildGlitchStateTree();

	/**
	 * 建审计官攻击蒙太奇：整段动画铺进 DefaultSlot 单节区，在 NotifyTime（攻击生效帧）挂
	 * UCyberAttackHitAnimNotify（命中结算参数烘焙进通知实例，编辑器可调）。幂等重建。
	 * Skeleton 缺省 = Manny；审计官正式动画（Hong 骨架）传对应骨架。
	 */
	class UAnimMontage* BuildAttackMontage(const FString& AssetName, class UAnimSequence* Anim, float NotifyTime, float HitRange, int32 Damage, bool bIsAOE, float AoeRadius, bool bIsGrab, class USkeleton* Skeleton = nullptr);

	/** 建纯表现蒙太奇（无攻击通知：审计官受击/眩晕/死亡等，ABP 模式下 AnimInstance Montage_Play 播放） */
	class UAnimMontage* BuildSimpleMontage(const FString& AssetName, class UAnimSequence* Anim, class USkeleton* Skeleton);

	/**
	 * 建怪物 AIC 蓝图（ACyberEnemyAIController 子类，指定 StateTree 资产 + 战斗底座 + 灰盒表现包）。
	 * Health 烘焙 AIC 血量（玩家百血百盾基准：普通哨兵80/掠食者50，小BOSS裁决者150，终局大BOSS审计官350）；
	 * ShieldHealth 烘焙护盾血量上限（0=无盾；裁决者 300 = 玩家单发 20 × 15 发破盾转追杀）；bDebugAutoTakeHit = 玩家贴近自动挨刀测试旗（DebugHitDamage 默认 25）。
	 * Visuals.LocomotionBlendSpace 非空时 AIC Tick 按速度驱动单节点混合；为空则不驱动（哨兵走 ABP）。
	 * ParentAICClass 缺省 = ACyberEnemyAIController；审计官传 ACyberAuditorAIController（力场/回舱/勾取臂/240s 狂暴），
	 * Montages 同时烘焙进其 CDO（注意：换父类须先删旧 BP_AIC 资产再跑，GetOrCreateBlueprint 不改已有 BP 的父类）。
	 * bTargetOtherEnemies = 敌我不分（故障体 true：感知把其他活怪也当目标）。
	 */
	class UBlueprint* BuildEnemyAIC(const FString& AssetName, class UStateTree* InStateTree, float ShieldHealth, float Health, bool bDebugAutoTakeHit, const FMonsterVisuals& Visuals, class UClass* ParentAICClass = nullptr, const FAuditorMontageSet& Montages = FAuditorMontageSet(), bool bTargetOtherEnemies = false);

	/**
	 * 建怪壳蓝图（BP_BaseEnemy 子类 + AntiStuck 组件 + 可选 PatrolRoute + 指定 AIC）。
	 * MaxWalkSpeed > 0 时覆盖移速（掠食者 420）。
	 * LocomotionBlendSpace 非空时网格体切单节点模式跑该混合空间（步态差异化），为空保持 ABP_Unarmed。
	 * Mesh 缺省 = SKM_Manny_Simple（灰盒）；陈昊天正式模型 / 洪韵然审计官传对应 SkeletalMesh。
	 * AnimClass 非空时网格体挂正式 AnimBP（审计官 ABP_Auditor；此时 LocomotionBlendSpace 应为空走 ABP 模式）。
	 * MeshTransformSourceBP 非空时从该 BP 读队友调好的 Mesh 相对变换（对齐胶囊体），空则回退模板角色变换。
	 */
	class UBlueprint* BuildEnemyPawn(class UBlueprint* InAICBlueprint, const FString& AssetName, float MaxWalkSpeed, bool bAddPatrolRoute, const FString& LabelText = FString(), const FColor& LabelColor = FColor::White, float MeshScale = 1.f, class UBlendSpace* LocomotionBlendSpace = nullptr, class USkeletalMesh* Mesh = nullptr, class UClass* AnimClass = nullptr, const FString& MeshTransformSourceBP = FString(), bool bHovering = false, float CapsuleRadius = 0.f, float CapsuleHalfHeight = 0.f);

	/**
	 * 程序生成"纯走"1D 混合空间：MF_Unarmed_Walk_Fwd 拉伸铺满 [0, MaxSpeed]（越界速度被钳制），
	 * 零速回落 MM_Idle。全程不出现跑步——小怪整体步行（方案 §十四）。
	 */
	class UBlendSpace1D* BuildWalkOnlyBlendSpace(const FString& AssetName, float MaxSpeed);

	/** 单动画 1D 混合空间（陈昊天骨架：无 idle 动画，零速与全速都铺同一段 walk，静止时原地踏步观感灰盒可接受） */
	class UBlendSpace1D* BuildSingleAnimBlendSpace(const FString& AssetName, class UAnimSequence* Anim, float MaxSpeed);

	/** 载入动画并校验与指定骨架一致（缺省 Manny；不一致/找不到/叠加动画返回空，AIC 拿到空即不播该动作） */
	class UAnimSequence* LoadAnimForSkeleton(const FString& AssetPath, class USkeleton* Skeleton = nullptr);

	/** 载入小白人动画并校验与 SKM_Manny_Simple 同骨骼（不匹配/找不到返回空，AIC 拿到空即不播该动作） */
	class UAnimSequence* LoadMannequinAnim(const FString& AssetPath);

	/** 建 BP_Drone：ASwarmDrone 子类，CDO 烘焙引擎立方体网格体（无人机可见） */
	class UBlueprint* BuildSwarmDroneBlueprint();

	/** 建 BP_SwarmHive：ASwarmHive 子类，DroneClass 赋 BP_Drone（C++ 缺省为空，必须显式指定） */
	class UBlueprint* BuildSwarmHiveBlueprint(class UBlueprint* InDroneBlueprint);
};
