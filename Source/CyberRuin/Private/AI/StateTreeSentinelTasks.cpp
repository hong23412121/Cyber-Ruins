#include "AI/StateTreeSentinelTasks.h"

#include "AI/CyberAIFunctionLibrary.h"
#include "AI/CyberEnemyAIController.h"
#include "AI/PatrolRouteComponent.h"
#include "AIController.h"
#include "Engine/World.h"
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

	// 走完了（或这次目标走不通）→ 取下一个点继续：坏点自动跳过，巡逻自愈
	if (!IsSentinelMoveActive(AI))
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
			UE_LOG(LogTemp, Display, TEXT("[Patrol] %s 换点 → %s MoveTo=%s"),
				*GetNameSafe(AI->GetPawn()), *GetNameSafe(NextPoint), PathRequestResultText(Result));
		}
	}
	return EStateTreeRunStatus::Running;
}

void FStateTreePatrolMoveTask::ExitState(FStateTreeExecutionContext& Context, const FStateTreeTransitionResult& Transition) const
{
	// 被转换切走（看见敌人/解卡）时停掉在途移动
	if (FInstanceDataType& InstanceData = Context.GetInstanceData(*this); InstanceData.AIController)
	{
		InstanceData.AIController->StopMovement();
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

	InstanceData.LastTarget = EnemyAIC->CurrentTarget;
	InstanceData.AIController->MoveToActor(EnemyAIC->CurrentTarget, InstanceData.AcceptanceRadius);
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

	// 目标没了 → Failed（转换兜回巡逻）；换目标 → 重新寻路；走完/走不通且目标还在 → 重发
	AActor* Target = EnemyAIC->CurrentTarget;
	if (!Target)
	{
		return EStateTreeRunStatus::Failed;
	}

	if (Target != InstanceData.LastTarget || !IsSentinelMoveActive(InstanceData.AIController))
	{
		InstanceData.LastTarget = Target;
		InstanceData.AIController->MoveToActor(Target, InstanceData.AcceptanceRadius);
	}
	return EStateTreeRunStatus::Running;
}

void FStateTreeChaseTargetTask::ExitState(FStateTreeExecutionContext& Context, const FStateTreeTransitionResult& Transition) const
{
	if (FInstanceDataType& InstanceData = Context.GetInstanceData(*this); InstanceData.AIController)
	{
		InstanceData.AIController->StopMovement();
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

	return UCyberAIFunctionLibrary::WarpToNearestNavigable(InstanceData.AIController->GetPawn(), InstanceData.SearchRadius)
		? EStateTreeRunStatus::Succeeded
		: EStateTreeRunStatus::Running;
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
		Pawn->AddActorWorldRotation(FRotator(0.f, InstanceData.ScanDegreesPerSecond * DeltaTime, 0.f));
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
