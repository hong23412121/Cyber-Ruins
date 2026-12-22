#include "AI/StateTreeSentinelTasks.h"

#include "AI/CyberAIFunctionLibrary.h"
#include "AI/AntiStuckComponent.h"
#include "AI/CyberEnemyAIController.h"
#include "AI/PatrolRouteComponent.h"
#include "AIController.h"
#include "AITypes.h"
#include "Components/CapsuleComponent.h"
#include "Engine/World.h"
#include "GameFramework/Character.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "GameFramework/Pawn.h"
#include "Navigation/PathFollowingComponent.h"
#include "StateTreeExecutionContext.h"

namespace
{
	/** 寻路组件当前是否在移动 */
	bool IsSentinelMoveActive(AAIController* AI)
	{
		return AI && AI->GetPathFollowingComponent()
			&& AI->GetPathFollowingComponent()->GetStatus() == EPathFollowingStatus::Moving;
	}

	/** 悬浮怪（重力关闭）：目标 Z 压平到自身高度 + 直线移动（不走地面 NavMesh——
	 *  路径点 Z 在地面，悬空怪被垂直差卡死 → AntiStuck 误判 → 解卡传送闪现循环）。
	 *  非悬浮怪返回 Failed，调用方退回 MoveToActor */
	EPathFollowingRequestResult::Type HoverMoveTo(AAIController* AI, const FVector& TargetLoc, float AcceptanceRadius)
	{
		APawn* MyPawn = AI ? AI->GetPawn() : nullptr;
		if (!MyPawn)
		{
			return EPathFollowingRequestResult::Failed;
		}
		ACharacter* Char = Cast<ACharacter>(MyPawn);
		if (!Char || !Char->GetCharacterMovement() || Char->GetCharacterMovement()->MovementMode != MOVE_Flying)
		{
			return EPathFollowingRequestResult::Failed;
		}
		FVector HoverTarget = TargetLoc;
		// 压平基准用【脚底】而非胶囊中心：PathFollowingComponent 用 GetFeetLocation 计算移动方向，
		// Goal 用中心 Z 会自带 +胶囊半高 的向上分量 → 每次重发基准上移 → 正反馈越飞越高
		const float CapsuleHalf = Char->GetCapsuleComponent()
			? static_cast<float>(Char->GetCapsuleComponent()->GetScaledCapsuleHalfHeight()) : 0.f;
		HoverTarget.Z = MyPawn->GetActorLocation().Z - CapsuleHalf;
		return AI->MoveToLocation(HoverTarget, AcceptanceRadius, true, false, false);
	}

	/** MoveToActor 结果转文案（诊断日志用） */
	const TCHAR* PathRequestResultText(EPathFollowingRequestResult::Type Result)
	{
		switch (Result)
		{
		case EPathFollowingRequestResult::Type::AlreadyAtGoal: return TEXT("AlreadyAtGoal");
		case EPathFollowingRequestResult::Type::Failed: return TEXT("Failed");
		default: return TEXT("Moving");
		}
	}

	/** MoveToActor 但到达判定不含目标胶囊半径（12-16 掠食者站桩根因修复）：
	 *  引擎 FAIMoveRequest 构造默认 bReachTestIncludesGoalRadius=true（AITypes.cpp 实锤），
	 *  HasReachedInternal 的 UseRadius = AcceptanceRadius + GoalRadius + AgentRadius×1.1——
	 *  玩家 x4 胶囊 ~135cm 被加进停止距离：名义追停 300 实际停 435（12-16 诊断日志实锤 435），
	 *  卡进背刺触发圈 400 外的 400~435 死区环带 = AlreadyAtGoal 不再移动 + TargetInRange 永假 = 永久站桩。
	 *  12-13 的 bStopOnOverlap=false 只关了 agent 半径（AgentRadiusMultiplier=0），goal 半径漏关——本函数补齐。
	 *  关掉后停止距离 = 名义值，恢复"追停 ≤ 攻击触发"不变式（掠食者 300<400 / 哨兵 2000<2200 / 裁决者 2000<2400）。 */
	EPathFollowingRequestResult::Type MoveToActorExactStop(AAIController* AI, AActor* Goal, float AcceptanceRadius)
	{
		FAIMoveRequest Req(Goal);
		Req.SetAcceptanceRadius(AcceptanceRadius);
		Req.SetReachTestIncludesAgentRadius(false);
		Req.SetReachTestIncludesGoalRadius(false);
		Req.SetUsePathfinding(true);
		Req.SetAllowPartialPath(true);
		Req.SetProjectGoalLocation(true);
		Req.SetCanStrafe(true);
		return AI->MoveTo(Req).Code;
	}
}

// ---------------- 取巡逻点 ----------------

FStateTreeGetPatrolPointTask::FStateTreeGetPatrolPointTask()
{
	bShouldCallTick = false;
	bShouldCopyBoundPropertiesOnTick = false;
	bShouldCopyBoundPropertiesOnExitState = false;
}

EStateTreeRunStatus FStateTreeGetPatrolPointTask::EnterState(FStateTreeExecutionContext& Context, const FStateTreeTransitionResult& Transition) const
{
	FInstanceDataType& InstanceData = Context.GetInstanceData(*this);
	if (!InstanceData.AIController)
	{
		return EStateTreeRunStatus::Failed;
	}

	APawn* Pawn = InstanceData.AIController->GetPawn();
	UPatrolRouteComponent* Route = Pawn ? Pawn->FindComponentByClass<UPatrolRouteComponent>() : nullptr;
	if (!Route)
	{
		return EStateTreeRunStatus::Failed;
	}

	AActor* Point = Route->GetCurrentPoint();
	if (!Point)
	{
		Route->Advance();
		Point = Route->GetCurrentPoint();
	}
	if (!Point)
	{
		return EStateTreeRunStatus::Failed;
	}

	InstanceData.OutPoint = Point;
	Route->Advance();
	return EStateTreeRunStatus::Succeeded;
}

// ---------------- 巡逻移动 ----------------

FStateTreePatrolMoveTask::FStateTreePatrolMoveTask()
{
	bShouldCallTick = true;
	bShouldCopyBoundPropertiesOnTick = false;
	bShouldCopyBoundPropertiesOnExitState = false;
}

EStateTreeRunStatus FStateTreePatrolMoveTask::EnterState(FStateTreeExecutionContext& Context, const FStateTreeTransitionResult& Transition) const
{
	FInstanceDataType& InstanceData = Context.GetInstanceData(*this);
	if (!InstanceData.AIController)
	{
		return EStateTreeRunStatus::Failed;
	}

	APawn* Pawn = InstanceData.AIController->GetPawn();
	UPatrolRouteComponent* Route = Pawn ? Pawn->FindComponentByClass<UPatrolRouteComponent>() : nullptr;
	if (!Route)
	{
		UE_LOG(LogTemp, Warning, TEXT("[Patrol] %s 没挂 PatrolRouteComponent，巡逻状态失败"), *GetNameSafe(Pawn));
		return EStateTreeRunStatus::Failed; // 没挂巡逻组件：状态失败，转换兜底
	}

	// 巡逻慢速（12-13 用户定稿：巡逻要慢"像漫无目的"，追击保持原速）：进状态降速，ExitState 恢复
	if (ACharacter* CharPawn = Cast<ACharacter>(Pawn))
	{
		if (UCharacterMovementComponent* CharMove = CharPawn->GetCharacterMovement())
		{
			InstanceData.OriginalSpeed = CharMove->MaxWalkSpeed;
			CharMove->MaxWalkSpeed = InstanceData.PatrolSpeed;
		}
	}

	// 任务内自循环：到达/走不通时 Tick 里取下一点继续走，永不主动完成
	AActor* Point = Route->GetCurrentPoint();
	if (!Point)
	{
		Route->Advance();
		Point = Route->GetCurrentPoint();
	}
	if (Point)
	{
		const EPathFollowingRequestResult::Type Result =
			InstanceData.AIController->MoveToActor(Point, InstanceData.AcceptanceRadius);
		InstanceData.bLastRequestAtGoal = (Result == EPathFollowingRequestResult::AlreadyAtGoal);
		UE_LOG(LogTemp, Display, TEXT("[Patrol] %s EnterState → %s MoveTo=%s（路线共 %d 点）"),
			*GetNameSafe(Pawn), *GetNameSafe(Point), PathRequestResultText(Result), Route->Points.Num());
	}
	else
	{
		UE_LOG(LogTemp, Warning, TEXT("[Patrol] %s EnterState：路线为空（%d 点），站桩待命"), *GetNameSafe(Pawn), Route->Points.Num());
	}
	return EStateTreeRunStatus::Running;
}

EStateTreeRunStatus FStateTreePatrolMoveTask::Tick(FStateTreeExecutionContext& Context, const float DeltaTime) const
{
	FInstanceDataType& InstanceData = Context.GetInstanceData(*this);
	AAIController* AI = InstanceData.AIController;
	if (!AI || !AI->GetPawn())
	{
		return EStateTreeRunStatus::Failed;
	}

	// 走完了（或这次目标走不通）→ 取下一个点继续：坏点自动跳过，巡逻自愈。
	// AlreadyAtGoal（已站在点旁，单点路线常态）不再换点重发——否则每帧 Advance+重发刷日志
	if (!IsSentinelMoveActive(AI) && !InstanceData.bLastRequestAtGoal)
	{
		UPatrolRouteComponent* Route = AI->GetPawn()->FindComponentByClass<UPatrolRouteComponent>();
		if (!Route)
		{
			return EStateTreeRunStatus::Failed;
		}
		Route->Advance();

		if (AActor* NextPoint = Route->GetCurrentPoint())
		{
			const EPathFollowingRequestResult::Type Result =
				AI->MoveToActor(NextPoint, InstanceData.AcceptanceRadius);
			InstanceData.bLastRequestAtGoal = (Result == EPathFollowingRequestResult::AlreadyAtGoal);
			UE_LOG(LogTemp, Display, TEXT("[Patrol] %s 换点 → %s MoveTo=%s"),
				*GetNameSafe(AI->GetPawn()), *GetNameSafe(NextPoint), PathRequestResultText(Result));
		}
	}
	return EStateTreeRunStatus::Running;
}

void FStateTreePatrolMoveTask::ExitState(FStateTreeExecutionContext& Context, const FStateTreeTransitionResult& Transition) const
{
	// 被转换切走（看见敌人/解卡）时停掉在途移动 + 恢复追击速度（巡逻慢速只在巡逻态生效）
	if (FInstanceDataType& InstanceData = Context.GetInstanceData(*this); InstanceData.AIController)
	{
		InstanceData.AIController->StopMovement();
		if (InstanceData.OriginalSpeed > 0.f)
		{
			if (ACharacter* CharPawn = Cast<ACharacter>(InstanceData.AIController->GetPawn()))
			{
				if (UCharacterMovementComponent* CharMove = CharPawn->GetCharacterMovement())
				{
					CharMove->MaxWalkSpeed = InstanceData.OriginalSpeed;
				}
			}
		}
	}
}

// ---------------- 追击目标 ----------------

FStateTreeChaseTargetTask::FStateTreeChaseTargetTask()
{
	bShouldCallTick = true;
	bShouldCopyBoundPropertiesOnTick = false;
	bShouldCopyBoundPropertiesOnExitState = false;
}

EStateTreeRunStatus FStateTreeChaseTargetTask::EnterState(FStateTreeExecutionContext& Context, const FStateTreeTransitionResult& Transition) const
{
	FInstanceDataType& InstanceData = Context.GetInstanceData(*this);

	// 目标直接来自 AIC（感知回调先写 CurrentTarget 再发事件，顺序有保证）
	const ACyberEnemyAIController* EnemyAIC = Cast<ACyberEnemyAIController>(InstanceData.AIController.Get());
	if (!EnemyAIC || !EnemyAIC->CurrentTarget)
	{
		return EStateTreeRunStatus::Failed;
	}

	// 追击提速（ChaseSpeed > 0 时）：进状态改 MaxWalkSpeed，ExitState 恢复——掠食者冲刺追人用
	if (InstanceData.ChaseSpeed > 0.f)
	{
		if (ACharacter* CharPawn = Cast<ACharacter>(InstanceData.AIController->GetPawn()))
		{
			if (UCharacterMovementComponent* CharMove = CharPawn->GetCharacterMovement())
			{
				InstanceData.OriginalSpeed = CharMove->MaxWalkSpeed;
				CharMove->MaxWalkSpeed = InstanceData.ChaseSpeed;
			}
		}
	}

	InstanceData.LastTarget = EnemyAIC->CurrentTarget;
	InstanceData.LastRequestedGoal = EnemyAIC->CurrentTarget->GetActorLocation();
	EPathFollowingRequestResult::Type ReqResult =
		HoverMoveTo(InstanceData.AIController.Get(), EnemyAIC->CurrentTarget->GetActorLocation(), InstanceData.AcceptanceRadius);
	// 12-16 根因修复：回退寻路用 MoveToActorExactStop——bStopOnOverlap=false 只关 agent 半径，
	// FAIMoveRequest 默认还含 goal 胶囊半径（玩家 x4 ~135 → 实停 300+135=435 > 背刺圈 400 = 站桩死区）
	if (ReqResult == EPathFollowingRequestResult::Failed)
	{
		ReqResult = MoveToActorExactStop(InstanceData.AIController.Get(), EnemyAIC->CurrentTarget, InstanceData.AcceptanceRadius);
	}
	InstanceData.bLastRequestAtGoal = (ReqResult == EPathFollowingRequestResult::AlreadyAtGoal);
	InstanceData.bLastRequestFailed = (ReqResult == EPathFollowingRequestResult::Failed);
	InstanceData.PathFailSeconds = 0.f;
	UE_LOG(LogTemp, Display, TEXT("[追杀] %s 进入追杀（目标 %s，停止半径 %.0f，寻路=%s）"),
		*GetNameSafe(InstanceData.AIController->GetPawn()), *EnemyAIC->CurrentTarget->GetName(),
		InstanceData.AcceptanceRadius, PathRequestResultText(ReqResult));
	return EStateTreeRunStatus::Running;
}

EStateTreeRunStatus FStateTreeChaseTargetTask::Tick(FStateTreeExecutionContext& Context, const float DeltaTime) const
{
	FInstanceDataType& InstanceData = Context.GetInstanceData(*this);
	const ACyberEnemyAIController* EnemyAIC = Cast<ACyberEnemyAIController>(InstanceData.AIController.Get());
	if (!EnemyAIC)
	{
		return EStateTreeRunStatus::Failed;
	}

	// 目标没了 → Failed（转换兜回巡逻）；换目标 → 重新寻路；走完/走不通且目标还在 → 重发；
	// 悬浮怪直线请求是固定点（不追踪目标），目标挪动超 150cm 须重发，否则目标移动时永远追旧点
	AActor* Target = EnemyAIC->CurrentTarget;
	if (!Target)
	{
		return EStateTreeRunStatus::Failed;
	}

	const FVector TargetLoc = Target->GetActorLocation();
	// 悬浮怪直线请求是固定点（不追踪目标），目标挪动超 150cm 须重发；地面怪走 MoveToActorExactStop
	// 引擎自动跟随移动目标——手动重发每帧打断引擎跟随 = 原地转圈（12-17 成百上千条"目标挪动"日志实锤）。
	// 重发条件只对悬浮怪生效。
	ACharacter* ChaseChar = Cast<ACharacter>(InstanceData.AIController->GetPawn());
	const bool bHoverChase = ChaseChar && ChaseChar->GetCharacterMovement()
		&& ChaseChar->GetCharacterMovement()->MovementMode == MOVE_Flying;
	const bool bGoalMoved = bHoverChase
		&& FVector::Dist2D(TargetLoc, InstanceData.LastRequestedGoal) > 150.f;
	// AlreadyAtGoal（已停进追停半径）不再每帧重发——目标挪动/换目标/真移动结束才重发，防刷屏；
	// 寻路失败的重发按 0.25s 节流（2s 放弃窗口内不再每帧刷百行日志）
	UWorld* World = InstanceData.AIController->GetWorld();
	const float Now = World ? World->GetTimeSeconds() : 0.f;
	const bool bMoveActive = IsSentinelMoveActive(InstanceData.AIController);
	const bool bNeedsRetry = !bMoveActive && !InstanceData.bLastRequestAtGoal;
	const bool bRetryAllowed = !InstanceData.bLastRequestFailed
		|| (Now - InstanceData.LastFailRetryTime >= 0.25f);
	if (Target != InstanceData.LastTarget || bGoalMoved || (bNeedsRetry && bRetryAllowed))
	{
		InstanceData.LastTarget = Target;
		InstanceData.LastRequestedGoal = TargetLoc;
		EPathFollowingRequestResult::Type ReqResult =
			HoverMoveTo(InstanceData.AIController.Get(), TargetLoc, InstanceData.AcceptanceRadius);
		if (ReqResult == EPathFollowingRequestResult::Failed)
		{
			ReqResult = MoveToActorExactStop(InstanceData.AIController.Get(), Target, InstanceData.AcceptanceRadius);
		}
		InstanceData.bLastRequestAtGoal = (ReqResult == EPathFollowingRequestResult::AlreadyAtGoal);
		InstanceData.bLastRequestFailed = (ReqResult == EPathFollowingRequestResult::Failed);
		// 寻路连续失败累计（目标在导航网格外/走不通）：AntiStuck 只认 Moving 状态救不了这种，
		// 超 2 秒放弃回基础态，防"不追不打不回家"的雕像（12-13 哨兵日志实锤：几百条 Failed 重发）
		if (ReqResult == EPathFollowingRequestResult::Failed)
		{
			InstanceData.PathFailSeconds += DeltaTime;
			InstanceData.LastFailRetryTime = Now;
		}
		else
		{
			InstanceData.PathFailSeconds = 0.f;
		}
		// 重发寻路日志节流（12-22：75 只怪互殴期每拳 800cm 击退把目标打飞→路径高频失效重发，
		// 单局 511 条刷屏；重发本身即自愈机制不动，只节流日志——全局 0.5s 一条保活性可见不淹日志）
		static float LastRepathLogTime = -1.f;
		if (Now - LastRepathLogTime >= 0.5f)
		{
			LastRepathLogTime = Now;
			UE_LOG(LogTemp, Display, TEXT("[追杀] %s 重发寻路（目标 %s，寻路=%s%s）"),
				*GetNameSafe(InstanceData.AIController->GetPawn()), *Target->GetName(), PathRequestResultText(ReqResult),
				bGoalMoved ? TEXT("，目标挪动") : TEXT(""));
		}
	}
	else if (bMoveActive)
	{
		InstanceData.PathFailSeconds = 0.f; // 正在走：失败计时清零
	}

	// 追击全程面向目标（bFaceTargetWhileStanding 开启时，12-13 审计官专属）：
	// 修订——原"移动中清面向防倒退走"会冻结朝向，玩家斜向跑出 140° 感知锥 5s 即脱战 = "跑开就不追了"
	//（1638cm 丢失实锤）；现移动/站定全程盯人，追击中锥始终罩住目标。追人时面向=移动方向，无倒退观感
	if (InstanceData.bFaceTargetWhileStanding)
	{
		InstanceData.AIController->SetFocus(Target);
	}

	// 放弃追击：目标持续不可达（站导航网格外），回基础态等下次看见再试
	if (InstanceData.PathFailSeconds >= 2.f)
	{
		UE_LOG(LogTemp, Warning, TEXT("[追杀] %s 寻路连续失败 %.1fs（目标不可达），放弃追击回基础态"),
			*GetNameSafe(InstanceData.AIController->GetPawn()), InstanceData.PathFailSeconds);
		return EStateTreeRunStatus::Failed;
	}
	return EStateTreeRunStatus::Running;
}

void FStateTreeChaseTargetTask::ExitState(FStateTreeExecutionContext& Context, const FStateTreeTransitionResult& Transition) const
{
	if (FInstanceDataType& InstanceData = Context.GetInstanceData(*this); InstanceData.AIController)
	{
		InstanceData.AIController->StopMovement();
		// 追击提速恢复（ChaseSpeed > 0 时才有捕获值）
		if (InstanceData.ChaseSpeed > 0.f && InstanceData.OriginalSpeed > 0.f)
		{
			if (ACharacter* CharPawn = Cast<ACharacter>(InstanceData.AIController->GetPawn()))
			{
				if (UCharacterMovementComponent* CharMove = CharPawn->GetCharacterMovement())
				{
					CharMove->MaxWalkSpeed = InstanceData.OriginalSpeed;
				}
			}
		}
	}
	// LastTarget 留作下次对比，无需清
}

// ---------------- 解卡挪窝 ----------------

FStateTreeWarpUnstuckTask::FStateTreeWarpUnstuckTask()
{
	bShouldCallTick = false;
	bShouldCopyBoundPropertiesOnTick = false;
	bShouldCopyBoundPropertiesOnExitState = false;
}

EStateTreeRunStatus FStateTreeWarpUnstuckTask::EnterState(FStateTreeExecutionContext& Context, const FStateTreeTransitionResult& Transition) const
{
	FInstanceDataType& InstanceData = Context.GetInstanceData(*this);
	if (!InstanceData.AIController || !InstanceData.AIController->GetPawn())
	{
		return EStateTreeRunStatus::Failed;
	}

	const FVector Before = InstanceData.AIController->GetPawn()->GetActorLocation();
	// 半径逐级放大重试（12-22 掠食者实锤：75 只怪环境被 RVO 挤下导航网格后，小半径搜索全灭 →
	// 解卡失败刷屏几百条原地转圈）：1× 防穿帮优先，失败 ×10，再失败 ×50 大挪窝保命（总比原地雕像强）
	bool bWarped = false;
	for (const float Scale : { 1.f, 10.f, 50.f })
	{
		bWarped = UCyberAIFunctionLibrary::WarpToNearestNavigable(InstanceData.AIController->GetPawn(), InstanceData.SearchRadius * Scale);
		if (bWarped)
		{
			break;
		}
	}
	const FVector After = InstanceData.AIController->GetPawn()->GetActorLocation();
	UE_LOG(LogTemp, Warning, TEXT("[解卡] %s 传送%s：Z %.0f → %.0f%s"),
		*GetNameSafe(InstanceData.AIController->GetPawn()), bWarped ? TEXT("成功") : TEXT("失败"),
		Before.Z, After.Z, bWarped ? TEXT("") : TEXT("（放大到 ×50 仍无可用点，回基础态等卡死重累计再试）"));
	// 失败必须 Failed 回基础态：本任务 bShouldCallTick=false，返回 Running = 无重试无出口的永久冻结
	// 12-13 修：传送成功即清卡死计时（防"传送成功→仍卡死→原地再传"每帧自循环）
	// 12-22 修：失败也清——不清则回基础态 IsStuck 仍真 → 同帧再进解卡死循环（掠食者解卡失败刷屏实锤）；
	// 清后真还卡，AntiStuck 重新 3s 累计再解（体面退避重试）
	if (UAntiStuckComponent* AntiStuck = InstanceData.AIController->GetPawn()->FindComponentByClass<UAntiStuckComponent>())
	{
		AntiStuck->ResetStuck();
	}
	return bWarped
		? EStateTreeRunStatus::Succeeded
		: EStateTreeRunStatus::Failed;
}

// ---------------- 待机 ----------------

FStateTreeIdleTask::FStateTreeIdleTask()
{
	bShouldCallTick = true;
	bShouldCopyBoundPropertiesOnTick = false;
	bShouldCopyBoundPropertiesOnExitState = false;
}

EStateTreeRunStatus FStateTreeIdleTask::EnterState(FStateTreeExecutionContext& Context, const FStateTreeTransitionResult& Transition) const
{
	FInstanceDataType& InstanceData = Context.GetInstanceData(*this);
	if (!InstanceData.AIController)
	{
		return EStateTreeRunStatus::Failed;
	}

	InstanceData.AIController->StopMovement();
	return EStateTreeRunStatus::Running;
}

EStateTreeRunStatus FStateTreeIdleTask::Tick(FStateTreeExecutionContext& Context, const float DeltaTime) const
{
	FInstanceDataType& InstanceData = Context.GetInstanceData(*this);
	APawn* Pawn = InstanceData.AIController ? InstanceData.AIController->GetPawn() : nullptr;
	if (!Pawn)
	{
		return EStateTreeRunStatus::Failed;
	}

	// 原地慢速扫描：出生朝向固定的话感知锥永远扫不到背后，站着=瞎子
	if (InstanceData.ScanDegreesPerSecond > 0.f)
	{
		if (InstanceData.bOscillateScan)
		{
			// 左右张望（12-13 审计官定稿）：±OscillateSweepDegrees 来回——哨兵站岗式，不再 360° 雷达空转
			const float Step = InstanceData.ScanDegreesPerSecond * DeltaTime * InstanceData.ScanDirection;
			InstanceData.ScanAccum += Step;
			if (FMath::Abs(InstanceData.ScanAccum) >= InstanceData.OscillateSweepDegrees)
			{
				InstanceData.ScanAccum = InstanceData.OscillateSweepDegrees * InstanceData.ScanDirection;
				InstanceData.ScanDirection = -InstanceData.ScanDirection; // 到头折返
			}
			Pawn->AddActorWorldRotation(FRotator(0.f, Step, 0.f));
		}
		else
		{
			Pawn->AddActorWorldRotation(FRotator(0.f, InstanceData.ScanDegreesPerSecond * DeltaTime, 0.f));
		}
	}
	return EStateTreeRunStatus::Running;
}

// ---------------- 近战挥击 ----------------

FStateTreeMeleeAttackTask::FStateTreeMeleeAttackTask()
{
	bShouldCallTick = true;
	bShouldCopyBoundPropertiesOnTick = false;
	bShouldCopyBoundPropertiesOnExitState = false;
}

EStateTreeRunStatus FStateTreeMeleeAttackTask::EnterState(FStateTreeExecutionContext& Context, const FStateTreeTransitionResult& Transition) const
{
	FInstanceDataType& InstanceData = Context.GetInstanceData(*this);
	ACyberEnemyAIController* EnemyAIC = Cast<ACyberEnemyAIController>(InstanceData.AIController.Get());
	AActor* Target = EnemyAIC ? EnemyAIC->CurrentTarget.Get() : nullptr;
	UWorld* World = EnemyAIC ? EnemyAIC->GetWorld() : nullptr;
	if (!EnemyAIC || !EnemyAIC->GetPawn() || !Target || !World)
	{
		return EStateTreeRunStatus::Failed;
	}

	// 原地出招：停移动、面向目标、播主行动动画（掠食者背刺同款播放管线，播完 AIC Tick 自动恢复跑动）
	InstanceData.AIController->StopMovement();
	InstanceData.AIController->SetFocus(Target);
	EnemyAIC->PlayPrimaryAction();
	EnemyAIC->LastAttackTime = World->GetTimeSeconds(); // 冷却锚点：AttackReady 条件读
	InstanceData.bStruck = false;
	InstanceData.StrikeTimer = InstanceData.StrikeDelay;
	UE_LOG(LogTemp, Display, TEXT("[Attack] %s 对 %s 出招（命中判定 %.0fcm / %.0fs 后）"),
		*GetNameSafe(EnemyAIC->GetPawn()), *GetNameSafe(Target), InstanceData.HitRange, InstanceData.StrikeDelay);
	return EStateTreeRunStatus::Running;
}

EStateTreeRunStatus FStateTreeMeleeAttackTask::Tick(FStateTreeExecutionContext& Context, const float DeltaTime) const
{
	FInstanceDataType& InstanceData = Context.GetInstanceData(*this);
	ACyberEnemyAIController* EnemyAIC = Cast<ACyberEnemyAIController>(InstanceData.AIController.Get());
	AActor* Target = EnemyAIC ? EnemyAIC->CurrentTarget.Get() : nullptr;
	if (!EnemyAIC || !EnemyAIC->GetPawn() || !Target)
	{
		return EStateTreeRunStatus::Failed;
	}

	// 打击点：StrikeDelay 后做距离命中判定（灰盒约定进圈即中；命中后续由玩家侧/Gameplay 层接伤害）
	if (!InstanceData.bStruck)
	{
		InstanceData.StrikeTimer -= DeltaTime;
		if (InstanceData.StrikeTimer <= 0.f)
		{
			InstanceData.bStruck = true;
			const float Dist = FVector::Dist2D(EnemyAIC->GetPawn()->GetActorLocation(), Target->GetActorLocation());
		if (Dist <= InstanceData.HitRange)
		{
			// 弹道可视化（哨兵激光远程）：眼睛高度 → 目标，命中红/落空黄
			if (InstanceData.bShowTracer)
			{
				const FVector MuzzleLoc = EnemyAIC->GetPawn()->GetActorLocation() + FVector(0.f, 0.f, 150.f);
				DrawDebugLine(EnemyAIC->GetWorld(), MuzzleLoc, Target->GetActorLocation(), FColor::Red, false, 0.5f, 0, 6.f);
			}
			// 怪→玩家真实伤害：目标实现 BPI_Damageable 就真扣血，否则保持日志（玩家侧血量系统就绪自动闭环）
			const bool bApplied = UCyberAIFunctionLibrary::ApplyDamageToActor(Target, InstanceData.Damage, EnemyAIC->GetPawn());
			UE_LOG(LogTemp, Warning, TEXT("[Attack] %s 挥击命中 %s（距离 %.0f ≤ %.0f）造成 %d 点伤害 → %s"),
				*GetNameSafe(EnemyAIC->GetPawn()), *GetNameSafe(Target), Dist, InstanceData.HitRange, InstanceData.Damage,
				bApplied ? TEXT("已调 ApplyDamage 真实扣血") : TEXT("目标未实现伤害接口，等待玩家侧血量系统"));
		}
			else
			{
				UE_LOG(LogTemp, Display, TEXT("[Attack] %s 挥击落空（%s 已拉开 %.0f > %.0f）"),
					*GetNameSafe(EnemyAIC->GetPawn()), *GetNameSafe(Target), Dist, InstanceData.HitRange);
			}
		}
	}

	// 收招：主行动动画播完即回追击（再出招要等 AttackReady 冷却条件放行）
	return EnemyAIC->IsActionPlaying() ? EStateTreeRunStatus::Running : EStateTreeRunStatus::Succeeded;
}
