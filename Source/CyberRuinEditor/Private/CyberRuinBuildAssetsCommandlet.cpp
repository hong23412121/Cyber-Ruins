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
#include "Animation/AnimMontage.h"
#include "Animation/AnimSequence.h"
#include "Animation/AnimTypes.h"
#include "Animation/BlendSpace1D.h"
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
#include "Components/CapsuleComponent.h"
#include "GameFramework/Character.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "GameFramework/Pawn.h"
#include "Kismet2/KismetEditorUtilities.h"
#include "StateTree.h"
#include "StateTreeCompiler.h"
#include "StateTreeCompilerLog.h"
#include "StateTreeEditorData.h"
#include "StateTreeState.h"
#include "UObject/Package.h"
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
	UStateTreeState& Patrol = Root.AddChildState(TEXT("巡逻"));
	Patrol.AddTask<FStateTreePatrolMoveTask>();  // AcceptanceRadius 默认 60

	// 状态 2：追击（直接读 AIC 的 CurrentTarget，目标变化自动重新寻路）
	UStateTreeState& Chase = Root.AddChildState(TEXT("追击"));
	Chase.AddTask<FStateTreeChaseTargetTask>();  // AcceptanceRadius 默认 120

	// 状态 3：解卡（挪窝）
	UStateTreeState& Unstick = Root.AddChildState(TEXT("解卡"));
	Unstick.AddTask<FStateTreeWarpUnstuckTask>().GetInstanceData().SearchRadius = 200.f;

	// 状态 4：近战挥击（贴身出招：距离命中判定 + 攻击动画，播完回追击；冷却内不进）
	UStateTreeState& Attack = Root.AddChildState(TEXT("攻击"));
	Attack.AddTask<FStateTreeMeleeAttackTask>().GetInstanceData().Damage = 12;  // 哨兵 12/刀（玩家百血百盾基准）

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
	FStateTreeTransition& Strike = Chase.AddTransition(EStateTreeTransitionTrigger::OnTick, EStateTreeTransitionType::GotoState, &Attack);
	Strike.Priority = EStateTreeTransitionPriority::Medium;
	Strike.AddConditionWithOuter<FStateTreeTargetInRangeCondition>(&Chase).GetInstanceData().Range = 200.f;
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

	// ---------- 状态机结构（方案 §11.3 掠食者表） ----------
	UStateTreeState& Root = EditorData->AddRootState();

	// 状态 1：索敌漫游（绕出生点环带永续游走，等感知看见玩家）
	UStateTreeState& Roam = Root.AddChildState(TEXT("索敌漫游"));
	Roam.AddTask<FStateTreePredatorRoamTask>();

	// 状态 2：绕后接近（GetFlankPoint 取目标背后点 → 跟随刷新，到点转背刺）
	UStateTreeState& Flank = Root.AddChildState(TEXT("绕后接近"));
	Flank.AddTask<FStateTreePredatorFlankTask>();

	// 状态 3：贴身背刺（从绕后点直冲目标，贴近后判背后 90° 扇形）
	UStateTreeState& Backstab = Root.AddChildState(TEXT("贴身背刺"));
	Backstab.AddTask<FStateTreePredatorBackstabTask>().GetInstanceData().Damage = 35;  // 刺客大伤害，3 次破盾（玩家百血百盾基准）

	// 状态 4：被发现游走（环玩家游走 3 秒后撤离）
	UStateTreeState& Spotted = Root.AddChildState(TEXT("被发现游走"));
	Spotted.AddTask<FStateTreePredatorSpottedTask>();

	// 状态 5：解卡（挪窝，小半径防大位移穿帮）
	UStateTreeState& Unstick = Root.AddChildState(TEXT("解卡"));
	Unstick.AddTask<FStateTreeWarpUnstuckTask>().GetInstanceData().SearchRadius = 100.f;

	// ---------- 转换 ----------
	AddStuckTransitions(Roam, Unstick);
	AddStuckTransitions(Flank, Unstick);
	AddStuckTransitions(Backstab, Unstick);
	AddStuckTransitions(Spotted, Unstick);
	AddStuckTransitions(Unstick, Unstick);

	// 索敌漫游 → 绕后接近：看见敌人事件；或目标仍在视野（背刺/游走结束后延迟 1.5s 再绕，
	// 给"再绕一圈"留出走位节奏，防 0.6s 一轮的高频贴脸循环）
	Roam.AddTransition(EStateTreeTransitionTrigger::OnEvent, FCyberRuinNativeTags::Get().EnemySeen, EStateTreeTransitionType::GotoState, &Flank);
	FStateTreeTransition& Reacquire = Roam.AddTransition(EStateTreeTransitionTrigger::OnTick, EStateTreeTransitionType::GotoState, &Flank);
	Reacquire.AddConditionWithOuter<FStateTreeHasTargetCondition>(&Roam);
	Reacquire.bDelayTransition = true;
	Reacquire.DelayDuration = 1.5f;

	// 绕后接近 → 被发现撤离：玩家视线锥内看见掠食者（中优先，先于到点判定）
	FStateTreeTransition& SpottedFromFlank = Flank.AddTransition(EStateTreeTransitionTrigger::OnTick, EStateTreeTransitionType::GotoState, &Spotted);
	SpottedFromFlank.Priority = EStateTreeTransitionPriority::Medium;
	SpottedFromFlank.AddConditionWithOuter<FStateTreeIsSpottedCondition>(&Flank);

	// 贴身背刺 → 被发现撤离：贴近途中被玩家转身面对（角色视线锥）同样打断；但已进 300cm = 扑击发动锁定，
	// 转身也拦不住（只有走位能躲）——否则玩家最后一刻转身永远取消背刺，观感就是"不来偷背"
	FStateTreeTransition& SpottedFromBackstab = Backstab.AddTransition(EStateTreeTransitionTrigger::OnTick, EStateTreeTransitionType::GotoState, &Spotted);
	SpottedFromBackstab.Priority = EStateTreeTransitionPriority::Medium;
	SpottedFromBackstab.AddConditionWithOuter<FStateTreeIsSpottedCondition>(&Backstab).GetInstanceData().MinDistance = 300.f;

	// 绕后接近 → 贴身背刺：到点完成（目标丢失时任务 Failed 也会走这条，背刺无目标即 Failed 兜回漫游）
	Flank.AddTransition(EStateTreeTransitionTrigger::OnStateCompleted, EStateTreeTransitionType::GotoState, &Backstab);

	// 贴身背刺 → 索敌漫游：命中/未中都回漫游（命中日志由任务打，大伤害后续由 Gameplay 挂钩）
	Backstab.AddTransition(EStateTreeTransitionTrigger::OnStateCompleted, EStateTreeTransitionType::GotoState, &Roam);

	// 被发现游走 → 索敌漫游：游走完毕 / 目标丢失
	Spotted.AddTransition(EStateTreeTransitionTrigger::OnStateCompleted, EStateTreeTransitionType::GotoState, &Roam);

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

	// 状态 1：守盾警戒（站岗面朝目标开火，盾不破永远不追；离岗超距走回）
	UStateTreeState& Guard = Root.AddChildState(TEXT("守盾警戒"));
	Guard.AddTask<FStateTreeArbiterGuardTask>().GetInstanceData().FireDamage = 10;  // 小BOSS远程压制 10/发 @1s（玩家百血百盾基准）

	// 状态 2：追杀（破盾后才进得来，复用哨兵追击任务）
	UStateTreeState& Chase = Root.AddChildState(TEXT("追杀"));
	Chase.AddTask<FStateTreeChaseTargetTask>();  // AcceptanceRadius 默认 120

	// 状态 3：解卡（挪窝，小半径防穿帮）
	UStateTreeState& Unstick = Root.AddChildState(TEXT("解卡"));
	Unstick.AddTask<FStateTreeWarpUnstuckTask>().GetInstanceData().SearchRadius = 100.f;

	// ---------- 转换 ----------
	AddStuckTransitions(Guard, Unstick);
	AddStuckTransitions(Chase, Unstick);
	AddStuckTransitions(Unstick, Unstick);

	// 守盾警戒 → 追杀：盾破事件门槛（IsShieldBroken 读 AIC bShieldBroken，Gameplay 破盾时写入）
	FStateTreeTransition& BreakTrans = Guard.AddTransition(EStateTreeTransitionTrigger::OnTick, EStateTreeTransitionType::GotoState, &Chase);
	BreakTrans.Priority = EStateTreeTransitionPriority::Medium;
	BreakTrans.AddConditionWithOuter<FStateTreeIsShieldBrokenCondition>(&Guard);

	// 追杀 → 守盾警戒：目标丢失 / 追出 30m 折返回岗（方案 §11.4：leash 比哨兵翻倍）
	Chase.AddTransition(EStateTreeTransitionTrigger::OnEvent, FCyberRuinNativeTags::Get().EnemyLost, EStateTreeTransitionType::GotoState, &Guard);
	FStateTreeTransition& LeashTrans = Chase.AddTransition(EStateTreeTransitionTrigger::OnTick, EStateTreeTransitionType::GotoState, &Guard);
	LeashTrans.Priority = EStateTreeTransitionPriority::Medium;
	LeashTrans.AddConditionWithOuter<FStateTreeIsFarFromHomeCondition>(&Chase).GetInstanceData().MaxDistance = 3000.f;
	Chase.AddTransition(EStateTreeTransitionTrigger::OnStateCompleted, EStateTreeTransitionType::GotoState, &Guard);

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
	UStateTreeState& Idle = Root.AddChildState(TEXT("索敌待机"));
	Idle.AddTask<FStateTreeIdleTask>();

	// 状态 2：追击（复用哨兵追击任务，贴到玩家跟前）
	UStateTreeState& Chase = Root.AddChildState(TEXT("追击"));
	Chase.AddTask<FStateTreeChaseTargetTask>();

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

	// 追击 → 索敌待机：目标丢失 / 兜底
	Chase.AddTransition(EStateTreeTransitionTrigger::OnEvent, FCyberRuinNativeTags::Get().EnemyLost, EStateTreeTransitionType::GotoState, &Idle);
	Chase.AddTransition(EStateTreeTransitionTrigger::OnStateCompleted, EStateTreeTransitionType::GotoState, &Idle);

	// 追击 → 攻击：目标进攻击距离（AOE 最远 320）且通用冷却就绪（1.8s = 拳击节拍；
	// 选型冷却在任务内按类型判，全类型未就绪任务 Failed 兜回追击）
	FStateTreeTransition& Strike = Chase.AddTransition(EStateTreeTransitionTrigger::OnTick, EStateTreeTransitionType::GotoState, &Attack);
	Strike.Priority = EStateTreeTransitionPriority::Medium;
	Strike.AddConditionWithOuter<FStateTreeTargetInRangeCondition>(&Chase).GetInstanceData().Range = 320.f;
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
	UStateTreeState& Chase = Root.AddChildState(TEXT("追击"));
	Chase.AddTask<FStateTreeChaseTargetTask>();

	// 状态 3：乱拳（敌我不分伤害：目标是怪 → TryReceiveHit 真实结算；目标是玩家 → 打日志待 Gameplay 层）
	UStateTreeState& Melee = Root.AddChildState(TEXT("乱拳"));
	Melee.AddTask<FStateTreeGlitchMeleeTask>().GetInstanceData().Damage = 15;  // 故障体乱拳 15/拳（占位值，待数值定稿确认）

	// 状态 4：解卡（挪窝）
	UStateTreeState& Unstick = Root.AddChildState(TEXT("解卡"));
	Unstick.AddTask<FStateTreeWarpUnstuckTask>().GetInstanceData().SearchRadius = 150.f;

	// ---------- 转换 ----------
	AddStuckTransitions(Roam, Unstick);
	AddStuckTransitions(Chase, Unstick);
	AddStuckTransitions(Melee, Unstick);
	AddStuckTransitions(Unstick, Unstick);

	// 随机漫游 → 追击：看见目标事件 + 随机放行（35% 概率瞥一眼不理会——"行为更随机"的核心开关）
	FStateTreeTransition& Engage = Roam.AddTransition(EStateTreeTransitionTrigger::OnEvent, FCyberRuinNativeTags::Get().EnemySeen, EStateTreeTransitionType::GotoState, &Chase);
	Engage.AddConditionWithOuter<FStateTreeRandomChanceCondition>(&Roam).GetInstanceData().Chance = 0.65f;

	// 追击 → 随机漫游：目标丢失（含"目标已死"主动清理发的 EnemyLost）/ 兜底 / 离家过远（最深处守区 leash 20m）
	Chase.AddTransition(EStateTreeTransitionTrigger::OnEvent, FCyberRuinNativeTags::Get().EnemyLost, EStateTreeTransitionType::GotoState, &Roam);
	Chase.AddTransition(EStateTreeTransitionTrigger::OnStateCompleted, EStateTreeTransitionType::GotoState, &Roam);
	FStateTreeTransition& LeashTrans = Chase.AddTransition(EStateTreeTransitionTrigger::OnTick, EStateTreeTransitionType::GotoState, &Roam);
	LeashTrans.Priority = EStateTreeTransitionPriority::Medium;
	LeashTrans.AddConditionWithOuter<FStateTreeIsFarFromHomeCondition>(&Chase).GetInstanceData().MaxDistance = 2000.f;

	// 追击 → 乱拳：目标进攻击距离且冷却就绪（双条件，冷却内留在追击态绕位走）
	FStateTreeTransition& Strike = Chase.AddTransition(EStateTreeTransitionTrigger::OnTick, EStateTreeTransitionType::GotoState, &Melee);
	Strike.Priority = EStateTreeTransitionPriority::Medium;
	Strike.AddConditionWithOuter<FStateTreeTargetInRangeCondition>(&Chase).GetInstanceData().Range = 200.f;
	Strike.AddConditionWithOuter<FStateTreeAttackReadyCondition>(&Chase).GetInstanceData().Cooldown = 1.8f;

	// 乱拳 → 追击：收招继续追；目标丢失回随机漫游
	Melee.AddTransition(EStateTreeTransitionTrigger::OnStateCompleted, EStateTreeTransitionType::GotoState, &Chase);
	Melee.AddTransition(EStateTreeTransitionTrigger::OnEvent, FCyberRuinNativeTags::Get().EnemyLost, EStateTreeTransitionType::GotoState, &Roam);

	// 解卡 → 回随机漫游
	Unstick.AddTransition(EStateTreeTransitionTrigger::OnStateCompleted, EStateTreeTransitionType::GotoState, &Roam);

	return CompileStateTree(StateTree, TEXT("ST_Glitch"));
}

UAnimSequence* UCyberRuinBuildAssetsCommandlet::LoadMannequinAnim(const FString& AssetPath)
{
	UAnimSequence* Anim = LoadObject<UAnimSequence>(nullptr, *AssetPath);
	if (!Anim)
	{
		UE_LOG(LogTemp, Warning, TEXT("[CyberRuinBuildAssets] 找不到动画 %s，对应动作将不播放"), *AssetPath);
		return nullptr;
	}

	// 骨架校验：动画必须与怪壳网格体（SKM_Manny_Simple）同骨架，否则单节点播放会静默失败
	USkeletalMesh* MannyMesh = LoadObject<USkeletalMesh>(nullptr, TEXT("/Game/Characters/Mannequins/Meshes/SKM_Manny_Simple.SKM_Manny_Simple"));
	if (MannyMesh && Anim->GetSkeleton() != MannyMesh->GetSkeleton())
	{
		UE_LOG(LogTemp, Warning, TEXT("[CyberRuinBuildAssets] %s 与 SKM_Manny_Simple 骨架不一致，不接入"), *AssetPath);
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

UAnimMontage* UCyberRuinBuildAssetsCommandlet::BuildAttackMontage(const FString& AssetName, UAnimSequence* Anim, float NotifyTime, float HitRange, int32 Damage, bool bIsAOE, float AoeRadius, bool bIsGrab)
{
	if (!Anim)
	{
		UE_LOG(LogTemp, Error, TEXT("[CyberRuinBuildAssets] 建 %s 失败：动画缺失"), *AssetName);
		return nullptr;
	}

	USkeletalMesh* MannyMesh = LoadObject<USkeletalMesh>(nullptr, TEXT("/Game/Characters/Mannequins/Meshes/SKM_Manny_Simple.SKM_Manny_Simple"));
	if (!MannyMesh || !MannyMesh->GetSkeleton())
	{
		UE_LOG(LogTemp, Error, TEXT("[CyberRuinBuildAssets] 建 %s 失败：缺 SKM_Manny_Simple 骨架"), *AssetName);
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
	Montage->SetSkeleton(MannyMesh->GetSkeleton());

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

	// 攻击生效帧通知：命中结算参数烘焙进通知实例（每个攻击一份，编辑器里可调）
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
	// CalculateSequenceLength 只返回计算值不落盘，须 SetCompositeLength 存回（引擎 PostLoad 同款流程），否则 GetPlayLength=0
	Montage->SetCompositeLength(Montage->CalculateSequenceLength());
	// 单节点切换要脆不要糊：混合入/出归零（默认 0.25s 混入会把开头淡成空姿势）
	Montage->BlendIn = FAlphaBlend();
	Montage->BlendOut = FAlphaBlend();

	UE_LOG(LogTemp, Display, TEXT("[CyberRuinBuildAssets] %s 建成：全长 %.2fs，生效帧 %.2fs（%s，命中 %.0fcm，伤害 %d）"),
		*AssetName, Montage->GetPlayLength(), NotifyEvent.GetTriggerTime(),
		bIsGrab ? TEXT("勾取臂") : (bIsAOE ? TEXT("AOE") : TEXT("近战")), HitRange, Damage);
	return Montage;
}

UBlueprint* UCyberRuinBuildAssetsCommandlet::BuildEnemyAIC(const FString& AssetName, UStateTree* InStateTree, bool bDebugAutoBreakShield, float Health, bool bDebugAutoTakeHit, const FMonsterVisuals& Visuals, UClass* ParentAICClass, const FAuditorMontageSet& Montages, bool bTargetOtherEnemies)
{
	UBlueprint* AICBlueprint = GetOrCreateBlueprint(
		ParentAICClass ? ParentAICClass : ACyberEnemyAIController::StaticClass(), FString::Printf(TEXT("/Game/XuTang/%s"), *AssetName), *AssetName);
	if (!AICBlueprint)
	{
		UE_LOG(LogTemp, Error, TEXT("[CyberRuinBuildAssets] 建 %s 失败"), *AssetName);
		return nullptr;
	}

	// 默认值：指定 StateTree 资产 + 战斗底座（血量/受击测试旗）+ 调试自动破盾开关（裁决者测试用）+ 灰盒表现包（步态/动作动画）
	if (ACyberEnemyAIController* AICCDO = Cast<ACyberEnemyAIController>(AICBlueprint->GeneratedClass->GetDefaultObject()))
	{
		AICCDO->EnemyStateTree = InStateTree;
		AICCDO->bDebugAutoBreakShield = bDebugAutoBreakShield;
		AICCDO->Health = Health;
		AICCDO->bDebugAutoTakeHit = bDebugAutoTakeHit;
		AICCDO->bTargetOtherEnemies = bTargetOtherEnemies;
		AICCDO->LocomotionBlendSpace = Visuals.LocomotionBlendSpace;
		AICCDO->LocomotionPlayRate = Visuals.LocomotionPlayRate;
		AICCDO->PrimaryActionAnim = Visuals.PrimaryActionAnim;
		AICCDO->HitReactAnim = Visuals.HitReactAnim;
		AICCDO->DeathAnim = Visuals.DeathAnim;

		// 审计官战斗底座：攻击蒙太奇四件套（生效帧通知结算）
		if (ACyberAuditorAIController* AuditorCDO = Cast<ACyberAuditorAIController>(AICCDO))
		{
			AuditorCDO->PunchMontage = Montages.Punch;
			AuditorCDO->BackhandMontage = Montages.Backhand;
			AuditorCDO->AoeMontage = Montages.Aoe;
			AuditorCDO->GrabMontage = Montages.Grab;
		}
	}
	FKismetEditorUtilities::CompileBlueprint(AICBlueprint);
	return AICBlueprint;
}

UBlueprint* UCyberRuinBuildAssetsCommandlet::BuildEnemyPawn(UBlueprint* InAICBlueprint, const FString& AssetName, float MaxWalkSpeed, bool bAddPatrolRoute, const FString& LabelText, const FColor& LabelColor, float MeshScale, UBlendSpace* LocomotionBlendSpace)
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

		// 挤压起跳根治：胶囊默认"可被踩踏"（CanCharacterStepUpOn），怪物互挤时会往对方胶囊上"踏上"一步，
		// 观感 = 卡住时疯狂起跳，且位移持续让 AntiStuck 永不触发。禁掉怪物间踩踏后，硬卡 3s 由解卡 Warp 兜底接管
		// （UE5.8 无 SetCanCharacterStepUpOn setter，UPROPERTY 直接赋枚举）
		if (EnemyCharCDO->GetCapsuleComponent())
		{
			EnemyCharCDO->GetCapsuleComponent()->CanCharacterStepUpOn = ECB_No;
		}

		// 默认值：实体外观（出厂自带骨骼网格体，不再只是碰撞胶囊）
		// 玩家默认是 SKM_Quinn_Simple，怪用 SKM_Manny_Simple 天然区分敌我
		USkeletalMeshComponent* EnemyMesh = EnemyCharCDO->GetMesh();
		USkeletalMesh* MannyMesh = LoadObject<USkeletalMesh>(nullptr, TEXT("/Game/Characters/Mannequins/Meshes/SKM_Manny_Simple.SKM_Manny_Simple"));
		if (EnemyMesh && MannyMesh)
		{
			EnemyMesh->SetSkeletalMesh(MannyMesh, false);

			// 步态分支（方案 §十四）：传了专属混合空间 = 单节点模式（AIC Tick 按速度驱动），否则走项目 ABP_Unarmed（哨兵）
			if (LocomotionBlendSpace)
			{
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

			// 对齐胶囊体：复制模板角色 BP_ThirdPersonCharacter 的 Mesh 相对变换（Z 下移 + 朝向偏转），避免半截埋地/悬浮
			if (UBlueprint* TemplateCharBP = LoadObject<UBlueprint>(nullptr, TEXT("/Game/ThirdPerson/Blueprints/BP_ThirdPersonCharacter.BP_ThirdPersonCharacter")))
			{
				if (const ACharacter* TemplateCDO = Cast<ACharacter>(TemplateCharBP->GeneratedClass->GetDefaultObject()))
				{
					if (const USkeletalMeshComponent* TemplateMesh = TemplateCDO->GetMesh())
					{
						EnemyMesh->SetRelativeLocation(TemplateMesh->GetRelativeLocation(), false);
						EnemyMesh->SetRelativeRotation(TemplateMesh->GetRelativeRotation(), false);
					}
				}
			}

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

	// CDO 烘焙可见网格体：引擎基础形状立方体缩到 50cm（原生 Mesh 组件缺省无网格，不可见没法测）
	if (ASwarmDrone* DroneCDO = Cast<ASwarmDrone>(DroneBP->GeneratedClass->GetDefaultObject()))
	{
		UStaticMesh* CubeMesh = LoadObject<UStaticMesh>(nullptr, TEXT("/Engine/BasicShapes/SM_Cube.SM_Cube"));
		if (!CubeMesh)
		{
			CubeMesh = LoadObject<UStaticMesh>(nullptr, TEXT("/Engine/BasicShapes/Cube.Cube"));
		}
		if (CubeMesh && DroneCDO->Mesh)
		{
			DroneCDO->Mesh->SetStaticMesh(CubeMesh);
			DroneCDO->Mesh->SetRelativeScale3D(FVector(0.5f));
		}
		else
		{
			UE_LOG(LogTemp, Warning, TEXT("[CyberRuinBuildAssets] 找不到引擎立方体网格，无人机将不可见"));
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

int32 UCyberRuinBuildAssetsCommandlet::Main(const FString& Params)
{
	UE_LOG(LogTemp, Display, TEXT("[CyberRuinBuildAssets] 开始构建怪物 AI 资产……"));

	// ---------- 哨兵 ----------
	UStateTree* SentinelTree = BuildSentinelStateTree();
	if (!SentinelTree || !SaveAsset(SentinelTree))
	{
		return 1;
	}
	// 灰盒表现：常规巡逻步。原方案哨兵保持 ABP_Unarmed，但实机发现该 ABP 对 AI Pawn 不产步行姿态（整场平移，
	// 疑似依赖玩家侧状态；nullrhi 阶段看不见画面所以此前未暴露）——灰盒期四怪统一单节点机制，正式 AnimBP 由模型侧交付时接管
	UBlendSpace1D* PatrolBS = BuildWalkOnlyBlendSpace(TEXT("BS_Sentinel_Patrol"), 500.f);
	if (!PatrolBS || !SaveAsset(PatrolBS))
	{
		return 1;
	}
	FMonsterVisuals SentinelVisuals;
	SentinelVisuals.LocomotionBlendSpace = PatrolBS;
	// 哨兵近战挥击用重击观感的 MM_ChargedAttack；受击替身沿用 MM_Attack_03（HitReact 全家是叠加动画，单节点模式下不可用）
	SentinelVisuals.PrimaryActionAnim = LoadMannequinAnim(TEXT("/Game/Characters/Mannequins/Anims/Unarmed/Attack/MM_ChargedAttack"));
	SentinelVisuals.HitReactAnim = LoadMannequinAnim(TEXT("/Game/Characters/Mannequins/Anims/Unarmed/Attack/MM_Attack_03"));
	SentinelVisuals.DeathAnim = LoadMannequinAnim(TEXT("/Game/Characters/Mannequins/Anims/Death/MM_Death_Front_01"));
	// 哨兵默认开受击测试旗：PIE 走近它 250cm 即自动挨刀，无玩家侧攻击代码也能验收 受击→死亡→留尸→销毁 全链路（玩家侧就绪后关）
	UBlueprint* SentinelAIC = BuildEnemyAIC(TEXT("BP_AIC_Sentinel"), SentinelTree, false, 80.f, true, SentinelVisuals);
	if (!SentinelAIC || !SaveAsset(SentinelAIC))
	{
		return 1;
	}
	UBlueprint* SentinelPawn = BuildEnemyPawn(SentinelAIC, TEXT("BP_Enemy_Sentinel"), 0.f, true, TEXT("Sentinel"), FColor(200, 200, 255), 1.0f, PatrolBS);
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
	// 灰盒表现：潜行步态（纯走拉伸到 500，播放 0.9 提速显鬼祟）+ MM_Attack_01 当背刺击动作
	UBlendSpace1D* ProwlBS = BuildWalkOnlyBlendSpace(TEXT("BS_Predator_Prowl"), 500.f);
	if (!ProwlBS || !SaveAsset(ProwlBS))
	{
		return 1;
	}
	FMonsterVisuals PredatorVisuals;
	PredatorVisuals.LocomotionBlendSpace = ProwlBS;
	PredatorVisuals.LocomotionPlayRate = 0.9f;
	PredatorVisuals.PrimaryActionAnim = LoadMannequinAnim(TEXT("/Game/Characters/Mannequins/Anims/Unarmed/Attack/MM_Attack_01"));
	PredatorVisuals.HitReactAnim = LoadMannequinAnim(TEXT("/Game/Characters/Mannequins/Anims/Unarmed/Attack/MM_Attack_03"));
	PredatorVisuals.DeathAnim = LoadMannequinAnim(TEXT("/Game/Characters/Mannequins/Anims/Death/MM_Death_Front_01"));
	UBlueprint* PredatorAIC = BuildEnemyAIC(TEXT("BP_AIC_Predator"), PredatorTree, false, 50.f, false, PredatorVisuals);
	if (!PredatorAIC || !SaveAsset(PredatorAIC))
	{
		return 1;
	}
	UBlueprint* PredatorPawn = BuildEnemyPawn(PredatorAIC, TEXT("BP_Enemy_Predator"), 420.f, false, TEXT("Predator"), FColor(255, 70, 0), 0.85f, ProwlBS);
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
	// 灰盒表现：重装步态（纯走拉伸到 500，播放 0.8 减速显沉重）+ MM_Attack_02 当开火。
	// 破盾受击用 MM_Attack_03 替身：项目 HitReact 全家是叠加动画，单节点模式没有基姿态可叠会姿势错乱（详见 LoadMannequinAnim 防线）
	UBlendSpace1D* PlodBS = BuildWalkOnlyBlendSpace(TEXT("BS_Arbiter_Plod"), 500.f);
	if (!PlodBS || !SaveAsset(PlodBS))
	{
		return 1;
	}
	FMonsterVisuals ArbiterVisuals;
	ArbiterVisuals.LocomotionBlendSpace = PlodBS;
	ArbiterVisuals.LocomotionPlayRate = 0.8f;
	ArbiterVisuals.PrimaryActionAnim = LoadMannequinAnim(TEXT("/Game/Characters/Mannequins/Anims/Unarmed/Attack/MM_Attack_02"));
	ArbiterVisuals.HitReactAnim = LoadMannequinAnim(TEXT("/Game/Characters/Mannequins/Anims/Unarmed/Attack/MM_Attack_03"));
	ArbiterVisuals.DeathAnim = LoadMannequinAnim(TEXT("/Game/Characters/Mannequins/Anims/Death/MM_Death_Front_01"));
	UBlueprint* ArbiterAIC = BuildEnemyAIC(TEXT("BP_AIC_Arbiter"), ArbiterTree, true, 150.f, false, ArbiterVisuals);
	if (!ArbiterAIC || !SaveAsset(ArbiterAIC))
	{
		return 1;
	}
	UBlueprint* ArbiterPawn = BuildEnemyPawn(ArbiterAIC, TEXT("BP_Enemy_Arbiter"), 0.f, false, TEXT("Arbiter"), FColor(0, 150, 255), 1.3f, PlodBS);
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
	// 灰盒表现：大步流走（纯走 500，播放 0.95）
	UBlendSpace1D* StrideBS = BuildWalkOnlyBlendSpace(TEXT("BS_Auditor_Stride"), 500.f);
	if (!StrideBS || !SaveAsset(StrideBS))
	{
		return 1;
	}
	FMonsterVisuals AuditorVisuals;
	AuditorVisuals.LocomotionBlendSpace = StrideBS;
	AuditorVisuals.LocomotionPlayRate = 0.95f;
	// 力场碎表现用受击替身（HitReact 全家是叠加动画，单节点模式不可用，MM_Attack_03 替身沿用）
	AuditorVisuals.HitReactAnim = LoadMannequinAnim(TEXT("/Game/Characters/Mannequins/Anims/Unarmed/Attack/MM_Attack_03"));
	AuditorVisuals.DeathAnim = LoadMannequinAnim(TEXT("/Game/Characters/Mannequins/Anims/Death/MM_Death_Front_01"));

	// 攻击蒙太奇 ×4（§九：拳击/反手=普通近战 20/刀，范围攻击=AOE，勾取臂=偷最贵遗物）：
	// 灰盒映射现有小白人动画（正式动画到位后换蒙太奇内容即可，通知参数编辑器里可调）；
	// 生效帧取动画打击点的近似比例（MM_Attack_01 的 0.35s 与哨兵 StrikeDelay 同源校准过）
	UAnimSequence* PunchAnim = LoadMannequinAnim(TEXT("/Game/Characters/Mannequins/Anims/Unarmed/Attack/MM_Attack_01"));
	UAnimSequence* BackhandAnim = LoadMannequinAnim(TEXT("/Game/Characters/Mannequins/Anims/Unarmed/Attack/MM_Attack_03"));
	UAnimSequence* AoeAnim = LoadMannequinAnim(TEXT("/Game/Characters/Mannequins/Anims/Unarmed/Attack/MM_ChargedAttack"));
	UAnimSequence* GrabAnim = LoadMannequinAnim(TEXT("/Game/Characters/Mannequins/Anims/Unarmed/Attack/MM_Attack_02"));
	UAnimMontage* PunchMontage = BuildAttackMontage(TEXT("AM_Auditor_Punch"), PunchAnim, 0.35f, 220.f, 20, false, 0.f, false);
	UAnimMontage* BackhandMontage = BuildAttackMontage(TEXT("AM_Auditor_Backhand"), BackhandAnim, 0.4f * (BackhandAnim ? BackhandAnim->GetPlayLength() : 1.f), 240.f, 20, false, 0.f, false);
	UAnimMontage* AoeMontage = BuildAttackMontage(TEXT("AM_Auditor_AOE"), AoeAnim, 0.55f * (AoeAnim ? AoeAnim->GetPlayLength() : 1.f), 0.f, 25, true, 320.f, false);
	UAnimMontage* GrabMontage = BuildAttackMontage(TEXT("AM_Auditor_Grab"), GrabAnim, 0.45f * (GrabAnim ? GrabAnim->GetPlayLength() : 1.f), 260.f, 10, false, 0.f, true);
	if (!PunchMontage || !BackhandMontage || !AoeMontage || !GrabMontage
		|| !SaveAsset(PunchMontage) || !SaveAsset(BackhandMontage) || !SaveAsset(AoeMontage) || !SaveAsset(GrabMontage))
	{
		return 1;
	}
	FAuditorMontageSet AuditorMontages;
	AuditorMontages.Punch = PunchMontage;
	AuditorMontages.Backhand = BackhandMontage;
	AuditorMontages.Aoe = AoeMontage;
	AuditorMontages.Grab = GrabMontage;

	// 审计官专属 AIC（ACyberAuditorAIController：力场/回舱/勾取臂/贿赂/240s 狂暴/死亡掉落钩子）
	UBlueprint* AuditorAIC = BuildEnemyAIC(TEXT("BP_AIC_Auditor"), AuditorTree, false, 350.f, false, AuditorVisuals, ACyberAuditorAIController::StaticClass(), AuditorMontages);
	if (!AuditorAIC || !SaveAsset(AuditorAIC))
	{
		return 1;
	}
	UBlueprint* AuditorPawn = BuildEnemyPawn(AuditorAIC, TEXT("BP_Enemy_Auditor"), 0.f, false, TEXT("Auditor"), FColor(220, 0, 255), 1.55f, StrideBS);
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
	// 灰盒表现：故障步态（纯走拉伸到 500，播放 0.75 减速显抽搐感）+ MM_Attack_01 当乱拳动作
	UBlendSpace1D* StaggerBS = BuildWalkOnlyBlendSpace(TEXT("BS_Glitch_Stagger"), 500.f);
	if (!StaggerBS || !SaveAsset(StaggerBS))
	{
		return 1;
	}
	FMonsterVisuals GlitchVisuals;
	GlitchVisuals.LocomotionBlendSpace = StaggerBS;
	GlitchVisuals.LocomotionPlayRate = 0.75f;
	GlitchVisuals.PrimaryActionAnim = LoadMannequinAnim(TEXT("/Game/Characters/Mannequins/Anims/Unarmed/Attack/MM_Attack_01"));
	GlitchVisuals.HitReactAnim = LoadMannequinAnim(TEXT("/Game/Characters/Mannequins/Anims/Unarmed/Attack/MM_Attack_03"));
	GlitchVisuals.DeathAnim = LoadMannequinAnim(TEXT("/Game/Characters/Mannequins/Anims/Death/MM_Death_Front_01"));
	// 血量 60（玩家单发 20 = 3 发）为占位值，故障体不在 v2.4 定稿表内——待数值定稿后确认
	UBlueprint* GlitchAIC = BuildEnemyAIC(TEXT("BP_AIC_Glitch"), GlitchTree, false, 60.f, false, GlitchVisuals, nullptr, FAuditorMontageSet(), true);
	if (!GlitchAIC || !SaveAsset(GlitchAIC))
	{
		return 1;
	}
	UBlueprint* GlitchPawn = BuildEnemyPawn(GlitchAIC, TEXT("BP_Enemy_Glitch"), 0.f, false, TEXT("Glitch"), FColor(0, 255, 255), 0.9f, StaggerBS);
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

	UE_LOG(LogTemp, Display, TEXT("[CyberRuinBuildAssets] 完成：/Game/XuTang/ 下哨兵/掠食者/裁决者/审计官/故障体三件套 + 审计官攻击蒙太奇 ×4 + BP_Drone + BP_SwarmHive"));
	return 0;
}
