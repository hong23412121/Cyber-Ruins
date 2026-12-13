#include "AI/StateTreePredatorTasks.h"

#include "AI/CyberAIFunctionLibrary.h"
#include "AI/CyberEnemyAIController.h"
#include "AIController.h"
#include "Engine/World.h"
#include "GameFramework/Pawn.h"
#include "Navigation/PathFollowingComponent.h"
#include "StateTreeExecutionContext.h"

namespace
{
	bool IsPredatorMoveActive(AAIController* AI)
	{
		return AI && AI->GetPathFollowingComponent()
			&& AI->GetPathFollowingComponent()->GetStatus() == EPathFollowingStatus::Moving;
	}

	/** 环带随机点：绕 Origin 的 [Inner, Outer] 半径环带取随机朝向点 */
	FVector RandomPredatorRingPoint(const FVector& Origin, float Inner, float Outer)
	{
		const float Angle = FMath::FRandRange(0.f, 2.f * PI);
		const float Radius = FMath::FRandRange(Inner, Outer);
		return Origin + FVector(FMath::Cos(Angle), FMath::Sin(Angle), 0.f) * Radius;
	}
}

// ---------------- 索敌漫游 ----------------

FStateTreePredatorRoamTask::FStateTreePredatorRoamTask()
{
	bShouldCallTick = true;
	bShouldCopyBoundPropertiesOnTick = false;
	bShouldCopyBoundPropertiesOnExitState = false;
}

EStateTreeRunStatus FStateTreePredatorRoamTask::EnterState(FStateTreeExecutionContext& Context, const FStateTreeTransitionResult& Transition) const
{
	FInstanceDataType& InstanceData = Context.GetInstanceData(*this);
	if (!InstanceData.AIController)
	{
		return EStateTreeRunStatus::Failed;
	}

	InstanceData.LastRequestTime = -1.f;
	return EStateTreeRunStatus::Running;
}

EStateTreeRunStatus FStateTreePredatorRoamTask::Tick(FStateTreeExecutionContext& Context, const float DeltaTime) const
{
	FInstanceDataType& InstanceData = Context.GetInstanceData(*this);
	AAIController* AI = InstanceData.AIController.Get();
	UWorld* World = AI ? AI->GetWorld() : nullptr;
	if (!AI || !AI->GetPawn() || !World)
	{
		return EStateTreeRunStatus::Failed;
	}

	// 到达/走不通 → 冷却半秒取下一个环带点继续游走（坏点自愈，永续漫游）
	if (!IsPredatorMoveActive(AI) && World->GetTimeSeconds() - InstanceData.LastRequestTime > 0.5f)
	{
		const ACyberEnemyAIController* EnemyAIC = Cast<ACyberEnemyAIController>(AI);
		const FVector Origin = EnemyAIC ? EnemyAIC->HomeLocation : AI->GetPawn()->GetActorLocation();
		const FVector Point = RandomPredatorRingPoint(Origin, InstanceData.RoamInnerRadius, InstanceData.RoamOuterRadius);
		AI->MoveToLocation(Point, 100.f, true, true, true);
		InstanceData.LastRequestTime = World->GetTimeSeconds();
	}
	return EStateTreeRunStatus::Running;
}

// ---------------- 绕后接近 ----------------

FStateTreePredatorFlankTask::FStateTreePredatorFlankTask()
{
	bShouldCallTick = true;
	bShouldCopyBoundPropertiesOnTick = false;
	bShouldCopyBoundPropertiesOnExitState = false;
}

EStateTreeRunStatus FStateTreePredatorFlankTask::EnterState(FStateTreeExecutionContext& Context, const FStateTreeTransitionResult& Transition) const
{
	FInstanceDataType& InstanceData = Context.GetInstanceData(*this);
	ACyberEnemyAIController* EnemyAIC = Cast<ACyberEnemyAIController>(InstanceData.AIController.Get());
	UWorld* World = EnemyAIC ? EnemyAIC->GetWorld() : nullptr;
	if (!EnemyAIC || !EnemyAIC->CurrentTarget || !World)
	{
		return EStateTreeRunStatus::Failed;
	}

	// 取点失败不再 Failed（OnStateCompleted 不分成败，Failed 会兜进背刺空冲——12-13 日志实锤）：
	// 标记无效 + Running，Tick 按 RepathInterval 重试，取到点立刻出发；期间目标丢失走 EnemyLost 转换
	InstanceData.bFlankPointValid = UCyberAIFunctionLibrary::GetFlankPoint(
		EnemyAIC->CurrentTarget, InstanceData.FlankDistance, InstanceData.SampleArcDegrees, InstanceData.FlankPoint);
	if (!InstanceData.bFlankPointValid)
	{
		UE_LOG(LogTemp, Display, TEXT("[掠食者] %s 绕后取点失败（背后无导航网格），原地每 %.1fs 重试"),
			*GetNameSafe(EnemyAIC->GetPawn()), InstanceData.RepathInterval);
	}
	InstanceData.LastRepathTime = World->GetTimeSeconds();
	if (InstanceData.bFlankPointValid)
	{
		EnemyAIC->MoveToLocation(InstanceData.FlankPoint, InstanceData.AcceptanceRadius, true, true, true);
	}
	return EStateTreeRunStatus::Running;
}

EStateTreeRunStatus FStateTreePredatorFlankTask::Tick(FStateTreeExecutionContext& Context, const float DeltaTime) const
{
	FInstanceDataType& InstanceData = Context.GetInstanceData(*this);
	ACyberEnemyAIController* EnemyAIC = Cast<ACyberEnemyAIController>(InstanceData.AIController.Get());
	UWorld* World = EnemyAIC ? EnemyAIC->GetWorld() : nullptr;
	AActor* Target = EnemyAIC ? EnemyAIC->CurrentTarget.Get() : nullptr;
	if (!EnemyAIC || !Target || !EnemyAIC->GetPawn() || !World)
	{
		return EStateTreeRunStatus::Failed;
	}

	// 到达绕后点 → 转背刺判定（只在持有本次有效绕后点时判到达，防取样失败后拿旧点误判）
	if (InstanceData.bFlankPointValid
		&& !IsPredatorMoveActive(InstanceData.AIController.Get())
		&& FVector::Dist2D(EnemyAIC->GetPawn()->GetActorLocation(), InstanceData.FlankPoint) <= InstanceData.AcceptanceRadius + 60.f)
	{
		UE_LOG(LogTemp, Display, TEXT("[掠食者] %s 已绕到目标背后，进背刺判定（距目标 %.0fcm、距绕后点 %.0fcm、绕后点=%s、掠食者=%s、目标朝向 %.0f°）"),
			*GetNameSafe(EnemyAIC->GetPawn()),
			FVector::Dist2D(EnemyAIC->GetPawn()->GetActorLocation(), Target->GetActorLocation()),
			FVector::Dist2D(EnemyAIC->GetPawn()->GetActorLocation(), InstanceData.FlankPoint),
			*InstanceData.FlankPoint.ToCompactString(),
			*EnemyAIC->GetPawn()->GetActorLocation().ToCompactString(),
			Target->GetActorRotation().Yaw);
		return EStateTreeRunStatus::Succeeded;
	}

	// 按间隔刷新绕后点跟随（取样失败也在此重试：背后没导航网格时原地等，取到点立刻出发）
	if (World->GetTimeSeconds() - InstanceData.LastRepathTime >= InstanceData.RepathInterval)
	{
		if (UCyberAIFunctionLibrary::GetFlankPoint(Target, InstanceData.FlankDistance, InstanceData.SampleArcDegrees, InstanceData.FlankPoint))
		{
			InstanceData.bFlankPointValid = true;
			EnemyAIC->MoveToLocation(InstanceData.FlankPoint, InstanceData.AcceptanceRadius, true, true, true);
		}
		else
		{
			InstanceData.bFlankPointValid = false;
		}
		InstanceData.LastRepathTime = World->GetTimeSeconds();
	}
	return EStateTreeRunStatus::Running;
}

// ---------------- 贴身背刺 ----------------

FStateTreePredatorBackstabTask::FStateTreePredatorBackstabTask()
{
	bShouldCallTick = false;
	bShouldCopyBoundPropertiesOnTick = false;
	bShouldCopyBoundPropertiesOnExitState = false;
}

EStateTreeRunStatus FStateTreePredatorBackstabTask::EnterState(FStateTreeExecutionContext& Context, const FStateTreeTransitionResult& Transition) const
{
	FInstanceDataType& InstanceData = Context.GetInstanceData(*this);
	ACyberEnemyAIController* EnemyAIC = Cast<ACyberEnemyAIController>(InstanceData.AIController.Get());
	AActor* Target = EnemyAIC ? EnemyAIC->CurrentTarget.Get() : nullptr;
	UWorld* World = EnemyAIC ? EnemyAIC->GetWorld() : nullptr;
	if (!EnemyAIC || !Target || !EnemyAIC->GetPawn() || !World)
	{
		return EStateTreeRunStatus::Failed;
	}

	// 12-13 用户定稿：废弃"绕后取点→冲刺"流程——识别到人直接追击，进圈即刺。
	// 原流程绕到目标背后 22.5m 再冲刺 30m，耗时远超直接攻击，且冲刺请求被目标移动掐断 = "贴身距离不够"循环
	InstanceData.AIController->StopMovement();
	InstanceData.AIController->SetFocus(Target);

	const FVector Offset = EnemyAIC->GetPawn()->GetActorLocation() - Target->GetActorLocation();
	const float Distance = Offset.Size2D();
	if (Distance > InstanceData.BackstabRange)
	{
		// 树级 TargetInRange 门槛兜底（正常进不来这里）
		return EStateTreeRunStatus::Failed;
	}

	// 背后 110° 扇形（12-12 用户确认侧后可接受）：目标前向与"目标→掠食者"方向点积 < -cos55°≈-0.342
	const FVector ToPredator = Offset.GetSafeNormal2D();
	const FVector Facing = Target->GetActorForwardVector().GetSafeNormal2D();
	const float Dot = FVector::DotProduct(Facing, ToPredator);
	const bool bBackstab = Dot < -0.342f;
	const int32 Damage = bBackstab ? InstanceData.Damage : FMath::Max(1, InstanceData.Damage / 2);
	const bool bApplied = UCyberAIFunctionLibrary::ApplyDamageToActor(Target, Damage, EnemyAIC->GetPawn());
	UE_LOG(LogTemp, Warning, TEXT("[掠食者] %s %s %s（距离 %.0fcm，dot=%.2f）造成 %d 点伤害 → %s"),
		*GetNameSafe(EnemyAIC->GetPawn()), bBackstab ? TEXT("背刺命中") : TEXT("正面刺中"),
		*GetNameSafe(Target), Distance, Dot, Damage,
		bApplied ? TEXT("已调 ApplyDamage 真实扣血") : TEXT("目标未实现伤害接口，等待玩家侧血量系统"));
	EnemyAIC->PlayPrimaryAction();
	EnemyAIC->LastAttackTime = World->GetTimeSeconds(); // 冷却锚点：AttackReady 条件读
	return EStateTreeRunStatus::Succeeded;
}

// ---------------- 被发现游走 ----------------

FStateTreePredatorSpottedTask::FStateTreePredatorSpottedTask()
{
	bShouldCallTick = true;
	bShouldCopyBoundPropertiesOnTick = false;
	bShouldCopyBoundPropertiesOnExitState = false;
}

EStateTreeRunStatus FStateTreePredatorSpottedTask::EnterState(FStateTreeExecutionContext& Context, const FStateTreeTransitionResult& Transition) const
{
	FInstanceDataType& InstanceData = Context.GetInstanceData(*this);
	InstanceData.Elapsed = 0.f;
	InstanceData.LastRequestTime = -1.f;

	UE_LOG(LogTemp, Display, TEXT("[掠食者] %s 被玩家察觉！掉头撤离 %.1f 秒后重新找时机"),
		*GetNameSafe(InstanceData.AIController ? InstanceData.AIController->GetPawn() : nullptr), InstanceData.WanderSeconds);
	return EStateTreeRunStatus::Running;
}

EStateTreeRunStatus FStateTreePredatorSpottedTask::Tick(FStateTreeExecutionContext& Context, const float DeltaTime) const
{
	FInstanceDataType& InstanceData = Context.GetInstanceData(*this);
	ACyberEnemyAIController* EnemyAIC = Cast<ACyberEnemyAIController>(InstanceData.AIController.Get());
	UWorld* World = EnemyAIC ? EnemyAIC->GetWorld() : nullptr;
	AActor* Target = EnemyAIC ? EnemyAIC->CurrentTarget.Get() : nullptr;
	if (!EnemyAIC || !Target || !World)
	{
		return EStateTreeRunStatus::Failed;
	}

	InstanceData.Elapsed += DeltaTime;
	if (InstanceData.Elapsed >= InstanceData.WanderSeconds)
	{
		UE_LOG(LogTemp, Display, TEXT("[掠食者] %s 撤离完毕，回索敌漫游再找时机"), *GetNameSafe(EnemyAIC->GetPawn()));
		return EStateTreeRunStatus::Succeeded;
	}

	// 掉头撤离：沿"玩家→掠食者"方向再退 WanderRadius~2×WanderRadius（重取点时方向随位置刷新）。
	// 原版围着玩家转圈游走，观感上就是"在离我不远的地方晃悠还不来偷背"——被看见的正确观感是逃走另找时机
	if (!IsPredatorMoveActive(InstanceData.AIController.Get()) && World->GetTimeSeconds() - InstanceData.LastRequestTime > 0.5f)
	{
		const FVector AwayDir = (EnemyAIC->GetPawn()->GetActorLocation() - Target->GetActorLocation()).GetSafeNormal2D();
		const FVector Point = EnemyAIC->GetPawn()->GetActorLocation()
			+ AwayDir * FMath::FRandRange(InstanceData.WanderRadius, InstanceData.WanderRadius * 2.f);
		EnemyAIC->MoveToLocation(Point, 100.f, true, true, true);
		InstanceData.LastRequestTime = World->GetTimeSeconds();
	}
	return EStateTreeRunStatus::Running;
}
