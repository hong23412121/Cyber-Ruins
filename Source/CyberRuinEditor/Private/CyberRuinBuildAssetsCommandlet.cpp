#include "CyberRuinBuildAssetsCommandlet.h"

#include "AI/AntiStuckComponent.h"
#include "AI/CyberAttackHitAnimNotify.h"
#include "AI/CyberAuditorAIController.h"
#include "AI/CyberEnemyAIController.h"
#include "AI/PatrolRouteComponent.h"
#include "AI/StateTreeArbiterTasks.h"
#include "AI/StateTreeAuditorTasks.h"
#include "AI/StateTreeEnemyConditions.h"
#include "AI/StateTreeEnemyEvents.h"
#include "AI/StateTreeGlitchTasks.h"
#include "AI/StateTreePredatorTasks.h"
#include "AI/StateTreeSentinelTasks.h"
#include "AI/SwarmDrone.h"
#include "AI/SwarmHive.h"
#include "AI/CyberRandomEnemyDirector.h"
#include "BSPOps.h"
#include "Builders/CubeBuilder.h"
#include "Components/BrushComponent.h"
#include "Engine/Brush.h"
#include "Model.h"
#include "NavMesh/NavMeshBoundsVolume.h"
#include "NavMesh/RecastNavMesh.h"
#include "Player/CyberTestPlayerController.h"
#include "Animation/AnimMontage.h"
#include "Animation/AnimSequence.h"
#include "Animation/AnimTypes.h"
#include "Animation/BlendSpace1D.h"
#include "Animation/Skeleton.h"
#include "Components/SkeletalMeshComponent.h"
#include "Components/StateTreeAIComponent.h"
#include "Components/StateTreeAIComponentSchema.h"
#include "Components/StaticMeshComponent.h"
#include "Components/TextRenderComponent.h"
#include "Engine/Blueprint.h"
#include "Engine/BlueprintGeneratedClass.h"
#include "Engine/SCS_Node.h"
#include "Engine/SimpleConstructionScript.h"
#include "Engine/SkeletalMesh.h"
#include "Engine/StaticMesh.h"
#include "Engine/StaticMeshActor.h"
#include "Engine/World.h"
#include "Editor.h"
#include "EngineUtils.h"
#include "FileHelpers.h"
#include "NavigationSystem.h"
#include "GameFramework/GameModeBase.h"
#include "GameFramework/WorldSettings.h"
#include "Materials/MaterialInterface.h"
#include "Components/CapsuleComponent.h"
#include "GameFramework/Character.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "GameFramework/Pawn.h"
#include "Kismet2/KismetEditorUtilities.h"
#include "StateTree.h"
#include "StateTreeCompiler.h"
#include "StateTreeCompilerLog.h"
#include "StateTreeEditorData.h"
#include "StateTreeEditorNode.h"
#include "StateTreeReference.h"
#include "StateTreeState.h"
#include "UObject/Package.h"
#include "UObject/UnrealType.h"
#include "UObject/SavePackage.h"

namespace
{
	/** 资产已存在时，启动期资产注册表扫描可能让包处于"部分加载"状态——读写前先补全加载 */
	void EnsurePackageFullyLoaded(UPackage* Package)
	{
		FlushAsyncLoading();
		if (Package && !Package->IsFullyLoaded())
		{
			Package->FullyLoad();
		}
	}

	/** 从队友的视觉壳 BP（Chen 的 BP_Sentry 等）读 Mesh 相对变换——队友已调好的正确对齐值（Z 下沉 + 朝向） */
	bool GetMeshTransformFromBP(const FString& BlueprintPath, FVector& OutLocation, FRotator& OutRotation)
	{
		UBlueprint* SourceBP = LoadObject<UBlueprint>(nullptr, *BlueprintPath);
		const ACharacter* SourceCDO = SourceBP && SourceBP->GeneratedClass
			? Cast<ACharacter>(SourceBP->GeneratedClass->GetDefaultObject()) : nullptr;
		const USkeletalMeshComponent* SourceMesh = SourceCDO ? SourceCDO->GetMesh() : nullptr;
		if (!SourceMesh)
		{
			return false;
		}
		OutLocation = SourceMesh->GetRelativeLocation();
		OutRotation = SourceMesh->GetRelativeRotation();
		return true;
	}

	/** 给 BP 烘焙一个头顶彩色名牌（SCS 节点 NameTag，幂等：已存在则只更新模板属性）。
	 *  测试关四种地面怪共用 Manny 皮，靠名牌颜色 + 字样 + 体型区分谁是谁。 */
	void AddOrUpdateNameTag(UBlueprint* BP, const FString& LabelText, const FColor& LabelColor, float RelativeZ)
	{
		if (!BP || !BP->SimpleConstructionScript || LabelText.IsEmpty())
		{
			return;
		}
		USimpleConstructionScript* SCS = BP->SimpleConstructionScript;
		USCS_Node* LabelNode = SCS->FindSCSNode(TEXT("NameTag"));
		if (!LabelNode)
		{
			LabelNode = SCS->CreateNode(UTextRenderComponent::StaticClass(), TEXT("NameTag"));
			if (LabelNode)
			{
				SCS->AddNode(LabelNode);
			}
		}
		UTextRenderComponent* LabelTemplate = LabelNode ? Cast<UTextRenderComponent>(LabelNode->ComponentTemplate) : nullptr;
		if (LabelTemplate)
		{
			LabelTemplate->SetText(FText::FromString(LabelText));
			LabelTemplate->SetTextRenderColor(LabelColor);
			LabelTemplate->SetWorldSize(30.f);
			LabelTemplate->SetHorizontalAlignment(EHTA_Center);
			LabelTemplate->SetVerticalAlignment(EVRTA_TextCenter);
			LabelTemplate->SetRelativeLocation(FVector(0.f, 0.f, RelativeZ));
		}
	}

	/** 在指定资产路径创建（或复用）包里的主对象 */
	template<typename T>
	T* GetOrCreateAsset(const FString& AssetPath, const FName AssetName)
	{
		UPackage* Package = CreatePackage(*AssetPath);
		EnsurePackageFullyLoaded(Package);
		if (T* Existing = FindObject<T>(Package, *AssetName.ToString()))
		{
			return Existing;
		}
		return NewObject<T>(Package, AssetName, RF_Public | RF_Standalone | RF_Transactional);
	}

	/** 保存资产到磁盘 */
	bool SaveAsset(UObject* Asset)
	{
		UPackage* Package = CastChecked<UPackage>(Asset->GetOuter());
		EnsurePackageFullyLoaded(Package);
		Package->MarkPackageDirty();

		const FString FileName = FPackageName::LongPackageNameToFilename(Package->GetName(), FPackageName::GetAssetPackageExtension());
		if (FileName.IsEmpty())
		{
			return false;
		}

		FSavePackageArgs SaveArgs;
		SaveArgs.TopLevelFlags = RF_Public | RF_Standalone | RF_Transactional;
		return UPackage::SavePackage(Package, Asset, *FileName, SaveArgs);
	}

	/** 建蓝图（已存在则直接复用） */
	UBlueprint* GetOrCreateBlueprint(UClass* ParentClass, const FString& AssetPath, const FName AssetName)
	{
		UPackage* Package = CreatePackage(*AssetPath);
		EnsurePackageFullyLoaded(Package);
		if (UBlueprint* Existing = FindObject<UBlueprint>(Package, *AssetName.ToString()))
		{
			return Existing;
		}

		return FKismetEditorUtilities::CreateBlueprint(
			ParentClass, Package, AssetName, BPTYPE_Normal, UBlueprint::StaticClass(), UBlueprintGeneratedClass::StaticClass());
	}

	/** 建一棵新 StateTree（换新 EditorData = 幂等重建）并挂 AI Schema */
	UStateTree* CreateStateTree(const FString& AssetPath, const FName AssetName)
	{
		UStateTree* StateTree = GetOrCreateAsset<UStateTree>(AssetPath, AssetName);

		// 每次重建：整体换新 EditorData（状态/绑定都以它为 Outer，换掉即全部重置，天然幂等）
		UStateTreeEditorData* EditorData = NewObject<UStateTreeEditorData>(StateTree);
		StateTree->EditorData = EditorData;

		// AI Schema：保证任务能访问 AIController（Context 自动绑定）
		EditorData->Schema = NewObject<UStateTreeAIComponentSchema>(EditorData);
		return StateTree;
	}

	/** 编译 StateTree（EditorData → 运行时数据），失败返回 nullptr */
	UStateTree* CompileStateTree(UStateTree* StateTree, const TCHAR* TreeName)
	{
		UStateTreeEditorData* EditorData = Cast<UStateTreeEditorData>(StateTree->EditorData.Get());
		EditorData->ReparentStates();
		EditorData->UpdateBindings();
		FStateTreeCompilerLog CompileLog;
		FStateTreeCompiler Compiler(CompileLog);
		const bool bCompiled = Compiler.Compile(StateTree);
		UE_LOG(LogTemp, Display, TEXT("[CyberRuinBuildAssets] %s 编译 %s"), TreeName, bCompiled ? TEXT("成功") : TEXT("失败"));
		if (!bCompiled)
		{
			CompileLog.DumpToLog(LogTemp);
			return nullptr;
		}
		return StateTree;
	}

	/** 审计官 AOE 判定半径(cm)：蒙太奇生效帧通知与红圈预警 CDO 属性同源（12-13 定稿 1500；12-22 boss 化 ×1.5 → 2250） */
	static constexpr float GAuditorAoeRadiusCm = 2250.f;

	/** 卡死 → 解卡：各树共用的最高优先解卡转换（Unstick 状态自身也带，挪窝失败原地重试） */
	void AddStuckTransitions(UStateTreeState& State, UStateTreeState& Unstick)
	{
		FStateTreeTransition& StuckTransition = State.AddTransition(EStateTreeTransitionTrigger::OnTick, EStateTreeTransitionType::GotoState, &Unstick);
		StuckTransition.Priority = EStateTreeTransitionPriority::High;
		StuckTransition.AddConditionWithOuter<FStateTreeIsStuckCondition>(&State);
	}
}

UCyberRuinBuildAssetsCommandlet::UCyberRuinBuildAssetsCommandlet()
{
	IsClient = false;
	LogToConsole = true;
}

UStateTree* UCyberRuinBuildAssetsCommandlet::BuildSentinelStateTree()
{
	UStateTree* StateTree = CreateStateTree(TEXT("/Game/XuTang/ST_Sentinel"), TEXT("ST_Sentinel"));
	UStateTreeEditorData* EditorData = Cast<UStateTreeEditorData>(StateTree->EditorData.Get());

	// ---------- 状态机结构（方案 §11.2 哨兵表，自包含任务、零属性绑定） ----------
	UStateTreeState& Root = EditorData->AddRootState();

	// 状态 1：巡逻（任务内自循环：到达/走不通自动取下一点，永不主动完成）
	// 12-13 用户定稿：巡逻慢速 400（像漫无目的），追击保持 1200
	UStateTreeState& Patrol = Root.AddChildState(TEXT("巡逻"));
	auto& PatrolNode = Patrol.AddTask<FStateTreePatrolMoveTask>();
	PatrolNode.GetInstanceData().PatrolSpeed = 400.f;

	// 状态 2：追击（直接读 AIC 的 CurrentTarget，目标变化自动重新寻路）
	// 停止半径 1000→2000：12-12 哨兵激光远程化，停在射程内开火（近战贴脸逻辑废弃）
	UStateTreeState& Chase = Root.AddChildState(TEXT("追击"));
	Chase.AddTask<FStateTreeChaseTargetTask>().GetInstanceData().AcceptanceRadius = 2000.f;

	// 状态 3：解卡（挪窝）
	UStateTreeState& Unstick = Root.AddChildState(TEXT("解卡"));
	Unstick.AddTask<FStateTreeWarpUnstuckTask>().GetInstanceData().SearchRadius = 200.f;

	// 状态 4：近战挥击（贴身出招：距离命中判定 + 攻击动画，播完回追击；冷却内不进）
	// 12-12 哨兵激光远程化：RangedAttack 动画 + 红色激光线
	// 12-13 命中 2000→2400：必须 ≥ 触发(2200)，否则停在触发边上出招也判不中 = 白挥
	UStateTreeState& Attack = Root.AddChildState(TEXT("攻击"));
	auto& AttackNode = Attack.AddTask<FStateTreeMeleeAttackTask>();
	AttackNode.GetInstanceData().Damage = 12;  // 哨兵 12/刀（玩家百血百盾基准）
	AttackNode.GetInstanceData().HitRange = 2400.f;
	AttackNode.GetInstanceData().bShowTracer = true;

	// ---------- 转换（卡死最高优先，每状态一条） ----------
	AddStuckTransitions(Patrol, Unstick);
	AddStuckTransitions(Chase, Unstick);
	AddStuckTransitions(Attack, Unstick);
	AddStuckTransitions(Unstick, Unstick);

	// 巡逻 → 追击：看见敌人事件（感知 → AIC 发送）
	Patrol.AddTransition(EStateTreeTransitionTrigger::OnEvent, FCyberRuinNativeTags::Get().EnemySeen, EStateTreeTransitionType::GotoState, &Chase);

	// 追击 → 巡逻：丢失目标 / 目标为空兜底（不限距离追击：不做离家折返，追到真看不见为止）
	Chase.AddTransition(EStateTreeTransitionTrigger::OnEvent, FCyberRuinNativeTags::Get().EnemyLost, EStateTreeTransitionType::GotoState, &Patrol);
	Chase.AddTransition(EStateTreeTransitionTrigger::OnStateCompleted, EStateTreeTransitionType::GotoState, &Patrol);

	// 追击 → 攻击：目标进攻击距离且冷却就绪（双条件，中优先——冷却内留在追击绕位走）
	// 12-13 触发 1800→2200：必须 ≥ 追停(2000)，否则停在 2000 外够不着触发 = "停下不打要玩家送脸"
	FStateTreeTransition& Strike = Chase.AddTransition(EStateTreeTransitionTrigger::OnTick, EStateTreeTransitionType::GotoState, &Attack);
	Strike.Priority = EStateTreeTransitionPriority::Medium;
	Strike.AddConditionWithOuter<FStateTreeTargetInRangeCondition>(&Chase).GetInstanceData().Range = 2200.f;
	Strike.AddConditionWithOuter<FStateTreeAttackReadyCondition>(&Chase).GetInstanceData().Cooldown = 1.8f;

	// 攻击 → 追击：收招（动作播完/出招失败兜底）继续追
	Attack.AddTransition(EStateTreeTransitionTrigger::OnStateCompleted, EStateTreeTransitionType::GotoState, &Chase);
	// 攻击 → 巡逻：目标丢失（与追击同款语义）
	Attack.AddTransition(EStateTreeTransitionTrigger::OnEvent, FCyberRuinNativeTags::Get().EnemyLost, EStateTreeTransitionType::GotoState, &Patrol);

	// 解卡 → 回巡逻
	Unstick.AddTransition(EStateTreeTransitionTrigger::OnStateCompleted, EStateTreeTransitionType::GotoState, &Patrol);

	return CompileStateTree(StateTree, TEXT("ST_Sentinel"));
}

UStateTree* UCyberRuinBuildAssetsCommandlet::BuildPredatorStateTree()
{
	UStateTree* StateTree = CreateStateTree(TEXT("/Game/XuTang/ST_Predator"), TEXT("ST_Predator"));
	UStateTreeEditorData* EditorData = Cast<UStateTreeEditorData>(StateTree->EditorData.Get());

	// ---------- 状态机结构（12-13 用户定稿重做：废弃 §11.3 绕后刺客流程） ----------
	UStateTreeState& Root = EditorData->AddRootState();

	// 状态 1：索敌漫游（绕出生点环带永续游走，等感知看见玩家）
	UStateTreeState& Roam = Root.AddChildState(TEXT("索敌漫游"));
	Roam.AddTask<FStateTreePredatorRoamTask>();

	// 状态 2：追击（12-13 用户定稿：识别到人直接追，不再绕后取点+冲刺）。
	// 停止半径 300 < 背刺触发 400（追停 ≤ 触发 不变式）：追进触发圈内必出刺。
	// 追击期冲刺提速 3000（12-13 用户定稿：基础 840 追不上玩家 2400，纯走"好呆"）
	UStateTreeState& Chase = Root.AddChildState(TEXT("追击"));
	auto& ChaseNode = Chase.AddTask<FStateTreeChaseTargetTask>();
	ChaseNode.GetInstanceData().AcceptanceRadius = 300.f;
	ChaseNode.GetInstanceData().ChaseSpeed = 3000.f;

	// 状态 3：贴身背刺（进圈即刺：背后 110° 扇形全额 35，正面/侧面半伤 17——保留刺客味，去掉绕圈耗时）
	UStateTreeState& Backstab = Root.AddChildState(TEXT("贴身背刺"));
	Backstab.AddTask<FStateTreePredatorBackstabTask>().GetInstanceData().Damage = 35;  // 刺客大伤害，3 次破盾（玩家百血百盾基准）

	// 状态 4：被发现撤离（12-13 用户要求加回：面朝它就掉头跑，刺客只在你不看时动手；
	// 12-13 实测修订：锁定圈已移除——0~1200cm 全距离面朝即撤）
	UStateTreeState& Spotted = Root.AddChildState(TEXT("被发现撤离"));
	Spotted.AddTask<FStateTreePredatorSpottedTask>();

	// 状态 5：解卡（挪窝，小半径防大位移穿帮）
	UStateTreeState& Unstick = Root.AddChildState(TEXT("解卡"));
	Unstick.AddTask<FStateTreeWarpUnstuckTask>().GetInstanceData().SearchRadius = 100.f;

	// 状态 6：原地待机（12-12 用户定稿：丢失目标后原地扫描，不再绕出生点漫游"回原点"）
	UStateTreeState& Idle = Root.AddChildState(TEXT("原地待机"));
	Idle.AddTask<FStateTreeIdleTask>();

	// ---------- 转换 ----------
	AddStuckTransitions(Roam, Unstick);
	AddStuckTransitions(Chase, Unstick);
	AddStuckTransitions(Backstab, Unstick);
	AddStuckTransitions(Spotted, Unstick);
	AddStuckTransitions(Unstick, Unstick);
	AddStuckTransitions(Idle, Unstick);

	// 丢失目标 → 原地待机（各战斗状态显式 EnemyLost，不再兜回出生点漫游）
	Chase.AddTransition(EStateTreeTransitionTrigger::OnEvent, FCyberRuinNativeTags::Get().EnemyLost, EStateTreeTransitionType::GotoState, &Idle);
	Backstab.AddTransition(EStateTreeTransitionTrigger::OnEvent, FCyberRuinNativeTags::Get().EnemyLost, EStateTreeTransitionType::GotoState, &Idle);
	Spotted.AddTransition(EStateTreeTransitionTrigger::OnEvent, FCyberRuinNativeTags::Get().EnemyLost, EStateTreeTransitionType::GotoState, &Idle);

	// 原地待机 → 追击：再看见目标
	Idle.AddTransition(EStateTreeTransitionTrigger::OnEvent, FCyberRuinNativeTags::Get().EnemySeen, EStateTreeTransitionType::GotoState, &Chase);

	// 索敌漫游 → 追击：看见敌人事件；或目标仍在视野（延迟 1.5s 再追，留走位节奏防高频贴脸循环）
	Roam.AddTransition(EStateTreeTransitionTrigger::OnEvent, FCyberRuinNativeTags::Get().EnemySeen, EStateTreeTransitionType::GotoState, &Chase);
	FStateTreeTransition& Reacquire = Roam.AddTransition(EStateTreeTransitionTrigger::OnTick, EStateTreeTransitionType::GotoState, &Chase);
	Reacquire.AddConditionWithOuter<FStateTreeHasTargetCondition>(&Roam);
	Reacquire.bDelayTransition = true;
	Reacquire.DelayDuration = 1.5f;

	// 追击 → 被发现撤离（12-13 加回）：玩家面朝掠食者（视线锥内）→ 掉头跑 3s 再找时机。
	// 12-13 用户实测定稿：MinDistance 800→0——原"贴身锁定圈"导致第一刺命中后玩家回头
	// 仍连吃第二刺（锁定圈内不判察觉，与"盯着它=安全"矛盾）；现在 0~1200 全距离面朝即撤，
	// 只有玩家不看它的瞬间才能被刺到
	FStateTreeTransition& SpottedFromChase = Chase.AddTransition(EStateTreeTransitionTrigger::OnTick, EStateTreeTransitionType::GotoState, &Spotted);
	SpottedFromChase.Priority = EStateTreeTransitionPriority::Medium;
	SpottedFromChase.AddConditionWithOuter<FStateTreeIsSpottedCondition>(&Chase).GetInstanceData().MinDistance = 0.f;

	// 追击 → 贴身背刺：进 400 圈且冷却就绪（1.5s = 出刺节拍，冷却内在追击态绕位走）
	FStateTreeTransition& Strike = Chase.AddTransition(EStateTreeTransitionTrigger::OnTick, EStateTreeTransitionType::GotoState, &Backstab);
	Strike.Priority = EStateTreeTransitionPriority::Medium;
	Strike.AddConditionWithOuter<FStateTreeTargetInRangeCondition>(&Chase).GetInstanceData().Range = 400.f;
	Strike.AddConditionWithOuter<FStateTreeAttackReadyCondition>(&Chase).GetInstanceData().Cooldown = 1.5f;

	// 贴身背刺 → 追击：刺完继续追（冷却由 AttackReady 1.5s 把关）
	Backstab.AddTransition(EStateTreeTransitionTrigger::OnStateCompleted, EStateTreeTransitionType::GotoState, &Chase);

	// 被发现撤离 → 索敌漫游：撤离完毕再找时机
	Spotted.AddTransition(EStateTreeTransitionTrigger::OnStateCompleted, EStateTreeTransitionType::GotoState, &Roam);

	// 追击 → 原地待机：任务失败兜底（目标空/持续寻路失败放弃）
	Chase.AddTransition(EStateTreeTransitionTrigger::OnStateCompleted, EStateTreeTransitionType::GotoState, &Idle);

	// 解卡 → 回索敌漫游
	Unstick.AddTransition(EStateTreeTransitionTrigger::OnStateCompleted, EStateTreeTransitionType::GotoState, &Roam);

	return CompileStateTree(StateTree, TEXT("ST_Predator"));
}

UStateTree* UCyberRuinBuildAssetsCommandlet::BuildArbiterStateTree()
{
	UStateTree* StateTree = CreateStateTree(TEXT("/Game/XuTang/ST_Arbiter"), TEXT("ST_Arbiter"));
	UStateTreeEditorData* EditorData = Cast<UStateTreeEditorData>(StateTree->EditorData.Get());

	// ---------- 状态机结构（方案 §11.4 裁决者表） ----------
	UStateTreeState& Root = EditorData->AddRootState();

	// 状态 1：守盾警戒（站岗面朝目标开火；目标可见但超射程转追杀逼近；离岗超距走回）
	UStateTreeState& Guard = Root.AddChildState(TEXT("守盾警戒"));
	Guard.AddTask<FStateTreeArbiterGuardTask>().GetInstanceData().FireDamage = 10;  // 小BOSS远程压制 10/发 @1s（玩家百血百盾基准）

	// 状态 2：追杀（破盾后才进得来，复用哨兵追击任务）
	// 停止半径 300→800：远程怪保持 8m 距离追击不贴脸（用户 12-12 定稿：600 还是"动不动就停"）
	UStateTreeState& Chase = Root.AddChildState(TEXT("追杀"));
	Chase.AddTask<FStateTreeChaseTargetTask>().GetInstanceData().AcceptanceRadius = 2000.f;

	// 状态 3：解卡（挪窝，小半径防穿帮）
	UStateTreeState& Unstick = Root.AddChildState(TEXT("解卡"));
	Unstick.AddTask<FStateTreeWarpUnstuckTask>().GetInstanceData().SearchRadius = 100.f;

	// 状态 4：追杀开火（12-13 补：破盾追击期同款远程压制——原追杀态无攻击转换，"只追不打"用户实锤）
	UStateTreeState& Attack = Root.AddChildState(TEXT("追杀开火"));
	auto& FireNode = Attack.AddTask<FStateTreeArbiterFireTask>();
	FireNode.GetInstanceData().FireDamage = 10;  // 与守盾同款：远程压制 10/发 @1s（玩家百血百盾基准）
	FireNode.GetInstanceData().FireRange = 2400.f;
	FireNode.GetInstanceData().FireHitRange = 2000.f;

	// ---------- 转换 ----------
	AddStuckTransitions(Guard, Unstick);
	AddStuckTransitions(Chase, Unstick);
	AddStuckTransitions(Attack, Unstick);
	AddStuckTransitions(Unstick, Unstick);

	// 守盾警戒 → 追杀：盾破门槛（IsShieldBroken 读 AIC bShieldBroken，Gameplay 破盾时写入）+ 有目标。
	// 12-22 补 HasTarget：破盾瞬间目标不在视野（玩家超视距狙盾）时，追杀态 EnterState 无目标秒 Failed
	// → OnStateCompleted 弹回守盾 → 立即重铸 = 15 发白打（12-22 PIE 实锤"破盾→秒回岗重铸"）。
	// 加 HasTarget 后：看不见就留在守盾态保持破盾，看见即追（破盾惩罚窗口保住）。
	FStateTreeTransition& BreakTrans = Guard.AddTransition(EStateTreeTransitionTrigger::OnTick, EStateTreeTransitionType::GotoState, &Chase);
	BreakTrans.Priority = EStateTreeTransitionPriority::Medium;
	BreakTrans.AddConditionWithOuter<FStateTreeIsShieldBrokenCondition>(&Guard);
	BreakTrans.AddConditionWithOuter<FStateTreeHasTargetCondition>(&Guard);

	// 守盾警戒 → 追杀：目标可见但超出开火射程（12-22 用户实锤"没有追杀，超出射程就丢失了"）——
	// 够不着就追上去打（追杀态追停 2000 + 追杀开火 2400/2000 同款压制）。
	// "离家不远"（invert）防 Leash↔逼近死循环：追出 3000 被 Leash 拉回后，走回家附近才允许再追
	// （12-17 掠食者/故障体同款反模式，否则"追杀↔守盾"乒乓连刷）。
	FStateTreeTransition& ReachTrans = Guard.AddTransition(EStateTreeTransitionTrigger::OnTick, EStateTreeTransitionType::GotoState, &Chase);
	ReachTrans.Priority = EStateTreeTransitionPriority::Medium;
	ReachTrans.AddConditionWithOuter<FStateTreeHasTargetCondition>(&Guard);
	ReachTrans.AddConditionWithOuter<FStateTreeTargetBeyondRangeCondition>(&Guard).GetInstanceData().Range = 2400.f;
	FStateTreeIsFarFromHomeConditionInstanceData& ReachHomeCond =
		ReachTrans.AddConditionWithOuter<FStateTreeIsFarFromHomeCondition>(&Guard).GetInstanceData();
	ReachHomeCond.MaxDistance = 3000.f;
	ReachHomeCond.bInvert = true;

	// 追杀 → 守盾警戒：目标丢失 / 追出 30m 折返回岗（方案 §11.4：leash 比哨兵翻倍）
	Chase.AddTransition(EStateTreeTransitionTrigger::OnEvent, FCyberRuinNativeTags::Get().EnemyLost, EStateTreeTransitionType::GotoState, &Guard);
	FStateTreeTransition& LeashTrans = Chase.AddTransition(EStateTreeTransitionTrigger::OnTick, EStateTreeTransitionType::GotoState, &Guard);
	LeashTrans.Priority = EStateTreeTransitionPriority::Medium;
	LeashTrans.AddConditionWithOuter<FStateTreeIsFarFromHomeCondition>(&Chase).GetInstanceData().MaxDistance = 3000.f;
	Chase.AddTransition(EStateTreeTransitionTrigger::OnStateCompleted, EStateTreeTransitionType::GotoState, &Guard);

	// 追杀 → 开火：目标进开火射程且冷却就绪（1s = 守盾同款节拍；2400 ≥ 追停 2000，停下即火）
	FStateTreeTransition& Strike = Chase.AddTransition(EStateTreeTransitionTrigger::OnTick, EStateTreeTransitionType::GotoState, &Attack);
	Strike.Priority = EStateTreeTransitionPriority::Medium;
	Strike.AddConditionWithOuter<FStateTreeTargetInRangeCondition>(&Chase).GetInstanceData().Range = 2400.f;
	Strike.AddConditionWithOuter<FStateTreeAttackReadyCondition>(&Chase).GetInstanceData().Cooldown = 1.f;

	// 开火 → 追杀：收招继续追；目标丢失回守盾警戒（与追杀同款语义）
	Attack.AddTransition(EStateTreeTransitionTrigger::OnStateCompleted, EStateTreeTransitionType::GotoState, &Chase);
	Attack.AddTransition(EStateTreeTransitionTrigger::OnEvent, FCyberRuinNativeTags::Get().EnemyLost, EStateTreeTransitionType::GotoState, &Guard);

	// 解卡 → 回守盾警戒
	Unstick.AddTransition(EStateTreeTransitionTrigger::OnStateCompleted, EStateTreeTransitionType::GotoState, &Guard);

	return CompileStateTree(StateTree, TEXT("ST_Arbiter"));
}

UStateTree* UCyberRuinBuildAssetsCommandlet::BuildAuditorStateTree()
{
	UStateTree* StateTree = CreateStateTree(TEXT("/Game/XuTang/ST_Auditor"), TEXT("ST_Auditor"));
	UStateTreeEditorData* EditorData = Cast<UStateTreeEditorData>(StateTree->EditorData.Get());

	// ---------- 状态机结构（§九 审计官：索敌待机/追击/攻击选型/解卡） ----------
	UStateTreeState& Root = EditorData->AddRootState();

	// 状态 1：索敌待机（原地站着，看见玩家就走）
	// 12-13 用户定稿：待机改左右张望（站岗式），不再 360° 雷达空转（大 boss 空转观感诡异）。
	// 摆幅 ±120°：+140° 感知锥 = 360° 全覆盖——±90° 会在正后方留 40° 盲区（用户实测"从背后靠近它看不见"）
	UStateTreeState& Idle = Root.AddChildState(TEXT("索敌待机"));
	auto& AuditorIdleNode = Idle.AddTask<FStateTreeIdleTask>();
	AuditorIdleNode.GetInstanceData().bOscillateScan = true;
	AuditorIdleNode.GetInstanceData().OscillateSweepDegrees = 120.f;

	// 状态 2：追击（复用哨兵追击任务，贴到玩家跟前）
	// 停止半径 1000→400→300：12-13 修正——追停必须 < 攻击门槛(640)；400 已进最小选型(拳击 440)内，
	// 四招全在射程按距离+冷却轮出（原 1000 停在外围任何招都够不着 = "完全不打人"）
	// 12-13 用户定稿 400→300：实停 = 参数+余量(~30-50)，400 实停 ~450 反而够不着拳击(440)——
	// 站桩玩家 + AOE 冷却中 = 追到了也不打；300 实停 ~350，拳击必够得着，站桩必挨连续拳击
	UStateTreeState& Chase = Root.AddChildState(TEXT("追击"));
	auto& AuditorChaseNode = Chase.AddTask<FStateTreeChaseTargetTask>();
	AuditorChaseNode.GetInstanceData().AcceptanceRadius = 300.f;
	AuditorChaseNode.GetInstanceData().bFaceTargetWhileStanding = true;

	// 状态 3：解卡（挪窝）
	UStateTreeState& Unstick = Root.AddChildState(TEXT("解卡"));
	Unstick.AddTask<FStateTreeWarpUnstuckTask>().GetInstanceData().SearchRadius = 100.f;

	// 状态 4：攻击选型（距离+冷却选 拳击/反手/AOE/勾取臂 → 蒙太奇生效帧结算，收招回追击）
	UStateTreeState& Attack = Root.AddChildState(TEXT("攻击"));
	Attack.AddTask<FStateTreeAuditorAttackTask>();

	// ---------- 转换 ----------
	AddStuckTransitions(Chase, Unstick);
	AddStuckTransitions(Attack, Unstick);
	AddStuckTransitions(Unstick, Unstick);

	// 索敌待机 → 追击：看见敌人
	Idle.AddTransition(EStateTreeTransitionTrigger::OnEvent, FCyberRuinNativeTags::Get().EnemySeen, EStateTreeTransitionType::GotoState, &Chase);

	// 索敌待机 → 追击（自愈兜底，12-13 修）：目标仍在视野记忆（CurrentTarget 非空）即回追。
	// 原来只认 EnemySeen 事件——刺激不过期事件永不重发，任何路径掉进待机都永久脑死亡
	//（"站着发呆"两次事故共同根：追击↔攻击乒乓喂出假卡死 → 解卡 → 待机回不去）。
	// 事件转换保留在前（同目标同去向，追击任务读 AIC.CurrentTarget 不读载荷），本条只做兜底
	FStateTreeTransition& Rediscover = Idle.AddTransition(EStateTreeTransitionTrigger::OnTick, EStateTreeTransitionType::GotoState, &Chase);
	Rediscover.Priority = EStateTreeTransitionPriority::Low;
	Rediscover.AddConditionWithOuter<FStateTreeHasTargetCondition>(&Idle);

	// 追击 → 索敌待机：目标丢失 / 兜底
	Chase.AddTransition(EStateTreeTransitionTrigger::OnEvent, FCyberRuinNativeTags::Get().EnemyLost, EStateTreeTransitionType::GotoState, &Idle);
	Chase.AddTransition(EStateTreeTransitionTrigger::OnStateCompleted, EStateTreeTransitionType::GotoState, &Idle);

	// 追击 → 攻击：目标进攻击门槛且通用冷却就绪（1.8s = 拳击节拍）
	// 12-13 门槛 320→640→900：必须 = 最大选型(AOE 900)且 ≥ 追停(300)——900 压中距离风筝带（>900 才真安全）
	// （选型冷却在任务内按类型判，全类型未就绪任务 Failed 兜回追击）
	FStateTreeTransition& Strike = Chase.AddTransition(EStateTreeTransitionTrigger::OnTick, EStateTreeTransitionType::GotoState, &Attack);
	Strike.Priority = EStateTreeTransitionPriority::Medium;
	Strike.AddConditionWithOuter<FStateTreeTargetInRangeCondition>(&Chase).GetInstanceData().Range = 900.f;
	Strike.AddConditionWithOuter<FStateTreeAttackReadyCondition>(&Chase).GetInstanceData().Cooldown = 1.8f;

	// 攻击 → 追击：收招继续追；目标丢失回索敌待机
	Attack.AddTransition(EStateTreeTransitionTrigger::OnStateCompleted, EStateTreeTransitionType::GotoState, &Chase);
	Attack.AddTransition(EStateTreeTransitionTrigger::OnEvent, FCyberRuinNativeTags::Get().EnemyLost, EStateTreeTransitionType::GotoState, &Idle);

	// 解卡 → 回索敌待机
	Unstick.AddTransition(EStateTreeTransitionTrigger::OnStateCompleted, EStateTreeTransitionType::GotoState, &Idle);

	return CompileStateTree(StateTree, TEXT("ST_Auditor"));
}

UStateTree* UCyberRuinBuildAssetsCommandlet::BuildGlitchStateTree()
{
	UStateTree* StateTree = CreateStateTree(TEXT("/Game/XuTang/ST_Glitch"), TEXT("ST_Glitch"));
	UStateTreeEditorData* EditorData = Cast<UStateTreeEditorData>(StateTree->EditorData.Get());

	// ---------- 状态机结构（故障体：随机漫游/追击/乱拳/解卡——敌我不分，行为随机） ----------
	UStateTreeState& Root = EditorData->AddRootState();

	// 状态 1：随机漫游（绕出生点环带随机点 + 随机发呆 + 随机方向扫描，三重随机永续游走）
	UStateTreeState& Roam = Root.AddChildState(TEXT("随机漫游"));
	Roam.AddTask<FStateTreeGlitchRoamTask>();

	// 状态 2：追击（复用哨兵追击任务——读 AIC CurrentTarget，玩家/其他活怪都可能是目标）
	// 停止半径 500→400：12-13 修正——追停必须 < 攻击触发(450)；等值 450 是刀尖平衡（停在阈值边上判不过）
	UStateTreeState& Chase = Root.AddChildState(TEXT("追击"));
	Chase.AddTask<FStateTreeChaseTargetTask>().GetInstanceData().AcceptanceRadius = 400.f;

	// 状态 3：乱拳（敌我不分伤害：目标是怪 → TryReceiveHit 真实结算；目标是玩家 → 打日志待 Gameplay 层）
	UStateTreeState& Melee = Root.AddChildState(TEXT("乱拳"));
	Melee.AddTask<FStateTreeGlitchMeleeTask>().GetInstanceData().Damage = 15;  // 故障体乱拳 15/拳（占位值，待数值定稿确认）

	// 状态 4：解卡（挪窝）
	UStateTreeState& Unstick = Root.AddChildState(TEXT("解卡"));
	Unstick.AddTask<FStateTreeWarpUnstuckTask>().GetInstanceData().SearchRadius = 150.f;

	// 状态 5：原地待机（12-12 用户定稿：丢失目标后原地扫描，不再随机漫游"回原点"）
	UStateTreeState& Idle = Root.AddChildState(TEXT("原地待机"));
	Idle.AddTask<FStateTreeIdleTask>();

	// ---------- 转换 ----------
	AddStuckTransitions(Roam, Unstick);
	AddStuckTransitions(Chase, Unstick);
	AddStuckTransitions(Melee, Unstick);
	AddStuckTransitions(Unstick, Unstick);
	AddStuckTransitions(Idle, Unstick);

	// 随机漫游 → 追击：看见目标事件 + 随机放行（15% 概率瞥一眼不理会——"行为更随机"；
	// 12-12 用户反馈"见到我就跑"：65% 放行撞上 35% 太频繁，调 85%）
	FStateTreeTransition& Engage = Roam.AddTransition(EStateTreeTransitionTrigger::OnEvent, FCyberRuinNativeTags::Get().EnemySeen, EStateTreeTransitionType::GotoState, &Chase);
	Engage.AddConditionWithOuter<FStateTreeRandomChanceCondition>(&Roam).GetInstanceData().Chance = 0.85f;
	// 12-17 兜底（掠食者同款）：AIPerception 只在看见/丢失翻转时发事件——15% 吞掉第一次 EnemySeen 后
	// 持续可见不再有新事件 = 永远漫游不理人（贴脸不打根因）。OnTick+HasTarget：目标还在就追，事件被吞自愈。
	// 加"离家不远"（invert）条件：Leash 把怪拉回漫游后兜底不得立即拉回追杀——否则 Leash↔兜底死循环
	//（12-17"进入追杀"连刷实锤）。走回家附近目标还在才再追，与 Leash 语义自洽。
	FStateTreeTransition& RoamReacquire = Roam.AddTransition(EStateTreeTransitionTrigger::OnTick, EStateTreeTransitionType::GotoState, &Chase);
	RoamReacquire.AddConditionWithOuter<FStateTreeHasTargetCondition>(&Roam);
	FStateTreeIsFarFromHomeConditionInstanceData& RoamHomeCond =
		RoamReacquire.AddConditionWithOuter<FStateTreeIsFarFromHomeCondition>(&Roam).GetInstanceData();
	RoamHomeCond.MaxDistance = 4000.f;
	RoamHomeCond.bInvert = true;

	// 追击 → 原地待机：目标丢失（含"目标已死"主动清理发的 EnemyLost）——12-12 用户定稿：丢失后原地不再漫游
	Chase.AddTransition(EStateTreeTransitionTrigger::OnEvent, FCyberRuinNativeTags::Get().EnemyLost, EStateTreeTransitionType::GotoState, &Idle);
	Chase.AddTransition(EStateTreeTransitionTrigger::OnStateCompleted, EStateTreeTransitionType::GotoState, &Roam);
	FStateTreeTransition& LeashTrans = Chase.AddTransition(EStateTreeTransitionTrigger::OnTick, EStateTreeTransitionType::GotoState, &Roam);
	LeashTrans.Priority = EStateTreeTransitionPriority::Medium;
	LeashTrans.AddConditionWithOuter<FStateTreeIsFarFromHomeCondition>(&Chase).GetInstanceData().MaxDistance = 4000.f;

	// 追击 → 乱拳：目标进攻击距离且冷却就绪（双条件，冷却内留在追击态绕位走）
	FStateTreeTransition& Strike = Chase.AddTransition(EStateTreeTransitionTrigger::OnTick, EStateTreeTransitionType::GotoState, &Melee);
	Strike.Priority = EStateTreeTransitionPriority::Medium;
	Strike.AddConditionWithOuter<FStateTreeTargetInRangeCondition>(&Chase).GetInstanceData().Range = 450.f;
	Strike.AddConditionWithOuter<FStateTreeAttackReadyCondition>(&Chase).GetInstanceData().Cooldown = 1.8f;

	// 乱拳 → 追击：收招继续追；目标丢失转原地待机
	Melee.AddTransition(EStateTreeTransitionTrigger::OnStateCompleted, EStateTreeTransitionType::GotoState, &Chase);
	Melee.AddTransition(EStateTreeTransitionTrigger::OnEvent, FCyberRuinNativeTags::Get().EnemyLost, EStateTreeTransitionType::GotoState, &Idle);

	// 原地待机 → 追击：再看见目标（85% 放行，与漫游一致）
	FStateTreeTransition& ReEngage = Idle.AddTransition(EStateTreeTransitionTrigger::OnEvent, FCyberRuinNativeTags::Get().EnemySeen, EStateTreeTransitionType::GotoState, &Chase);
	ReEngage.AddConditionWithOuter<FStateTreeRandomChanceCondition>(&Idle).GetInstanceData().Chance = 0.85f;
	// 12-17 兜底（同漫游）：事件被 15% 吞掉后持续可见不再有新事件——OnTick+HasTarget 自愈；
	// "离家不远"条件防 Leash↔兜底死循环（同漫游注释）
	FStateTreeTransition& IdleReacquire = Idle.AddTransition(EStateTreeTransitionTrigger::OnTick, EStateTreeTransitionType::GotoState, &Chase);
	IdleReacquire.AddConditionWithOuter<FStateTreeHasTargetCondition>(&Idle);
	FStateTreeIsFarFromHomeConditionInstanceData& IdleHomeCond =
		IdleReacquire.AddConditionWithOuter<FStateTreeIsFarFromHomeCondition>(&Idle).GetInstanceData();
	IdleHomeCond.MaxDistance = 4000.f;
	IdleHomeCond.bInvert = true;

	// 解卡 → 回随机漫游
	Unstick.AddTransition(EStateTreeTransitionTrigger::OnStateCompleted, EStateTreeTransitionType::GotoState, &Roam);

	return CompileStateTree(StateTree, TEXT("ST_Glitch"));
}

UAnimSequence* UCyberRuinBuildAssetsCommandlet::LoadMannequinAnim(const FString& AssetPath)
{
	USkeletalMesh* MannyMesh = LoadObject<USkeletalMesh>(nullptr, TEXT("/Game/Characters/Mannequins/Meshes/SKM_Manny_Simple.SKM_Manny_Simple"));
	return LoadAnimForSkeleton(AssetPath, MannyMesh ? MannyMesh->GetSkeleton() : nullptr);
}

UAnimSequence* UCyberRuinBuildAssetsCommandlet::LoadAnimForSkeleton(const FString& AssetPath, USkeleton* Skeleton)
{
	UAnimSequence* Anim = LoadObject<UAnimSequence>(nullptr, *AssetPath);
	if (!Anim)
	{
		UE_LOG(LogTemp, Warning, TEXT("[CyberRuinBuildAssets] 找不到动画 %s，对应动作将不播放"), *AssetPath);
		return nullptr;
	}

	// 骨架校验：动画必须与怪壳网格体同骨架，否则单节点播放会静默失败
	if (Skeleton && Anim->GetSkeleton() != Skeleton)
	{
		UE_LOG(LogTemp, Warning, TEXT("[CyberRuinBuildAssets] %s 与目标骨架不一致，不接入"), *AssetPath);
		return nullptr;
	}

	// 叠加动画防线：单节点模式下叠加动画没有基姿态可叠，姿势会错乱（且 cooked 包直接不允许），一律不接入
	if (Anim->AdditiveAnimType != AAT_None)
	{
		UE_LOG(LogTemp, Warning, TEXT("[CyberRuinBuildAssets] %s 是叠加动画，不适配单节点步态，不接入"), *AssetPath);
		return nullptr;
	}
	return Anim;
}

UBlendSpace1D* UCyberRuinBuildAssetsCommandlet::BuildWalkOnlyBlendSpace(const FString& AssetName, float MaxSpeed)
{
	// 纯走步态（方案 §十四：小怪整体步行不出现跑步）：
	// MM_Idle 驻零速端点 + MF_Unarmed_Walk_Fwd 铺到 MaxSpeed——AddSample 自带 ExpandRangeForSample
	// 会把混合范围从默认 [0,100] 扩到覆盖 MaxSpeed；速度超 MaxSpeed 被钳在末样本（观感=加快步频）
	UAnimSequence* IdleAnim = LoadMannequinAnim(TEXT("/Game/Characters/Mannequins/Anims/Unarmed/MM_Idle"));
	UAnimSequence* WalkAnim = LoadMannequinAnim(TEXT("/Game/Characters/Mannequins/Anims/Unarmed/Walk/MF_Unarmed_Walk_Fwd"));
	USkeletalMesh* MannyMesh = LoadObject<USkeletalMesh>(nullptr, TEXT("/Game/Characters/Mannequins/Meshes/SKM_Manny_Simple.SKM_Manny_Simple"));
	if (!IdleAnim || !WalkAnim || !MannyMesh || !MannyMesh->GetSkeleton())
	{
		UE_LOG(LogTemp, Error, TEXT("[CyberRuinBuildAssets] 建 %s 失败：缺 MM_Idle / MF_Unarmed_Walk_Fwd / SKM_Manny_Simple"), *AssetName);
		return nullptr;
	}

	UBlendSpace1D* BlendSpace = GetOrCreateAsset<UBlendSpace1D>(FString::Printf(TEXT("/Game/XuTang/%s"), *AssetName), *AssetName);
	if (!BlendSpace)
	{
		return nullptr;
	}

	// 骨架先挂对（AddSample 内部会校验动画骨架与混合空间骨架一致，不一致直接拒收）
	if (BlendSpace->GetSkeleton() != MannyMesh->GetSkeleton())
	{
		BlendSpace->SetSkeleton(MannyMesh->GetSkeleton());
	}

	// 幂等重建：清空旧样本（含上次参数残留），再按本参数重铺
	while (BlendSpace->GetNumberOfBlendSamples() > 0)
	{
		BlendSpace->DeleteSample(0);
	}
	// 注意 FVector(MaxSpeed) 是三分量全填（=(500,500,500)）会把样本撑成 3 维混合空间，必须显式只填 X
	BlendSpace->AddSample(IdleAnim, FVector(0.f));
	BlendSpace->AddSample(WalkAnim, FVector(MaxSpeed, 0.f, 0.f));
	BlendSpace->ValidateSampleData();
	BlendSpace->ResampleData();

	UE_LOG(LogTemp, Display, TEXT("[CyberRuinBuildAssets] %s 建成：走速轴 0~%.0f，样本 %d 个"),
		*AssetName, MaxSpeed, BlendSpace->GetNumberOfBlendSamples());
	return BlendSpace;
}

UBlendSpace1D* UCyberRuinBuildAssetsCommandlet::BuildSingleAnimBlendSpace(const FString& AssetName, UAnimSequence* Anim, float MaxSpeed)
{
	// 陈昊天骨架的灰盒步态：模型侧只给了 walk 单动画（无 idle）——零速与全速都铺同一段，
	// 静止时原地踏步（观感灰盒可接受，正式 idle 由模型侧交付后补样本）
	if (!Anim || !Anim->GetSkeleton())
	{
		UE_LOG(LogTemp, Error, TEXT("[CyberRuinBuildAssets] 建 %s 失败：动画缺失"), *AssetName);
		return nullptr;
	}

	UBlendSpace1D* BlendSpace = GetOrCreateAsset<UBlendSpace1D>(FString::Printf(TEXT("/Game/XuTang/%s"), *AssetName), *AssetName);
	if (!BlendSpace)
	{
		return nullptr;
	}

	if (BlendSpace->GetSkeleton() != Anim->GetSkeleton())
	{
		BlendSpace->SetSkeleton(Anim->GetSkeleton());
	}

	// 幂等重建：清空旧样本，再按本参数重铺
	while (BlendSpace->GetNumberOfBlendSamples() > 0)
	{
		BlendSpace->DeleteSample(0);
	}
	BlendSpace->AddSample(Anim, FVector(0.f));
	BlendSpace->AddSample(Anim, FVector(MaxSpeed, 0.f, 0.f));
	BlendSpace->ValidateSampleData();
	BlendSpace->ResampleData();

	UE_LOG(LogTemp, Display, TEXT("[CyberRuinBuildAssets] %s 建成：单动画铺 0~%.0f（%s）"),
		*AssetName, MaxSpeed, *Anim->GetName());
	return BlendSpace;
}

UAnimMontage* UCyberRuinBuildAssetsCommandlet::BuildAttackMontage(const FString& AssetName, UAnimSequence* Anim, float NotifyTime, float HitRange, int32 Damage, bool bIsAOE, float AoeRadius, bool bIsGrab, USkeleton* Skeleton)
{
	if (!Anim)
	{
		UE_LOG(LogTemp, Error, TEXT("[CyberRuinBuildAssets] 建 %s 失败：动画缺失"), *AssetName);
		return nullptr;
	}

	// 骨架缺省 = Manny（灰盒 Mixamo 蒙太奇）；审计官正式动画传 Hong 骨架
	if (!Skeleton)
	{
		USkeletalMesh* MannyMesh = LoadObject<USkeletalMesh>(nullptr, TEXT("/Game/Characters/Mannequins/Meshes/SKM_Manny_Simple.SKM_Manny_Simple"));
		Skeleton = MannyMesh ? MannyMesh->GetSkeleton() : nullptr;
	}
	if (!Skeleton)
	{
		UE_LOG(LogTemp, Error, TEXT("[CyberRuinBuildAssets] 建 %s 失败：缺骨架"), *AssetName);
		return nullptr;
	}

	UAnimMontage* Montage = GetOrCreateAsset<UAnimMontage>(FString::Printf(TEXT("/Game/XuTang/%s"), *AssetName), *AssetName);
	if (!Montage)
	{
		return nullptr;
	}

	// 幂等重建：清空旧槽轨/节区/通知，再按本参数重铺
	Montage->SlotAnimTracks.Empty();
	Montage->CompositeSections.Empty();
	Montage->Notifies.Empty();
	Montage->SetSkeleton(Skeleton);

	// 单槽单段：整段动画铺进 DefaultSlot（单节点实例的蒙太奇分支按首槽名走预览槽）
	FSlotAnimationTrack& Track = Montage->AddSlot(TEXT("DefaultSlot"));
	FAnimSegment& Segment = Track.AnimTrack.AnimSegments.AddDefaulted_GetRef();
	Segment.SetAnimReference(Anim);
	Segment.StartPos = 0.f;
	Segment.AnimStartTime = 0.f;
	Segment.AnimEndTime = Anim->GetPlayLength();
	Segment.AnimPlayRate = 1.f;
	Segment.LoopingCount = 1;

	// 默认节区（单节区不循环）
	FCompositeSection& Section = Montage->CompositeSections.AddDefaulted_GetRef();
	Section.SectionName = TEXT("Default");
	Section.NextSectionName = NAME_None;

	// 长度先落盘（CalculateSequenceLength 只返回计算值不落盘，须 SetCompositeLength 存回，否则 GetPlayLength=0）
	Montage->SetCompositeLength(Montage->CalculateSequenceLength());

	// 攻击生效帧通知：命中结算参数烘焙进通知实例（每个攻击一份，编辑器里可调）。
	// 必须在 SetCompositeLength 之后锚定：FAnimNotifyEvent 默认 LinkMethod=Relative，
	// SetTime(Absolute) 转换会除以当前 CompositeLength——长度还是旧动画的（如 1.2s）时锚定，
	// 新长度（3.17s）落盘后触发时间会漂到末尾（生效帧=全长，勾取臂实测踩坑）
	FAnimNotifyEvent& NotifyEvent = Montage->Notifies.AddDefaulted_GetRef();
	NotifyEvent.NotifyName = TEXT("AttackHit");
	UCyberAttackHitAnimNotify* HitNotify = NewObject<UCyberAttackHitAnimNotify>(Montage, NAME_None, RF_Transactional);
	HitNotify->HitRange = HitRange;
	HitNotify->Damage = Damage;
	HitNotify->bIsAOE = bIsAOE;
	HitNotify->AoeRadius = AoeRadius;
	HitNotify->bIsGrab = bIsGrab;
	NotifyEvent.Notify = HitNotify;
	NotifyEvent.Duration = 0.f;
	NotifyEvent.SetTime(NotifyTime, EAnimLinkMethod::Absolute);

	Montage->SortNotifies();
	// 单节点切换要脆不要糊：混合入/出归零（默认 0.25s 混入会把开头淡成空姿势）
	Montage->BlendIn = FAlphaBlend();
	Montage->BlendOut = FAlphaBlend();

	UE_LOG(LogTemp, Display, TEXT("[CyberRuinBuildAssets] %s 建成：全长 %.2fs，生效帧 %.2fs（%s，命中 %.0fcm，伤害 %d）"),
		*AssetName, Montage->GetPlayLength(), NotifyEvent.GetTriggerTime(),
		bIsGrab ? TEXT("勾取臂") : (bIsAOE ? TEXT("AOE") : TEXT("近战")), HitRange, Damage);
	return Montage;
}

UAnimMontage* UCyberRuinBuildAssetsCommandlet::BuildSimpleMontage(const FString& AssetName, UAnimSequence* Anim, USkeleton* Skeleton)
{
	if (!Anim)
	{
		UE_LOG(LogTemp, Error, TEXT("[CyberRuinBuildAssets] 建 %s 失败：动画缺失"), *AssetName);
		return nullptr;
	}

	if (!Skeleton)
	{
		Skeleton = Anim->GetSkeleton(); // 纯表现蒙太奇：直接用动画自带骨架
	}
	if (!Skeleton)
	{
		UE_LOG(LogTemp, Error, TEXT("[CyberRuinBuildAssets] 建 %s 失败：缺骨架"), *AssetName);
		return nullptr;
	}

	UAnimMontage* Montage = GetOrCreateAsset<UAnimMontage>(FString::Printf(TEXT("/Game/XuTang/%s"), *AssetName), *AssetName);
	if (!Montage)
	{
		return nullptr;
	}

	// 幂等重建（与 BuildAttackMontage 同构，但不挂攻击通知——受击/眩晕/死亡纯表现）
	Montage->SlotAnimTracks.Empty();
	Montage->CompositeSections.Empty();
	Montage->Notifies.Empty();
	Montage->SetSkeleton(Skeleton);

	FSlotAnimationTrack& Track = Montage->AddSlot(TEXT("DefaultSlot"));
	FAnimSegment& Segment = Track.AnimTrack.AnimSegments.AddDefaulted_GetRef();
	Segment.SetAnimReference(Anim);
	Segment.StartPos = 0.f;
	Segment.AnimStartTime = 0.f;
	Segment.AnimEndTime = Anim->GetPlayLength();
	Segment.AnimPlayRate = 1.f;
	Segment.LoopingCount = 1;

	FCompositeSection& Section = Montage->CompositeSections.AddDefaulted_GetRef();
	Section.SectionName = TEXT("Default");
	Section.NextSectionName = NAME_None;

	Montage->SetCompositeLength(Montage->CalculateSequenceLength());
	Montage->BlendIn = FAlphaBlend();
	Montage->BlendOut = FAlphaBlend();

	UE_LOG(LogTemp, Display, TEXT("[CyberRuinBuildAssets] %s 建成（纯表现，全长 %.2fs）"),
		*AssetName, Montage->GetPlayLength());
	return Montage;
}

UBlueprint* UCyberRuinBuildAssetsCommandlet::BuildEnemyAIC(const FString& AssetName, UStateTree* InStateTree, float ShieldHealth, float Health, bool bDebugAutoTakeHit, const FMonsterVisuals& Visuals, UClass* ParentAICClass, const FAuditorMontageSet& Montages, bool bTargetOtherEnemies)
{
	UBlueprint* AICBlueprint = GetOrCreateBlueprint(
		ParentAICClass ? ParentAICClass : ACyberEnemyAIController::StaticClass(), FString::Printf(TEXT("/Game/XuTang/%s"), *AssetName), *AssetName);
	if (!AICBlueprint)
	{
		UE_LOG(LogTemp, Error, TEXT("[CyberRuinBuildAssets] 建 %s 失败"), *AssetName);
		return nullptr;
	}

	// 默认值：指定 StateTree 资产 + 战斗底座（血量/护盾/受击测试旗）+ 灰盒表现包（步态/动作动画）
	if (ACyberEnemyAIController* AICCDO = Cast<ACyberEnemyAIController>(AICBlueprint->GeneratedClass->GetDefaultObject()))
	{
		AICCDO->EnemyStateTree = InStateTree;
		// 预置 StateTreeComp 的 ref：组件 BeginPlay 自检（ValidateStateTreeReference）空 ref 会报
		// "State Tree asset is not set" 且自启动失败；OnPossess 虽会补设，CDO 层面预置后即开即用
		if (InStateTree)
		{
			if (UStateTreeAIComponent* STComp = AICCDO->FindComponentByClass<UStateTreeAIComponent>())
			{
				FStateTreeReference Ref;
				Ref.SetStateTree(InStateTree);
				STComp->SetStateTreeReference(Ref);
			}
		}
		AICCDO->ShieldHealthMax = ShieldHealth;
		AICCDO->Health = Health;
		AICCDO->bDebugAutoTakeHit = bDebugAutoTakeHit;
		AICCDO->bTargetOtherEnemies = bTargetOtherEnemies;
		AICCDO->LocomotionBlendSpace = Visuals.LocomotionBlendSpace;
		AICCDO->LocomotionPlayRate = Visuals.LocomotionPlayRate;
		AICCDO->PrimaryActionAnim = Visuals.PrimaryActionAnim;
		AICCDO->SecondaryActionAnim = Visuals.SecondaryActionAnim;
		AICCDO->HitReactAnim = Visuals.HitReactAnim;
		AICCDO->DeathAnim = Visuals.DeathAnim;

		// 审计官战斗底座：攻击蒙太奇四件套（生效帧通知结算）
		if (ACyberAuditorAIController* AuditorCDO = Cast<ACyberAuditorAIController>(AICCDO))
		{
			AuditorCDO->PunchMontage = Montages.Punch;
			AuditorCDO->BackhandMontage = Montages.Backhand;
			AuditorCDO->AoeMontage = Montages.Aoe;
			AuditorCDO->GrabMontage = Montages.Grab;
			// AOE 红圈预警（12-13 用户定稿，参考光遇冥龙）：陈昊天警告材质 + 引擎圆柱压扁地垫
			AuditorCDO->AoeTelegraphMaterial = LoadObject<UMaterialInterface>(nullptr, TEXT("/Game/Chen/Monsters/arbiter/M_WarningRig.M_WarningRig"));
			AuditorCDO->AoeTelegraphMesh = LoadObject<UStaticMesh>(nullptr, TEXT("/Engine/BasicShapes/Cylinder.Cylinder"));
			AuditorCDO->AoeTelegraphRadius = GAuditorAoeRadiusCm;
		}
	}
	FKismetEditorUtilities::CompileBlueprint(AICBlueprint);
	return AICBlueprint;
}

UBlueprint* UCyberRuinBuildAssetsCommandlet::BuildEnemyPawn(UBlueprint* InAICBlueprint, const FString& AssetName, float MaxWalkSpeed, bool bAddPatrolRoute, const FString& LabelText, const FColor& LabelColor, float MeshScale, UBlendSpace* LocomotionBlendSpace, USkeletalMesh* Mesh, UClass* AnimClass, const FString& MeshTransformSourceBP, bool bHovering, float CapsuleRadius, float CapsuleHalfHeight)
{
	// 父类 = 洪韵然的 BP_BaseEnemy（Core 框架）
	UBlueprint* BaseEnemyBP = LoadObject<UBlueprint>(nullptr, TEXT("/Game/Core/BaseClasses/BP_BaseEnemy.BP_BaseEnemy"));
	if (!BaseEnemyBP || !BaseEnemyBP->GeneratedClass)
	{
		UE_LOG(LogTemp, Error, TEXT("[CyberRuinBuildAssets] 找不到 BP_BaseEnemy（Content/Core/BaseClasses）"));
		return nullptr;
	}

	UBlueprint* EnemyBP = GetOrCreateBlueprint(
		BaseEnemyBP->GeneratedClass, FString::Printf(TEXT("/Game/XuTang/%s"), *AssetName), *AssetName);
	if (!EnemyBP)
	{
		UE_LOG(LogTemp, Error, TEXT("[CyberRuinBuildAssets] 建 %s 失败"), *AssetName);
		return nullptr;
	}

	// SCS 加组件：卡死检测必带；巡逻路线只有巡逻型怪带（哨兵）
	if (USimpleConstructionScript* SCS = EnemyBP->SimpleConstructionScript)
	{
		if (!SCS->FindSCSNode(TEXT("AntiStuck")))
		{
			if (USCS_Node* Node = SCS->CreateNode(UAntiStuckComponent::StaticClass(), TEXT("AntiStuck")))
			{
				SCS->AddNode(Node);
			}
		}
		if (bAddPatrolRoute && !SCS->FindSCSNode(TEXT("PatrolRoute")))
		{
			if (USCS_Node* Node = SCS->CreateNode(UPatrolRouteComponent::StaticClass(), TEXT("PatrolRoute")))
			{
				SCS->AddNode(Node);
			}
		}
	}

	// 默认值：AIController 指定 + 移速覆盖（掠食者 420）
	if (ACharacter* EnemyCharCDO = Cast<ACharacter>(EnemyBP->GeneratedClass->GetDefaultObject()))
	{
		EnemyCharCDO->AIControllerClass = Cast<UClass>(InAICBlueprint->GeneratedClass);
		if (MaxWalkSpeed > 0.f && EnemyCharCDO->GetCharacterMovement())
		{
			EnemyCharCDO->GetCharacterMovement()->MaxWalkSpeed = MaxWalkSpeed;
		}
		// 悬浮怪（裁决者设定飘行）标准方案：Flying 移动模式。
		// 之前 GravityScale=0 的方案有致命坑：无地面支撑 → CharacterMovement 永远 Falling →
		// PathFollowingComponent 挂起 Falling 移动请求等落地（永远等不到）→ 怪不动 →
		// AntiStuck 判卡 → 解卡传送抽搐循环。Flying 无重力且 PathFollowing 正常驱动
		if (bHovering && EnemyCharCDO->GetCharacterMovement())
		{
			UCharacterMovementComponent* HoverMove = EnemyCharCDO->GetCharacterMovement();
			HoverMove->DefaultLandMovementMode = MOVE_Flying;
			HoverMove->MaxFlySpeed = MaxWalkSpeed > 0.f ? MaxWalkSpeed : 600.f;
			HoverMove->BrakingDecelerationFlying = 2000.f;
			// 竖直姿态：不吃 controller 的 pitch/roll（SetFocus 朝地面目标会把悬浮身体压斜），只水平转身
			EnemyCharCDO->bUseControllerRotationPitch = false;
			EnemyCharCDO->bUseControllerRotationRoll = false;
			EnemyCharCDO->bUseControllerRotationYaw = true;
		}

		// 挤压起跳根治：胶囊默认"可被踩踏"（CanCharacterStepUpOn），怪物互挤时会往对方胶囊上"踏上"一步，
		// 观感 = 卡住时疯狂起跳，且位移持续让 AntiStuck 永不触发。禁掉怪物间踩踏后，硬卡 3s 由解卡 Warp 兜底接管
		// （UE5.8 无 SetCanCharacterStepUpOn setter，UPROPERTY 直接赋枚举）
		if (EnemyCharCDO->GetCapsuleComponent())
		{
			EnemyCharCDO->GetCapsuleComponent()->CanCharacterStepUpOn = ECB_No;
		}

		// 12-13 用户定稿：胶囊随体型一起烘焙（0 = 不动保持基线）。五怪统一 = 哨兵有效尺寸
		// （半径 127.5 / 半高 330 = 旧基线 34/88 × 哨兵实例 3.75）——实例归一 ×1 后有效值即此值。
		// 必须在下方网格体摆放之前设（摆放公式读胶囊半高）
		if (CapsuleRadius > 0.f && CapsuleHalfHeight > 0.f && EnemyCharCDO->GetCapsuleComponent())
		{
			EnemyCharCDO->GetCapsuleComponent()->SetCapsuleSize(CapsuleRadius, CapsuleHalfHeight);
		}

		// 默认值：实体外观（出厂自带骨骼网格体，不再只是碰撞胶囊）
		// Mesh 缺省 = SKM_Manny_Simple（灰盒）；陈昊天正式模型 / 洪韵然审计官传对应 SkeletalMesh
		USkeletalMeshComponent* EnemyMesh = EnemyCharCDO->GetMesh();
		USkeletalMesh* MeshToBake = Mesh ? Mesh : LoadObject<USkeletalMesh>(nullptr, TEXT("/Game/Characters/Mannequins/Meshes/SKM_Manny_Simple.SKM_Manny_Simple"));
		if (EnemyMesh && MeshToBake)
		{
			EnemyMesh->SetSkeletalMesh(MeshToBake, false);

			// 步态分支：正式 AnimBP 优先（审计官 ABP_Auditor）→ 单节点模式（专属混合空间）→ 项目 ABP_Unarmed
			if (AnimClass)
			{
				EnemyMesh->SetAnimInstanceClass(AnimClass);
				EnemyMesh->SetAnimationMode(EAnimationMode::AnimationBlueprint);
			}
			else if (LocomotionBlendSpace)
			{
				// 传了专属混合空间 = 单节点模式（AIC Tick 按速度驱动）
				EnemyMesh->SetAnimInstanceClass(nullptr);
				EnemyMesh->SetAnimationMode(EAnimationMode::AnimationSingleNode);
				EnemyMesh->AnimationData.AnimToPlay = LocomotionBlendSpace;
			}
			else
			{
				UBlueprint* AnimBP = LoadObject<UBlueprint>(nullptr, TEXT("/Game/Characters/Mannequins/Anims/Unarmed/ABP_Unarmed.ABP_Unarmed"));
				if (AnimBP && AnimBP->GeneratedClass)
				{
					EnemyMesh->SetAnimInstanceClass(Cast<UClass>(AnimBP->GeneratedClass));
				}
				else
				{
					UE_LOG(LogTemp, Warning, TEXT("[CyberRuinBuildAssets] 找不到 ABP_Unarmed，%s 将没有动画"), *AssetName);
				}
			}

			// 对齐胶囊体：12-13 实例归一后体型全在 BP 里（mesh 缩放 + 大胶囊），源 BP 的位置是
			// 1× 网格 + 88 半高时代的偏移不再匹配——位置改用通用公式：模型底部贴胶囊底部
			// （适配原点在脚底/在模型中心的两种导入习惯——Catwalk 审计官原点在模型中心
			// Z[-12,12]，Manny/Chen 原点在脚底 Z[0,H]，公式两者通吃）。
			// 朝向：队友源 BP 调好的值优先——12-15 修复：3375afc 烘自定义胶囊后源 BP 路径被
			// CapsuleHalfHeight<=0 条件短路，硬编码 -90°（Manny 模板惯例）套在陈昊天模型上
			// → 裁决者模型在胶囊里横 90°，AI 正对人但模型侧对（两关均现）；无源 BP 才回退 -90°
			FVector MeshRelativeLocation = FVector::ZeroVector;
			FRotator MeshRelativeRotation = FRotator(0.f, -90.f, 0.f); // 回退：模板角色朝向（UE 惯例 -90° 偏转）
			bool bHasSourceRotation = false;
			if (!MeshTransformSourceBP.IsEmpty())
			{
				FVector SourceLocation;
				FRotator SourceRotation;
				if (GetMeshTransformFromBP(MeshTransformSourceBP, SourceLocation, SourceRotation))
				{
					MeshRelativeRotation = SourceRotation;
					bHasSourceRotation = true;
				}
			}
			const float CapsuleHalf = EnemyCharCDO->GetCapsuleComponent()
				? EnemyCharCDO->GetCapsuleComponent()->GetUnscaledCapsuleHalfHeight() : 88.f;
			const FBoxSphereBounds MeshBounds = MeshToBake->GetBounds();
			const float MeshBottom = (MeshBounds.Origin.Z - MeshBounds.BoxExtent.Z) * FMath::Max(MeshScale, 0.1f);
			MeshRelativeLocation = FVector(0.f, 0.f, -CapsuleHalf - MeshBottom);
			UE_LOG(LogTemp, Display, TEXT("[CyberRuinBuildAssets] %s mesh 朝向=%s（%s）相对Z=%.1f"),
				*AssetName, *MeshRelativeRotation.ToString(),
				bHasSourceRotation ? TEXT("源BP") : TEXT("回退-90°"), MeshRelativeLocation.Z);
			EnemyMesh->SetRelativeLocation(MeshRelativeLocation, false);
			EnemyMesh->SetRelativeRotation(MeshRelativeRotation, false);

			// 体型区分（只缩 Mesh 不缩胶囊，寻路/碰撞与已验证基线完全一致）：掠食者矮壮、裁决者魁梧、审计官高大
			EnemyMesh->SetRelativeScale3D(FVector(FMath::Max(MeshScale, 0.1f)));
		}
		else
		{
			UE_LOG(LogTemp, Warning, TEXT("[CyberRuinBuildAssets] 缺少 SKM_Manny_Simple，%s 将没有实体外观"), *AssetName);
		}
	}

	// 头顶彩色名牌：同皮四怪在测试关靠名牌分清谁是谁（Z 随体型抬升）
	AddOrUpdateNameTag(EnemyBP, LabelText, LabelColor, 60.f + 130.f * FMath::Max(MeshScale, 0.1f));

	FKismetEditorUtilities::CompileBlueprint(EnemyBP);
	return EnemyBP;
}

UBlueprint* UCyberRuinBuildAssetsCommandlet::BuildSwarmDroneBlueprint()
{
	UBlueprint* DroneBP = GetOrCreateBlueprint(
		ASwarmDrone::StaticClass(), TEXT("/Game/XuTang/BP_Drone"), TEXT("BP_Drone"));
	if (!DroneBP)
	{
		UE_LOG(LogTemp, Error, TEXT("[CyberRuinBuildAssets] 建 BP_Drone 失败"));
		return nullptr;
	}

	// CDO 烘焙正式外观：陈昊天 swarm 模型 + ABP_Swarm（找不到日志提示；模型主体偏小，×1.8 放大配 50cm 碰撞球）
	if (ASwarmDrone* DroneCDO = Cast<ASwarmDrone>(DroneBP->GeneratedClass->GetDefaultObject()))
	{
		USkeletalMesh* SwarmMesh = LoadObject<USkeletalMesh>(nullptr, TEXT("/Game/Chen/Monsters/swarm/swarm_move"));
		UBlueprint* SwarmABP = LoadObject<UBlueprint>(nullptr, TEXT("/Game/Chen/Monsters/swarm/ABP_Swarm.ABP_Swarm"));
		if (SwarmMesh && DroneCDO->Mesh)
		{
			DroneCDO->Mesh->SetSkeletalMesh(SwarmMesh, false);
			DroneCDO->Mesh->SetRelativeScale3D(FVector(1.8f));
			// swarm 模型几何悬空（包围盒 Z[59,170]，原点在模型下方）：把模型中心拉回 Actor 原点，
			// 否则视觉主体悬在无人机碰撞球上方 1m 处
			DroneCDO->Mesh->SetRelativeLocation(FVector(0.f, 0.f, -SwarmMesh->GetBounds().Origin.Z * 1.8f), false);
			if (SwarmABP && SwarmABP->GeneratedClass)
			{
				DroneCDO->Mesh->SetAnimInstanceClass(Cast<UClass>(SwarmABP->GeneratedClass));
			}
			UE_LOG(LogTemp, Display, TEXT("[CyberRuinBuildAssets] BP_Drone 换装陈昊天 swarm 模型 ×1.8（中心对齐 Actor）%s"),
				SwarmABP ? TEXT(" + ABP_Swarm") : TEXT("（ABP_Swarm 缺失，无动画）"));
		}
		else
		{
			UE_LOG(LogTemp, Warning, TEXT("[CyberRuinBuildAssets] 找不到陈昊天 swarm 模型，无人机无外观（骨骼组件挂不了静态立方体）"));
		}
	}
	FKismetEditorUtilities::CompileBlueprint(DroneBP);
	return DroneBP;
}

UBlueprint* UCyberRuinBuildAssetsCommandlet::BuildSwarmHiveBlueprint(UBlueprint* InDroneBlueprint)
{
	UBlueprint* HiveBP = GetOrCreateBlueprint(
		ASwarmHive::StaticClass(), TEXT("/Game/XuTang/BP_SwarmHive"), TEXT("BP_SwarmHive"));
	if (!HiveBP)
	{
		UE_LOG(LogTemp, Error, TEXT("[CyberRuinBuildAssets] 建 BP_SwarmHive 失败"));
		return nullptr;
	}

	// DroneClass C++ 缺省为空——BeginPlay SpawnDrones 全靠它，必须显式赋值
	if (ASwarmHive* HiveCDO = Cast<ASwarmHive>(HiveBP->GeneratedClass->GetDefaultObject()))
	{
		HiveCDO->DroneClass = Cast<UClass>(InDroneBlueprint->GeneratedClass);
	}
	// 蜂群锚点也挂名牌，测试关一眼认出封锁区
	AddOrUpdateNameTag(HiveBP, TEXT("SwarmHive"), FColor(0, 255, 120), 160.f);
	FKismetEditorUtilities::CompileBlueprint(HiveBP);
	return HiveBP;
}

namespace
{
	/** 探查辅助：反射打印一个 BP 类的父类/接口/属性/函数签名（含参数与返回值类型） */
	void DumpClassDeps(const FString& ClassPath)
	{
		UClass* Cls = LoadObject<UClass>(nullptr, *ClassPath);
		if (!Cls)
		{
			UE_LOG(LogTemp, Warning, TEXT("[Probe] 加载失败: %s"), *ClassPath);
			return;
		}
		UE_LOG(LogTemp, Display, TEXT("[Probe] ===== %s ===== 父类=%s"), *Cls->GetName(), *Cls->GetSuperClass()->GetName());
		for (const FImplementedInterface& II : Cls->Interfaces)
		{
			UE_LOG(LogTemp, Display, TEXT("[Probe]   实现接口: %s"), *II.Class->GetName());
		}
		for (TFieldIterator<FProperty> It(Cls, EFieldIteratorFlags::ExcludeSuper); It; ++It)
		{
			UE_LOG(LogTemp, Display, TEXT("[Probe]   属性: %s %s"), *It->GetClass()->GetName(), *It->GetName());
		}
		for (TFieldIterator<UFunction> It(Cls, EFieldIteratorFlags::ExcludeSuper); It; ++It)
		{
			UFunction* Fn = *It;
			FString Params;
			for (TFieldIterator<FProperty> PIt(Fn, EFieldIteratorFlags::ExcludeSuper); PIt; ++PIt)
			{
				const TCHAR* Sep = Params.IsEmpty() ? TEXT("") : TEXT(", ");
				if (PIt->HasAnyPropertyFlags(CPF_ReturnParm))
				{
					Params += FString::Printf(TEXT("%s-> %s %s"), Sep, *PIt->GetClass()->GetName(), *PIt->GetName());
				}
				else
				{
					Params += FString::Printf(TEXT("%s%s %s"), Sep, *PIt->GetClass()->GetName(), *PIt->GetName());
				}
			}
			UE_LOG(LogTemp, Display, TEXT("[Probe]   函数: %s(%s)"), *Fn->GetName(), *Params);
		}
	}

	/** 探查辅助：打印 UserDefinedEnum 全部值名 */
	void DumpEnumDeps(const FString& EnumPath)
	{
		UEnum* Enum = LoadObject<UEnum>(nullptr, *EnumPath);
		if (!Enum)
		{
			UE_LOG(LogTemp, Warning, TEXT("[Probe] 枚举加载失败: %s"), *EnumPath);
			return;
		}
		UE_LOG(LogTemp, Display, TEXT("[Probe] ===== %s ====="), *Enum->GetName());
		for (int32 i = 0; i < Enum->NumEnums(); ++i)
		{
			UE_LOG(LogTemp, Display, TEXT("[Probe]   [%d] %s"), i, *Enum->GetNameStringByIndex(i));
		}
	}

	/** 探查辅助：打印 SkeletalMesh 真实体型（根骨骼 bind Z 是比例铁证：180cm 人形髋部 ≈90-100，24cm 比例 ≈12） */
	void DumpMeshSize(const FString& MeshPath)
	{
		USkeletalMesh* Mesh = LoadObject<USkeletalMesh>(nullptr, *MeshPath);
		if (!Mesh)
		{
			UE_LOG(LogTemp, Warning, TEXT("[Probe] 网格体加载失败: %s"), *MeshPath);
			return;
		}
		const FBoxSphereBounds& Bounds = Mesh->GetBounds();
		float RootBindZ = -1.f;
		FString RootBoneName;
		{
			const FReferenceSkeleton& RefSkel = Mesh->GetRefSkeleton();
			const TArray<FTransform>& RawPose = RefSkel.GetRefBonePose();
			if (RawPose.Num() > 0)
			{
				RootBindZ = RawPose[0].GetTranslation().Z;
				RootBoneName = RefSkel.GetBoneName(0).ToString();
			}
		}
		UE_LOG(LogTemp, Display, TEXT("[Probe] %s: 包围盒高 %.0fcm（原点Z %.1f，Z范围[%.0f, %.0f]）根骨骼 %s bindZ=%.1f"),
			*Mesh->GetName(), Bounds.BoxExtent.Z * 2.0, Bounds.Origin.Z,
			Bounds.Origin.Z - Bounds.BoxExtent.Z, Bounds.Origin.Z + Bounds.BoxExtent.Z,
			*RootBoneName, RootBindZ);
	}

	/** 探查辅助：dump 一个 EditorNode 的实例数据全部属性（名字=值 行）。
	 *  原生任务参数在 Instance（FInstancedStruct）；蓝图节点才走 InstanceObject（UObject） */
	void DumpStateTreeNode(const FStateTreeEditorNode& Node, const TCHAR* Prefix)
	{
		const UScriptStruct* TaskStruct = Node.Node.GetScriptStruct();
		const FInstancedStruct& Inst = Node.Instance;
		const UScriptStruct* InstStruct = Inst.GetScriptStruct();
		if (InstStruct && Inst.GetMemory())
		{
			UE_LOG(LogTemp, Display, TEXT("[Probe]   %s%s / 实例 %s"),
				Prefix, TaskStruct ? *TaskStruct->GetName() : TEXT("?"), *InstStruct->GetName());
			for (const FProperty* Prop = InstStruct->PropertyLink; Prop; Prop = Prop->PropertyLinkNext)
			{
				FString Value;
				Prop->ExportTextItem_InContainer(Value, Inst.GetMemory(), nullptr, nullptr, PPF_None);
				UE_LOG(LogTemp, Display, TEXT("[Probe]     %s=%s"), *Prop->GetName(), *Value);
			}
			return;
		}
		const UObject* Obj = Node.InstanceObject;
		UE_LOG(LogTemp, Display, TEXT("[Probe]   %s%s"), Prefix, Obj ? *Obj->GetName() : TEXT("<无实例数据>"));
		if (Obj)
		{
			for (const FProperty* Prop = Obj->GetClass()->PropertyLink; Prop; Prop = Prop->PropertyLinkNext)
			{
				FString Value;
				Prop->ExportTextItem_InContainer(Value, Obj, nullptr, nullptr, PPF_None);
				UE_LOG(LogTemp, Display, TEXT("[Probe]     %s=%s"), *Prop->GetName(), *Value);
			}
		}
	}

	/** 探查辅助：递归 dump 一个状态的任务 + 转换条件参数 */
	void DumpStateTreeWalk(UStateTreeState* State)
	{
		if (!State)
		{
			return;
		}
		UE_LOG(LogTemp, Display, TEXT("[Probe] 状态[%s] 任务%d 转换%d"),
			*State->Name.ToString(), State->Tasks.Num(), State->Transitions.Num());
		for (const FStateTreeEditorNode& TaskNode : State->Tasks)
		{
			DumpStateTreeNode(TaskNode, TEXT("任务 "));
		}
		for (const FStateTreeTransition& Trans : State->Transitions)
		{
			UE_LOG(LogTemp, Display, TEXT("[Probe]   转换→%s（触发 %d）"),
				*Trans.State.Name.ToString(), static_cast<int32>(Trans.Trigger));
			for (const FStateTreeEditorNode& CondNode : Trans.Conditions)
			{
				DumpStateTreeNode(CondNode, TEXT("    条件 "));
			}
		}
		for (UStateTreeState* Child : State->Children)
		{
			DumpStateTreeWalk(Child);
		}
	}

	/** 探查辅助：dump StateTree 全部状态/任务/转换条件的 InstanceData 参数（12-15 对照洪手改 ST_Predator 用） */
	void DumpStateTreeParams(const FString& AssetPath)
	{
		UStateTree* Tree = LoadObject<UStateTree>(nullptr, *AssetPath);
		if (!Tree)
		{
			UE_LOG(LogTemp, Warning, TEXT("[Probe] StateTree 加载失败: %s"), *AssetPath);
			return;
		}
		UStateTreeEditorData* Ed = Cast<UStateTreeEditorData>(Tree->EditorData.Get());
		if (!Ed)
		{
			UE_LOG(LogTemp, Warning, TEXT("[Probe] %s 无 EditorData"), *AssetPath);
			return;
		}
		UE_LOG(LogTemp, Display, TEXT("[Probe] ===== %s 全参数 ====="), *Tree->GetName());
		for (UStateTreeState* Root : Ed->SubTrees)
		{
			DumpStateTreeWalk(Root);
		}
	}

	/** 测试关卡专用 GameMode（12-16 用户定稿：测试关卡不掉血、不倒计时）。
	 *  背景：全局 BP_ThirdPersonGameMode 被 main 融合的对局撤离系统接管——
	 *  PlayerControllerClass=BP_ThirdPersonPlayerController（BeginPlay 建 WBP_Countdown 倒计时 → 归零 OpenLevel 回主菜单），
	 *  DefaultPawn=BP_Player（徐 R6 生命系统：怪打玩家真掉血 + 死亡表现）。测试关卡全中招：~3 分钟被踢回主菜单 + 玩家会死。
	 *  定稿：Pawn 换回 BP_ThirdPersonCharacter（不实现 BPI_Damageable，怪打玩家只打日志不掉血，且带玩家自己的武器/瞄准/换弹），
	 *  PlayerController 用 ACyberTestPlayerController（C++：挂同款 IMC 键位、无倒计时链）。 */
	UBlueprint* BuildTestGameMode()
	{
		UBlueprint* GM = GetOrCreateBlueprint(AGameModeBase::StaticClass(), TEXT("/Game/XuTang/BP_TestGameMode"), TEXT("BP_TestGameMode"));
		if (!GM)
		{
			UE_LOG(LogTemp, Error, TEXT("[TestGameMode] 蓝图创建失败"));
			return nullptr;
		}
		UClass* TestPawnClass = LoadClass<APawn>(nullptr,
			TEXT("/Game/ThirdPerson/Blueprints/BP_ThirdPersonCharacter.BP_ThirdPersonCharacter_C"));
		if (!TestPawnClass)
		{
			UE_LOG(LogTemp, Error, TEXT("[TestGameMode] BP_ThirdPersonCharacter_C 加载失败"));
			return nullptr;
		}
		if (AGameModeBase* GM_CDO = Cast<AGameModeBase>(GM->GeneratedClass->GetDefaultObject()))
		{
			GM_CDO->DefaultPawnClass = TestPawnClass;
			// PlayerController：C++ 测试 PC（挂 IMC_Default/IMC_MouseLook 键位、无倒计时）——
			// 项目键位 IMC 挂在 BP_ThirdPersonPlayerController 上而非角色上（12-16 实锤），
			// 引擎默认 APlayerController 不挂 IMC = 键位全断（用户 PIE 实锤"没法操控人物"）
			GM_CDO->PlayerControllerClass = ACyberTestPlayerController::StaticClass();
		}
		FKismetEditorUtilities::CompileBlueprint(GM);
		return GM;
	}

	/** 测试关卡 override GameMode（12-16 用户定稿）：六单怪关 + L_Test_AI 综合关 WorldSettings 指向 BP_TestGameMode。
	 *  顺手重贴故障体实例（12-16 胶囊半高 330→220 后 Z 必须同步降，否则悬空 110cm——掠食者 b0c37bd 同款教训：
	 *  实例 Z 依赖胶囊半高，两者必须同步；导航投影法 Z = 导航面 + 新半高，幂等，每次烘焙自动保持贴地） */
	bool ApplyTestGameModeToMaps(UClass* TestGameModeClass)
	{
		if (!TestGameModeClass)
		{
			return false;
		}
		// 故障体实例重贴参数：与烘焙段 BuildEnemyPawn 胶囊半高一致（220 = 本体 440 一半）
		constexpr float GlitchCapsuleHalfHeight = 220.f;
		UClass* GlitchClass = LoadObject<UClass>(nullptr, TEXT("/Game/XuTang/BP_Enemy_Glitch.BP_Enemy_Glitch_C"));
		const TCHAR* TestMaps[] = {
			TEXT("/Game/XuTang/L_Test_Sentinel"),
			TEXT("/Game/XuTang/L_Test_Predator"),
			TEXT("/Game/XuTang/L_Test_Glitch"),
			TEXT("/Game/XuTang/L_Test_Auditor"),
			TEXT("/Game/XuTang/L_Test_Arbiter"),
			TEXT("/Game/XuTang/L_Test_SwarmHive"),
			TEXT("/Game/XuTang/L_Test_AI"),
		};
		for (const TCHAR* MapPackage : TestMaps)
		{
			// commandlet 无 UI：bShowProgress=false
			if (!FEditorFileUtils::LoadMap(MapPackage, /*bLoadAsTemplate=*/false, /*bShowProgress=*/false))
			{
				UE_LOG(LogTemp, Error, TEXT("[TestGameMode] 关卡加载失败：%s"), MapPackage);
				return false;
			}
			UWorld* World = GEditor ? GEditor->GetEditorWorldContext().World() : nullptr;
			AWorldSettings* Settings = World ? World->GetWorldSettings() : nullptr;
			if (!Settings)
			{
				UE_LOG(LogTemp, Error, TEXT("[TestGameMode] %s 无 WorldSettings"), MapPackage);
				return false;
			}
			Settings->DefaultGameMode = TestGameModeClass;
			World->MarkPackageDirty();

			// 故障体实例重贴（L_Test_Glitch 内嵌实例 + L_Test_AI ExternalActor 实例，其他关遍历为空零开销）
			if (World && GlitchClass)
			{
				if (UNavigationSystemV1* NavSys = FNavigationSystem::GetCurrent<UNavigationSystemV1>(World))
				{
					for (TActorIterator<AActor> It(World, GlitchClass); It; ++It)
					{
						AActor* GlitchActor = *It;
						FNavLocation Projected;
						if (NavSys->ProjectPointToNavigation(GlitchActor->GetActorLocation(), Projected, FVector(500.f, 500.f, 500.f)))
						{
							const FVector OldLoc = GlitchActor->GetActorLocation();
							const float NewZ = Projected.Location.Z + GlitchCapsuleHalfHeight;
							if (!FMath::IsNearlyEqual(OldLoc.Z, NewZ, 1.f))
							{
								GlitchActor->SetActorLocation(FVector(OldLoc.X, OldLoc.Y, NewZ));
								GlitchActor->MarkPackageDirty();
								UE_LOG(LogTemp, Display, TEXT("[TestGameMode] %s 故障体实例重贴 Z %.0f → %.0f（导航面 %.0f + 半高 %.0f）"),
									MapPackage, OldLoc.Z, NewZ, Projected.Location.Z, GlitchCapsuleHalfHeight);
							}
						}
					}
				}
			}

			const FString MapFilename = FPackageName::LongPackageNameToFilename(MapPackage, FPackageName::GetMapPackageExtension());
			const bool bSaved = FEditorFileUtils::SaveMap(World, MapFilename);
			UE_LOG(LogTemp, Display, TEXT("[TestGameMode] %s → BP_TestGameMode %s"),
				MapPackage, bSaved ? TEXT("已保存") : TEXT("保存失败！"));
			if (!bSaved)
			{
				return false;
			}
		}
		return true;
	}

	/** WhiteBox_Level_XuTang 布防（12-16 用户定稿随机刷怪）：铺导航范围 + 摆随机刷怪导演 + 构建导航。
	 *  幂等：已有 NavMeshBoundsVolume / Director 不重摆；导航每次重建（tiles 与几何保持一致）。
	 *  关卡原本无导航（只有 AbstractNavData 占位）——怪物寻路/随机出生点校验都依赖导航，硬前置在此铺。 */
	bool SetupWhiteBoxLevel()
	{
		const TCHAR* MapPackage = TEXT("/Game/XuTang/WhiteBoxScene/WhiteBox_Level_XuTang");
		if (!FEditorFileUtils::LoadMap(MapPackage, /*bLoadAsTemplate=*/false, /*bShowProgress=*/false))
		{
			UE_LOG(LogTemp, Error, TEXT("[WhiteBox] 关卡加载失败：%s"), MapPackage);
			return false;
		}
		UWorld* World = GEditor ? GEditor->GetEditorWorldContext().World() : nullptr;
		if (!World)
		{
			UE_LOG(LogTemp, Error, TEXT("[WhiteBox] 无编辑世界"));
			return false;
		}

		// 1) 导航范围：三层几何并集（探查实锤 X[-92490,63386] Y[-82597,63313] Z[-25000,35000]）
		bool bHasNavVolume = false;
		for (TActorIterator<ANavMeshBoundsVolume> It(World); It; ++It)
		{
			bHasNavVolume = true;
			break;
		}
		if (!bHasNavVolume)
		{
			const FVector Center(-14552.f, -9642.f, 5000.f);
			ANavMeshBoundsVolume* Volume = World->SpawnActor<ANavMeshBoundsVolume>(Center, FRotator::ZeroRotator);
			if (Volume)
			{
				// 程序化建 brush（照 UActorFactory::CreateBrushForVolumeActor 先例——编辑器放置流程的代码版）：
				// CubeBuilder 全尺寸 = 三层几何并集 X[-92490,63386] Y[-82597,63313] Z[-25000,35000]（探查实锤）
				UCubeBuilder* Builder = NewObject<UCubeBuilder>();
				Builder->X = 155876.f;
				Builder->Y = 145910.f;
				Builder->Z = 60000.f;
				Builder->Hollow = 0;
				Volume->PreEditChange(nullptr);
				const EObjectFlags ObjectFlags = Volume->GetFlags() & (RF_Transient | RF_Transactional);
				Volume->PolyFlags = 0;
				Volume->Brush = NewObject<UModel>(Volume, NAME_None, ObjectFlags);
				Volume->Brush->Initialize(nullptr, true);
				Volume->Brush->Polys = NewObject<UPolys>(Volume->Brush, NAME_None, ObjectFlags);
				Volume->GetBrushComponent()->Brush = Volume->Brush;
				Volume->BrushBuilder = DuplicateObject<UBrushBuilder>(Builder, Volume);
				Builder->Build(World, Volume);
				FBSPOps::csgPrepMovingBrush(Volume);
				UE_LOG(LogTemp, Display, TEXT("[WhiteBox] NavMeshBoundsVolume 已铺（中心 %s 尺寸 %.0f×%.0f×%.0f）"),
					*Center.ToCompactString(), Builder->X, Builder->Y, Builder->Z);
			}
		}

		// 2) 随机刷怪导演：每次烘焙删旧重摆——配置唯一来源在 C++ 构造里，重摆刷新 CDO 默认值，
		// 防旧实例把历史值钉在关卡序列化里（改布局只改 Director 代码 + 重烘焙）
		{
			TArray<AActor*> OldDirectors;
			for (TActorIterator<AActor> It(World, ACyberRandomEnemyDirector::StaticClass()); It; ++It)
			{
				OldDirectors.Add(*It);
			}
			for (AActor* Old : OldDirectors)
			{
				World->DestroyActor(Old, false);
			}
			ACyberRandomEnemyDirector* Director =
				World->SpawnActor<ACyberRandomEnemyDirector>(FVector::ZeroVector, FRotator::ZeroRotator);
			if (Director)
			{
				UE_LOG(LogTemp, Display, TEXT("[WhiteBox] 随机刷怪导演已重摆（顶层 %d~%d / 二层 %d~%d / 底层审计官居中）"),
					Director->TopMinCount, Director->TopMaxCount, Director->MidMinCount, Director->MidMaxCount);
			}
		}

		// 3) 构建导航（同步；Recast 在有几何处生成 tiles，空区不生成）
		if (UNavigationSystemV1* NavSys = FNavigationSystem::GetCurrent<UNavigationSystemV1>(World))
		{
			// World Partition 关卡异步加载时导航被 AsyncLoadLock 锁住（等资产编译事件由 ticker 解锁——
			// commandlet 无 ticker 永等不到，12-16 实锤"NOT building because locked flags 0x20"）：
			// 手动解锁（NoRebuild 动作）再同步 Build
			NavSys->RemoveNavigationBuildLock(ENavigationBuildLock::AsyncLoadLock,
				UNavigationSystemV1::ELockRemovalRebuildAction::NoRebuild);
			const double BuildStart = FPlatformTime::Seconds();
			NavSys->Build();
			UE_LOG(LogTemp, Display, TEXT("[WhiteBox] 导航构建完成（%.1fs）"), FPlatformTime::Seconds() - BuildStart);
		}

		// 4) 保存
		const FString MapFilename = FPackageName::LongPackageNameToFilename(MapPackage, FPackageName::GetMapPackageExtension());
		const bool bSaved = FEditorFileUtils::SaveMap(World, MapFilename);
		UE_LOG(LogTemp, Display, TEXT("[WhiteBox] %s %s"), MapPackage, bSaved ? TEXT("布防已保存") : TEXT("保存失败！"));
		return bSaved;
	}
}

int32 UCyberRuinBuildAssetsCommandlet::ProbeDependencies()
{
	UE_LOG(LogTemp, Display, TEXT("[Probe] ===== 依赖探查开始 ====="));

	// 接口签名（怪→玩家伤害 / 物资 / 交互）
	DumpClassDeps(TEXT("/Game/Core/Interfaces/BPI_Damageable.BPI_Damageable_C"));
	DumpClassDeps(TEXT("/Game/Core/Interfaces/BPI_InventoryHolder.BPI_InventoryHolder_C"));
	DumpClassDeps(TEXT("/Game/Core/Interfaces/BPI_Interactable.BPI_Interactable_C"));

	// 枚举值（对局流程 / 审计官阶段 / 敌人类型 / 撤离结果）
	DumpEnumDeps(TEXT("/Game/Core/Types/E_GameFlowState.E_GameFlowState"));
	DumpEnumDeps(TEXT("/Game/Core/Types/E_AuditorPhase.E_AuditorPhase"));
	DumpEnumDeps(TEXT("/Game/Core/Types/E_EnemyType.E_EnemyType"));
	DumpEnumDeps(TEXT("/Game/Core/Types/E_ExtractionResult.E_ExtractionResult"));

	// 基类与管理者（撤离点 / 玩家基类 / 敌人基类 / GameState / GameMode）
	DumpClassDeps(TEXT("/Game/Core/BaseClasses/BP_BaseExtractionPoint.BP_BaseExtractionPoint_C"));
	DumpClassDeps(TEXT("/Game/Core/BaseClasses/BP_BaseCharacter.BP_BaseCharacter_C"));
	DumpClassDeps(TEXT("/Game/Core/BaseClasses/BP_BaseEnemy.BP_BaseEnemy_C"));
	DumpClassDeps(TEXT("/Game/Core/Managers/BP_CyberRelicGameState.BP_CyberRelicGameState_C"));
	DumpClassDeps(TEXT("/Game/Core/Managers/BP_CyberRelicGameMode.BP_CyberRelicGameMode_C"));

	// 玩家 Pawn 候选（确认谁实现了 BPI_Damageable，怪打谁）
	DumpClassDeps(TEXT("/Game/XuTang/Characters/BP_Player.BP_Player_C"));
	DumpClassDeps(TEXT("/Game/ThirdPerson/Blueprints/BP_ThirdPersonCharacter.BP_ThirdPersonCharacter_C"));

	// 物资系统（审计官偷遗物钩子的目标侧）
	DumpClassDeps(TEXT("/Game/XuTang/Items/BP_InventoryComponent.BP_InventoryComponent_C"));
	DumpClassDeps(TEXT("/Game/XuTang/Items/BPI_LootInteractable.BPI_LootInteractable_C"));

	// 网格体真实体型（换皮比例校准：根骨骼 bind Z 判导入单位是否出错）
	DumpMeshSize(TEXT("/Game/Characters/Mannequins/Meshes/SKM_Manny_Simple"));
	DumpMeshSize(TEXT("/Game/Chen/Monsters/sentry/sentry_body"));
	DumpMeshSize(TEXT("/Game/Chen/Monsters/predator/predator_walk"));
	DumpMeshSize(TEXT("/Game/Chen/Monsters/arbiter/arbiter_move"));
	DumpMeshSize(TEXT("/Game/Chen/Monsters/glitch/glitch_walk"));
	DumpMeshSize(TEXT("/Game/Chen/Monsters/glitch_new/glitch_12_7_mesh"));
	DumpMeshSize(TEXT("/Game/Chen/Monsters/swarm/swarm_move"));
	DumpMeshSize(TEXT("/Game/Hong/Auditor/Catwalk_Idle_02"));

	// 网格体朝向对照（12-15 裁决者侧对根因确认：源 BP 调好的朝向 vs 烘焙 CDO 实际朝向）
	{
		const TCHAR* SourceBPPaths[] = {
			TEXT("/Game/Chen/Monsters/sentry/BP_Sentry.BP_Sentry"),
			TEXT("/Game/Chen/Monsters/predator/BP_Predator.BP_Predator"),
			TEXT("/Game/Chen/Monsters/arbiter/BP_Arbiter.BP_Arbiter"),
			TEXT("/Game/Chen/Monsters/glitch/BP_Glitch.BP_Glitch"),
			TEXT("/Game/Chen/Monsters/glitch_new/BP_Glitch.BP_Glitch"),
		};
		for (const TCHAR* BPPath : SourceBPPaths)
		{
			UBlueprint* SrcBP = LoadObject<UBlueprint>(nullptr, BPPath);
			const ACharacter* SrcCDO = SrcBP && SrcBP->GeneratedClass
				? Cast<ACharacter>(SrcBP->GeneratedClass->GetDefaultObject()) : nullptr;
			const USkeletalMeshComponent* SrcMesh = SrcCDO ? SrcCDO->GetMesh() : nullptr;
			UE_LOG(LogTemp, Display, TEXT("[Probe] 源BP %s mesh朝向 %s 相对Z %.1f"),
				BPPath, SrcMesh ? *SrcMesh->GetRelativeRotation().ToString() : TEXT("<无mesh>"),
				SrcMesh ? SrcMesh->GetRelativeLocation().Z : 0.f);
		}
		const TCHAR* BakedBPPaths[] = {
			TEXT("/Game/XuTang/BP_Enemy_Sentinel.BP_Enemy_Sentinel"),
			TEXT("/Game/XuTang/BP_Enemy_Predator.BP_Enemy_Predator"),
			TEXT("/Game/XuTang/BP_Enemy_Arbiter.BP_Enemy_Arbiter"),
			TEXT("/Game/XuTang/BP_Enemy_Glitch.BP_Enemy_Glitch"),
			TEXT("/Game/XuTang/BP_Enemy_Auditor.BP_Enemy_Auditor"),
		};
		for (const TCHAR* BPPath : BakedBPPaths)
		{
			UBlueprint* BakedBP = LoadObject<UBlueprint>(nullptr, BPPath);
			const ACharacter* BakedCDO = BakedBP && BakedBP->GeneratedClass
				? Cast<ACharacter>(BakedBP->GeneratedClass->GetDefaultObject()) : nullptr;
			const USkeletalMeshComponent* BakedMesh = BakedCDO ? BakedCDO->GetMesh() : nullptr;
			UE_LOG(LogTemp, Display, TEXT("[Probe] 烘焙BP %s mesh朝向 %s 相对Z %.1f"),
				BPPath, BakedMesh ? *BakedMesh->GetRelativeRotation().ToString() : TEXT("<无mesh>"),
				BakedMesh ? BakedMesh->GetRelativeLocation().Z : 0.f);
		}
	}

	// StateTree 全参数 dump（12-15：洪 856e76c 手改了烘焙资产 ST_Predator——重烘焙前把他的调参倒进 commandlet）
	DumpStateTreeParams(TEXT("/Game/XuTang/ST_Predator.ST_Predator"));

	// L_Test_AI 已摆实例的真实状态（实例固化的 mesh/scale 是否跟上了新 CDO）
	{
		const TCHAR* InstancePaths[] = {
			TEXT("/Game/__ExternalActors__/XuTang/L_Test_AI/0/4H/KSAH532OP3GLFS7WMIVNSK"), // 审计官
		};
		for (const TCHAR* PkgPath : InstancePaths)
		{
			UPackage* Pkg = LoadPackage(nullptr, PkgPath, LOAD_None);
			if (!Pkg)
			{
				UE_LOG(LogTemp, Warning, TEXT("[Probe] 实例包加载失败: %s"), PkgPath);
				continue;
			}
			for (TObjectIterator<AActor> It; It; ++It)
			{
				AActor* Placed = *It;
				if (Placed->GetOutermost() != Pkg)
				{
					continue;
				}
				UE_LOG(LogTemp, Display, TEXT("[Probe] 实例 %s（类 %s）"),
					*Placed->GetName(), *Placed->GetClass()->GetName());
				TInlineComponentArray<USkeletalMeshComponent*> Meshes(Placed);
				for (const USkeletalMeshComponent* PlacedMesh : Meshes)
				{
					UE_LOG(LogTemp, Display, TEXT("[Probe]   实例 mesh=%s scale=%.2f 相对Z=%.1f"),
						*GetNameSafe(PlacedMesh->GetSkeletalMeshAsset()),
						PlacedMesh->GetRelativeScale3D().X,
						PlacedMesh->GetRelativeLocation().Z);
				}
				if (Meshes.Num() == 0)
				{
					UE_LOG(LogTemp, Display, TEXT("[Probe]   实例无骨骼网格体组件"));
				}
			}
		}
	}

	// WhiteBox_Level_XuTang 结构探查（12-16 随机刷怪可行性评估）：
	// 加载关卡 dump 全 Actor 类名分布 + StaticMeshActor/BlockingVolume 的 Z 直方图（层结构判断）
	if (FEditorFileUtils::LoadMap(TEXT("/Game/XuTang/WhiteBoxScene/WhiteBox_Level_XuTang"), /*bLoadAsTemplate=*/false, /*bShowProgress=*/false))
	{
		UWorld* WhiteBoxWorld = GEditor ? GEditor->GetEditorWorldContext().World() : nullptr;
		if (WhiteBoxWorld)
		{
			TMap<FString, int32> ClassCounts;
			TMap<FString, TMap<int32, int32>> ClassZBuckets;
			FBox MapBounds(ForceInit);
			for (TActorIterator<AActor> It(WhiteBoxWorld); It; ++It)
			{
				AActor* Actor = *It;
				const FString ClassName = Actor->GetClass()->GetName();
				++ClassCounts.FindOrAdd(ClassName);
				ClassZBuckets.FindOrAdd(ClassName).FindOrAdd(FMath::FloorToInt(Actor->GetActorLocation().Z / 500.f)) += 1;
				MapBounds += Actor->GetComponentsBoundingBox();
			}
			UE_LOG(LogTemp, Display, TEXT("[Probe] ===== WhiteBox_Level_XuTang 结构 ====="));
			UE_LOG(LogTemp, Display, TEXT("[Probe] 全图包围盒 %s"), *MapBounds.ToString());
			for (const TPair<FString, int32>& Pair : ClassCounts)
			{
				UE_LOG(LogTemp, Display, TEXT("[Probe] WhiteBox Actor %s ×%d"), *Pair.Key, Pair.Value);
			}
			// 层结构：几何体（StaticMeshActor/BlockingVolume）的 Z 分布直方图（500cm 分桶）
			// 12-16 修正：区间标签用 Key×500 实算（原 %d00 格式把 500cm 桶打成 100cm 标签，读数缩小 5 倍——
			// 顶层 6270 被误读成 1200，用户实锤纠正）
			for (const TPair<FString, TMap<int32, int32>>& Pair : ClassZBuckets)
			{
				if (Pair.Key != TEXT("StaticMeshActor") && Pair.Key != TEXT("BlockingVolume"))
				{
					continue;
				}
				for (const TPair<int32, int32>& Bucket : Pair.Value)
				{
					UE_LOG(LogTemp, Display, TEXT("[Probe] WhiteBox %s Z[%d, %d) ×%d"),
						*Pair.Key, Bucket.Key * 500, (Bucket.Key + 1) * 500, Bucket.Value);
				}
			}
			// 三层 XY 包围盒（12-16 随机刷怪：采样范围 + 底层审计官中心）——只统计各层地板主体桶
			{
				FBox TopXY(ForceInit), MidXY(ForceInit), BottomXY(ForceInit);
				for (TActorIterator<AStaticMeshActor> It(WhiteBoxWorld); It; ++It)
				{
					AStaticMeshActor* Geo = *It;
					const float Z = Geo->GetActorLocation().Z;
					if (Z >= 5500.f) { TopXY += Geo->GetComponentsBoundingBox(); }
					else if (Z <= -3500.f && Z >= -4500.f) { MidXY += Geo->GetComponentsBoundingBox(); }
					else if (Z <= -20000.f) { BottomXY += Geo->GetComponentsBoundingBox(); }
				}
				UE_LOG(LogTemp, Display, TEXT("[Probe] WhiteBox 顶层XY %s"), TopXY.IsValid ? *TopXY.ToString() : TEXT("<无>"));
				UE_LOG(LogTemp, Display, TEXT("[Probe] WhiteBox 二层XY %s"), MidXY.IsValid ? *MidXY.ToString() : TEXT("<无>"));
				UE_LOG(LogTemp, Display, TEXT("[Probe] WhiteBox 底层XY %s（中心 %s）"), BottomXY.IsValid ? *BottomXY.ToString() : TEXT("<无>"),
					BottomXY.IsValid ? *FVector((BottomXY.Min.X + BottomXY.Max.X) * 0.5, (BottomXY.Min.Y + BottomXY.Max.Y) * 0.5, 0.f).ToCompactString() : TEXT("<无>"));
			}

			// PlayerStart 位置（玩家出生层）+ 导航覆盖确认
			for (TActorIterator<AActor> It(WhiteBoxWorld); It; ++It)
			{
				if (It->GetClass()->GetName() == TEXT("PlayerStart"))
				{
					UE_LOG(LogTemp, Display, TEXT("[Probe] WhiteBox PlayerStart 位置 %s"), *It->GetActorLocation().ToCompactString());
				}
			}
			// 战利品容器/物品位置（12-16 裁决者守宝箱设计：层分布 + 具体点位）
			for (TActorIterator<AActor> It(WhiteBoxWorld); It; ++It)
			{
				const FString ActorClassName = It->GetClass()->GetName();
				if (ActorClassName.Contains(TEXT("Loot")))
				{
					UE_LOG(LogTemp, Display, TEXT("[Probe] WhiteBox %s「%s」位置 %s"),
						*ActorClassName, *It->GetActorLabel(), *It->GetActorLocation().ToCompactString());
				}
			}
			const bool bHasNavSys = FNavigationSystem::GetCurrent<UNavigationSystemV1>(WhiteBoxWorld) != nullptr;
			UE_LOG(LogTemp, Display, TEXT("[Probe] WhiteBox 导航系统 %s（NavMeshBoundsVolume 见上方 Actor 分布）"),
				bHasNavSys ? TEXT("存在") : TEXT("不存在"));
			// RecastNavMesh agent 配置 dump（12-16 布防：agent 需与怪胶囊匹配——测试关 L_Test_AI 是基准）
			for (TActorIterator<ARecastNavMesh> It(WhiteBoxWorld); It; ++It)
			{
				UE_LOG(LogTemp, Display, TEXT("[Probe] WhiteBox RecastNavMesh「%s」AgentRadius %.0f AgentHeight %.0f"),
					*It->GetName(), It->GetConfig().AgentRadius, It->GetConfig().AgentHeight);
			}
		}
	}
	else
	{
		UE_LOG(LogTemp, Warning, TEXT("[Probe] WhiteBox_Level_XuTang 加载失败"));
	}

	// L_Test_AI RecastNavMesh 基准配置（12-16 WhiteBox 布防 agent 对照——怪在那寻路正常）
	if (FEditorFileUtils::LoadMap(TEXT("/Game/XuTang/L_Test_AI"), /*bLoadAsTemplate=*/false, /*bShowProgress=*/false))
	{
		UWorld* TestWorld = GEditor ? GEditor->GetEditorWorldContext().World() : nullptr;
		if (TestWorld)
		{
			for (TActorIterator<ARecastNavMesh> It(TestWorld); It; ++It)
			{
				UE_LOG(LogTemp, Display, TEXT("[Probe] L_Test_AI RecastNavMesh「%s」AgentRadius %.0f AgentHeight %.0f"),
					*It->GetName(), It->GetConfig().AgentRadius, It->GetConfig().AgentHeight);
			}
		}
	}

	UE_LOG(LogTemp, Display, TEXT("[Probe] ===== 依赖探查完成 ====="));
	return 0;
}

int32 UCyberRuinBuildAssetsCommandlet::Main(const FString& Params)
{
	if (Params.Contains(TEXT("ProbeDeps")))
	{
		return ProbeDependencies();
	}

	UE_LOG(LogTemp, Display, TEXT("[CyberRuinBuildAssets] 开始构建怪物 AI 资产……"));

	// ---------- 哨兵 ----------
	UStateTree* SentinelTree = BuildSentinelStateTree();
	if (!SentinelTree || !SaveAsset(SentinelTree))
	{
		return 1;
	}
	// 正式表现（陈昊天资产接线）：sentry_body 模型 + Move 步态 + RangedAttack 激光远程
	// （12-12 用户定稿哨兵远程化：原 Ram 近战冲撞换 RangedAttack，配 AN_EyeLaser/NS_EyeCharge 资产待接特效）
	USkeletalMesh* SentryMesh = LoadObject<USkeletalMesh>(nullptr, TEXT("/Game/Chen/Monsters/sentry/sentry_body"));
	UAnimSequence* SentryWalk = LoadAnimForSkeleton(TEXT("/Game/Chen/Monsters/sentry/Move"), SentryMesh ? SentryMesh->GetSkeleton() : nullptr);
	UAnimSequence* SentryStrike = LoadAnimForSkeleton(TEXT("/Game/Chen/Monsters/sentry/RangedAttack"), SentryMesh ? SentryMesh->GetSkeleton() : nullptr);
	UBlendSpace1D* PatrolBS = BuildSingleAnimBlendSpace(TEXT("BS_Sentinel_Patrol"), SentryWalk, 500.f);
	if (!PatrolBS || !SaveAsset(PatrolBS))
	{
		return 1;
	}
	FMonsterVisuals SentinelVisuals;
	SentinelVisuals.LocomotionBlendSpace = PatrolBS;
	SentinelVisuals.PrimaryActionAnim = SentryStrike;
	// 哨兵默认开受击测试旗：PIE 走近它 250cm 即自动挨刀，无玩家侧攻击代码也能验收 受击→死亡→留尸→销毁 全链路（玩家侧就绪后关）
	UBlueprint* SentinelAIC = BuildEnemyAIC(TEXT("BP_AIC_Sentinel"), SentinelTree, 0.f, 80.f, true, SentinelVisuals);
	if (!SentinelAIC || !SaveAsset(SentinelAIC))
	{
		return 1;
	}
	// 12-13 实例归一定稿：体型烘进 BP（mesh 3.75 = 原 1.0×实例 3.75），胶囊统一哨兵有效尺寸 127.5/330
	UBlueprint* SentinelPawn = BuildEnemyPawn(SentinelAIC, TEXT("BP_Enemy_Sentinel"), 1200.f, true, TEXT("Sentinel"), FColor(200, 200, 255), 3.75f, PatrolBS, SentryMesh, nullptr, TEXT("/Game/Chen/Monsters/sentry/BP_Sentry"), false, 127.5f, 330.f);
	if (!SentinelPawn || !SaveAsset(SentinelPawn))
	{
		return 1;
	}

	// ---------- 掠食者 ----------
	UStateTree* PredatorTree = BuildPredatorStateTree();
	if (!PredatorTree || !SaveAsset(PredatorTree))
	{
		return 1;
	}
	// 正式表现：predator_walk 模型 + 步态 + swipe_l 背刺击；播放 0.9 提速显鬼祟
	USkeletalMesh* PredatorMesh = LoadObject<USkeletalMesh>(nullptr, TEXT("/Game/Chen/Monsters/predator/predator_walk"));
	UAnimSequence* PredatorWalk = LoadAnimForSkeleton(TEXT("/Game/Chen/Monsters/predator/predator_walk_Anim"), PredatorMesh ? PredatorMesh->GetSkeleton() : nullptr);
	UAnimSequence* PredatorSwipe = LoadAnimForSkeleton(TEXT("/Game/Chen/Monsters/predator/predator_swipe_l"), PredatorMesh ? PredatorMesh->GetSkeleton() : nullptr);
	UBlendSpace1D* ProwlBS = BuildSingleAnimBlendSpace(TEXT("BS_Predator_Prowl"), PredatorWalk, 500.f);
	if (!ProwlBS || !SaveAsset(ProwlBS))
	{
		return 1;
	}
	FMonsterVisuals PredatorVisuals;
	PredatorVisuals.LocomotionBlendSpace = ProwlBS;
	PredatorVisuals.LocomotionPlayRate = 0.9f;
	PredatorVisuals.PrimaryActionAnim = PredatorSwipe;
	UBlueprint* PredatorAIC = BuildEnemyAIC(TEXT("BP_AIC_Predator"), PredatorTree, 0.f, 50.f, false, PredatorVisuals);
	// 掠食者 relentless 追杀（12-22 用户定稿"只受感知位置影响，不受视觉遮挡影响"）：
	// 锁定后无视遮挡不丢目标，距家超 20000 才放弃——烘进 BP_AIC_Predator CDO
	if (ACyberEnemyAIController* PredatorCDO = PredatorAIC
		? Cast<ACyberEnemyAIController>(PredatorAIC->GeneratedClass->GetDefaultObject()) : nullptr)
	{
		PredatorCDO->bRelentlessPursuit = true;
		PredatorCDO->RelentlessLeashDistance = 20000.f;
	}
	if (!PredatorAIC || !SaveAsset(PredatorAIC))
	{
		return 1;
	}
	// 12-13 实例归一定稿：体型烘进 BP（mesh 3.38 = 原 1.0×实例 3.38），胶囊统一哨兵有效尺寸 127.5/330
	// 12-13 用户定稿：掠食者趴姿本体仅 338cm 高，胶囊半高 330→170（胶囊顶贴身体顶）——
	// 原统一 330 时上半截 322cm 全是空气：命中体积虚高、感知视线从空中发出
	UBlueprint* PredatorPawn = BuildEnemyPawn(PredatorAIC, TEXT("BP_Enemy_Predator"), 840.f, false, TEXT("Predator"), FColor(255, 70, 0), 3.38f, ProwlBS, PredatorMesh, nullptr, TEXT("/Game/Chen/Monsters/predator/BP_Predator"), false, 127.5f, 170.f);
	if (!PredatorPawn || !SaveAsset(PredatorPawn))
	{
		return 1;
	}

	// ---------- 裁决者 ----------
	UStateTree* ArbiterTree = BuildArbiterStateTree();
	if (!ArbiterTree || !SaveAsset(ArbiterTree))
	{
		return 1;
	}
	// 正式表现：arbiter_move 模型 + 步态（播放 0.8 沉重）+ attack_ranged 开火 + arbiter_death 死亡
	USkeletalMesh* ArbiterMesh = LoadObject<USkeletalMesh>(nullptr, TEXT("/Game/Chen/Monsters/arbiter/arbiter_move"));
	UAnimSequence* ArbiterWalk = LoadAnimForSkeleton(TEXT("/Game/Chen/Monsters/arbiter/arbiter_move_Anim"), ArbiterMesh ? ArbiterMesh->GetSkeleton() : nullptr);
	UAnimSequence* ArbiterFire = LoadAnimForSkeleton(TEXT("/Game/Chen/Monsters/arbiter/arbiter_attack_ranged"), ArbiterMesh ? ArbiterMesh->GetSkeleton() : nullptr);
	UAnimSequence* ArbiterDeath = LoadAnimForSkeleton(TEXT("/Game/Chen/Monsters/arbiter/arbiter_death"), ArbiterMesh ? ArbiterMesh->GetSkeleton() : nullptr);
	UBlendSpace1D* PlodBS = BuildSingleAnimBlendSpace(TEXT("BS_Arbiter_Plod"), ArbiterWalk, 500.f);
	if (!PlodBS || !SaveAsset(PlodBS))
	{
		return 1;
	}
	FMonsterVisuals ArbiterVisuals;
	ArbiterVisuals.LocomotionBlendSpace = PlodBS;
	ArbiterVisuals.LocomotionPlayRate = 0.8f;
	ArbiterVisuals.PrimaryActionAnim = ArbiterFire;
	ArbiterVisuals.DeathAnim = ArbiterDeath;
	// 护盾 300（12-22 用户定稿：玩家单发 20 × 15 发破盾转追杀；盾在 = 伤害由盾吸收不进 150 血）
	UBlueprint* ArbiterAIC = BuildEnemyAIC(TEXT("BP_AIC_Arbiter"), ArbiterTree, 300.f, 150.f, false, ArbiterVisuals);
	if (!ArbiterAIC || !SaveAsset(ArbiterAIC))
	{
		return 1;
	}
	// 12-13 实例归一定稿：体型烘进 BP（mesh 3.0 = 原 1.0×实例 3.0），胶囊统一哨兵有效尺寸 127.5/330
	UBlueprint* ArbiterPawn = BuildEnemyPawn(ArbiterAIC, TEXT("BP_Enemy_Arbiter"), 1200.f, false, TEXT("Arbiter"), FColor(0, 150, 255), 3.0f, PlodBS, ArbiterMesh, nullptr, TEXT("/Game/Chen/Monsters/arbiter/BP_Arbiter"), true, 127.5f, 330.f);
	if (!ArbiterPawn || !SaveAsset(ArbiterPawn))
	{
		return 1;
	}

	// ---------- 审计官（终局大 BOSS：力场/勾取臂/贿赂/240s 狂暴 + 攻击选型蒙太奇） ----------
	UStateTree* AuditorTree = BuildAuditorStateTree();
	if (!AuditorTree || !SaveAsset(AuditorTree))
	{
		return 1;
	}
	// 正式表现（洪韵然资产接线）：Catwalk_Idle_02 模型 + ABP_Auditor（正式 AnimBP 接管步态，ABP 模式）；
	// 攻击/受击/死亡全走蒙太奇（ABP 模式 AnimInstance Montage_Play 通路）
	USkeletalMesh* AuditorMesh = LoadObject<USkeletalMesh>(nullptr, TEXT("/Game/Hong/Auditor/Catwalk_Idle_02"));
	UBlueprint* AuditorABP = LoadObject<UBlueprint>(nullptr, TEXT("/Game/Hong/Auditor/ABP_Auditor"));
	UClass* AuditorAnimClass = AuditorABP && AuditorABP->GeneratedClass ? Cast<UClass>(AuditorABP->GeneratedClass) : nullptr;
	USkeleton* AuditorSkeleton = AuditorMesh ? AuditorMesh->GetSkeleton() : nullptr;

	// 攻击蒙太奇 ×4（§九：拳击/反手=普通近战 20/刀，范围攻击=AOE，勾取臂=偷最贵遗物）：
	// 洪韵然正式动画（AM_Auditor_* 是 AnimSequence，铺进程序蒙太奇）；Hong 未提供 Grab 动画——用 Backhand 顶（挥臂观感接近）
	// 生效帧按动画长度比例近似（拳到最远点约 40%），上限 1.2s 防长动画生效过晚；通知参数编辑器里可调
	UAnimSequence* PunchAnim = LoadAnimForSkeleton(TEXT("/Game/Hong/Auditor/AM_Auditor_Attack_Punch"), AuditorSkeleton);
	UAnimSequence* BackhandAnim = LoadAnimForSkeleton(TEXT("/Game/Hong/Auditor/AM_Auditor_Attack_Backhand"), AuditorSkeleton);
	UAnimSequence* AoeAnim = LoadAnimForSkeleton(TEXT("/Game/Hong/Auditor/AM_Auditor_Cast_AOE"), AuditorSkeleton);
	const auto NotifyAt = [](UAnimSequence* Anim, float Ratio) -> float
	{
		return Anim ? FMath::Min(Anim->GetPlayLength() * Ratio, 1.2f) : 0.5f;
	};
	// 12-13 修：命中距离抬到 ≥ 选型距离（原 220/240/320/260 是 1x 旧值——x2 计划只调了选型没调命中，
	// boss 停在 400 外四招全够不着 = "出招永远落空"）。不变式：追停 400 ≤ 选型 ≤ 命中
	// 12-22 用户定稿（二调）：生效帧放回视觉接触帧（拳 40%=0.8s / 反手 45%≈1.43s），播速侧拳/反手
	// 提速 2.5x 让伤害与画面同步（原 0.3s 绝对生效帧在 1.4x 下伤害比动画接触早 0.36s——脱节实锤）；
	// 判定范围 ×1.5（拳 480→720 / 反手 520→780，"总是嫌远够不到"）；AOE/勾取不动
	UAnimMontage* PunchMontage = BuildAttackMontage(TEXT("AM_Auditor_Punch"), PunchAnim, 0.8f, 720.f, 20, false, 0.f, false, AuditorSkeleton);
	UAnimMontage* BackhandMontage = BuildAttackMontage(TEXT("AM_Auditor_Backhand"), BackhandAnim, 1.43f, 780.f, 20, false, 0.f, false, AuditorSkeleton);
	UAnimMontage* AoeMontage = BuildAttackMontage(TEXT("AM_Auditor_AOE"), AoeAnim, NotifyAt(AoeAnim, 0.55f), 0.f, 25, true, GAuditorAoeRadiusCm, false, AuditorSkeleton);
	UAnimMontage* GrabMontage = BuildAttackMontage(TEXT("AM_Auditor_Grab"), BackhandAnim, NotifyAt(BackhandAnim, 0.45f), 560.f, 10, false, 0.f, true, AuditorSkeleton);
	if (!PunchMontage || !BackhandMontage || !AoeMontage || !GrabMontage
		|| !SaveAsset(PunchMontage) || !SaveAsset(BackhandMontage) || !SaveAsset(AoeMontage) || !SaveAsset(GrabMontage))
	{
		return 1;
	}

	// 受击/死亡纯表现蒙太奇（Hong 的 HitReact/Death 是 AnimSequence，ABP 模式下铺蒙太奇播）
	UAnimSequence* HitReactAnim = LoadAnimForSkeleton(TEXT("/Game/Hong/Auditor/AM_Auditor_HitReact"), AuditorSkeleton);
	UAnimSequence* DeathAnimSeq = LoadAnimForSkeleton(TEXT("/Game/Hong/Auditor/AM_Auditor_Death"), AuditorSkeleton);
	UAnimMontage* HitReactMontage = BuildSimpleMontage(TEXT("AM_Auditor_HitReact_Montage"), HitReactAnim, AuditorSkeleton);
	UAnimMontage* DeathMontage = BuildSimpleMontage(TEXT("AM_Auditor_Death_Montage"), DeathAnimSeq, AuditorSkeleton);
	if ((!HitReactAnim || !HitReactMontage || !SaveAsset(HitReactMontage))
		|| (!DeathAnimSeq || !DeathMontage || !SaveAsset(DeathMontage)))
	{
		return 1;
	}

	FMonsterVisuals AuditorVisuals;
	// ABP 模式：不驱动单节点（LocomotionBlendSpace 留空，步态由 ABP_Auditor 状态机接管）
	AuditorVisuals.HitReactAnim = HitReactMontage;
	AuditorVisuals.DeathAnim = DeathMontage;

	FAuditorMontageSet AuditorMontages;
	AuditorMontages.Punch = PunchMontage;
	AuditorMontages.Backhand = BackhandMontage;
	AuditorMontages.Aoe = AoeMontage;
	AuditorMontages.Grab = GrabMontage;

	// 审计官专属 AIC（ACyberAuditorAIController：力场/回舱/勾取臂/贿赂/240s 狂暴/死亡掉落钩子）
	UBlueprint* AuditorAIC = BuildEnemyAIC(TEXT("BP_AIC_Auditor"), AuditorTree, 0.f, 350.f, false, AuditorVisuals, ACyberAuditorAIController::StaticClass(), AuditorMontages);
	if (!AuditorAIC || !SaveAsset(AuditorAIC))
	{
		return 1;
	}
	// 12-13 实例归一定稿：mesh 7.5、实例 1（有效 7.5）；胶囊统一 127.5/330（大 boss 碰撞体最小）
	// 12-22 用户定稿：建模 ×1.5（11.25）实测观感过大，**回退原大小 7.5**；胶囊照旧
	UBlueprint* AuditorPawn = BuildEnemyPawn(AuditorAIC, TEXT("BP_Enemy_Auditor"), 1200.f, false, TEXT("Auditor"), FColor(220, 0, 255), 7.5f, nullptr, AuditorMesh, AuditorAnimClass, TEXT(""), false, 127.5f, 330.f);
	if (!AuditorPawn || !SaveAsset(AuditorPawn))
	{
		return 1;
	}

	// ---------- 故障体（C 区最深处：行为随机、敌我不分——可攻击玩家也可攻击其他怪） ----------
	UStateTree* GlitchTree = BuildGlitchStateTree();
	if (!GlitchTree || !SaveAsset(GlitchTree))
	{
		return 1;
	}
	// 正式表现（12-16 换陈 glitch_new 重制模型：220cm 新骨架，尺寸/原点/朝向与旧款一致——探查实锤，
	// scale 2.0 / 胶囊 127.5/330 原样保留）：走/攻/攻2/死亡四动画 + 步态 0.75 减速显抽搐感
	USkeletalMesh* GlitchMesh = LoadObject<USkeletalMesh>(nullptr, TEXT("/Game/Chen/Monsters/glitch_new/glitch_12_7_mesh"));
	UAnimSequence* GlitchWalk = LoadAnimForSkeleton(TEXT("/Game/Chen/Monsters/glitch_new/glitch_12_7_AM_Walk"), GlitchMesh ? GlitchMesh->GetSkeleton() : nullptr);
	UAnimSequence* GlitchAttack = LoadAnimForSkeleton(TEXT("/Game/Chen/Monsters/glitch_new/glitch_12_7_AM_Attack"), GlitchMesh ? GlitchMesh->GetSkeleton() : nullptr);
	UAnimSequence* GlitchAttack2 = LoadAnimForSkeleton(TEXT("/Game/Chen/Monsters/glitch_new/glitch_12_7_AM_Attack1"), GlitchMesh ? GlitchMesh->GetSkeleton() : nullptr);
	UAnimSequence* GlitchDeath = LoadAnimForSkeleton(TEXT("/Game/Chen/Monsters/glitch_new/glitch_12_7_AM_Death"), GlitchMesh ? GlitchMesh->GetSkeleton() : nullptr);
	// 新动画时长（打击点校准参考：乱拳 StrikeDelay 0.35s 是否对上攻/攻2 的命中帧）
	UE_LOG(LogTemp, Display, TEXT("[CyberRuinBuildAssets] 故障体新动画时长：走 %.2fs 攻 %.2fs 攻2 %.2fs 死 %.2fs"),
		GlitchWalk ? GlitchWalk->GetPlayLength() : -1.f,
		GlitchAttack ? GlitchAttack->GetPlayLength() : -1.f,
		GlitchAttack2 ? GlitchAttack2->GetPlayLength() : -1.f,
		GlitchDeath ? GlitchDeath->GetPlayLength() : -1.f);
	UBlendSpace1D* StaggerBS = BuildSingleAnimBlendSpace(TEXT("BS_Glitch_Stagger"), GlitchWalk, 500.f);
	if (!StaggerBS || !SaveAsset(StaggerBS))
	{
		return 1;
	}
	FMonsterVisuals GlitchVisuals;
	GlitchVisuals.LocomotionBlendSpace = StaggerBS;
	GlitchVisuals.LocomotionPlayRate = 0.75f;
	GlitchVisuals.PrimaryActionAnim = GlitchAttack;
	GlitchVisuals.SecondaryActionAnim = GlitchAttack2;  // 攻2：乱拳任务双招随机（12-16）
	GlitchVisuals.DeathAnim = GlitchDeath;
	// 血量 60 / 乱拳 15（2026-12-02 用户确认定稿，v2.4 表）
	UBlueprint* GlitchAIC = BuildEnemyAIC(TEXT("BP_AIC_Glitch"), GlitchTree, 0.f, 60.f, false, GlitchVisuals, nullptr, FAuditorMontageSet(), true);
	if (!GlitchAIC || !SaveAsset(GlitchAIC))
	{
		return 1;
	}
	// 12-13 实例归一定稿：体型烘进 BP（mesh 2.0 = 原 1.0×实例 2.0）
	// 12-16 胶囊半高 330→220（用户 PIE 实锤"只有半人高"）：本体 220cm×2.0=440，原胶囊总高 660 上半截 220cm
	// 全是空气（命中体积虚高、感知视线悬空）——掠食者同款处理，220 = 本体高一半，胶囊顶贴身体顶
	// 12-16 源 BP 换 glitch_new/BP_Glitch（朝向 0° 与旧款一致，探查实锤）
	UBlueprint* GlitchPawn = BuildEnemyPawn(GlitchAIC, TEXT("BP_Enemy_Glitch"), 1200.f, false, TEXT("Glitch"), FColor(0, 255, 255), 2.0f, StaggerBS, GlitchMesh, nullptr, TEXT("/Game/Chen/Monsters/glitch_new/BP_Glitch"), false, 127.5f, 220.f);
	if (!GlitchPawn || !SaveAsset(GlitchPawn))
	{
		return 1;
	}

	// ---------- 蜂群 ----------
	UBlueprint* DroneBP = BuildSwarmDroneBlueprint();
	if (!DroneBP || !SaveAsset(DroneBP))
	{
		return 1;
	}
	UBlueprint* HiveBP = BuildSwarmHiveBlueprint(DroneBP);
	if (!HiveBP || !SaveAsset(HiveBP))
	{
		return 1;
	}

	// ---------- 测试关卡 GameMode override（12-16 用户定稿：测试关卡不掉血、不倒计时） ----------
	UBlueprint* TestGameModeBP = BuildTestGameMode();
	if (!TestGameModeBP || !SaveAsset(TestGameModeBP))
	{
		return 1;
	}
	if (!ApplyTestGameModeToMaps(TestGameModeBP->GeneratedClass.Get()))
	{
		return 1;
	}

	// ---------- WhiteBox_Level_XuTang 布防（12-16 用户定稿随机刷怪：导航+导演） ----------
	if (!SetupWhiteBoxLevel())
	{
		return 1;
	}

	UE_LOG(LogTemp, Display, TEXT("[CyberRuinBuildAssets] 完成：/Game/XuTang/ 下哨兵/掠食者/裁决者/审计官/故障体三件套 + 审计官攻击蒙太奇 ×4 + BP_Drone + BP_SwarmHive + BP_TestGameMode（七测试关 override）"));
	return 0;
}
