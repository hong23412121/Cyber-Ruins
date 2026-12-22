#include "AI/StateTreeGlitchTasks.h"

#include "AI/CyberAIFunctionLibrary.h"
#include "AI/CyberEnemyAIController.h"
#include "AIController.h"
#include "Engine/World.h"
#include "GameFramework/Pawn.h"
#include "Navigation/PathFollowingComponent.h"
#include "StateTreeExecutionContext.h"

namespace
{
	bool IsGlitchMoveActive(AAIController* AI)
	{
		return AI && AI->GetPathFollowingComponent()
			&& AI->GetPathFollowingComponent()->GetStatus() == EPathFollowingStatus::Moving;
	}

	/** 环带随机点：绕 Origin 的 [Inner, Outer] 半径环带取随机朝向点 */
	FVector RandomGlitchRingPoint(const FVector& Origin, float Inner, float Outer)
	{
		const float Angle = FMath::FRandRange(0.f, 2.f * PI);
		const float Radius = FMath::FRandRange(Inner, Outer);
		return Origin + FVector(FMath::Cos(Angle), FMath::Sin(Angle), 0.f) * Radius;
	}
}

// ---------------- 随机漫游 ----------------

FStateTreeGlitchRoamTask::FStateTreeGlitchRoamTask()
{
	bShouldCallTick = true;
	bShouldCopyBoundPropertiesOnTick = false;
	bShouldCopyBoundPropertiesOnExitState = false;
}

EStateTreeRunStatus FStateTreeGlitchRoamTask::EnterState(FStateTreeExecutionContext& Context, const FStateTreeTransitionResult& Transition) const
{
	FInstanceDataType& InstanceData = Context.GetInstanceData(*this);
	if (!InstanceData.AIController)
	{
		return EStateTreeRunStatus::Failed;
	}

	// 入场先随机发呆（时长/转向随机）：不同故障体不同步，避免整群齐步走
	InstanceData.bIdling = true;
	InstanceData.IdleTimer = FMath::FRandRange(0.f, InstanceData.IdleSecondsMax);
	InstanceData.ScanDirection = FMath::RandBool() ? 1.f : -1.f;
	InstanceData.ScanAccumulatedDegrees = 0.f;
	InstanceData.LastRequestTime = -1.f;
	return EStateTreeRunStatus::Running;
}

EStateTreeRunStatus FStateTreeGlitchRoamTask::Tick(FStateTreeExecutionContext& Context, const float DeltaTime) const
{
	FInstanceDataType& InstanceData = Context.GetInstanceData(*this);
	AAIController* AI = InstanceData.AIController.Get();
	UWorld* World = AI ? AI->GetWorld() : nullptr;
	if (!AI || !AI->GetPawn() || !World)
	{
		return EStateTreeRunStatus::Failed;
	}

	if (InstanceData.bIdling)
	{
		// 发呆：左右摆动张望（视野锥跟着扫——"行为更随机"的索敌来源）。
		// 12-17 改：原持续单向旋转观感"原地转圈"诡异——累计角度到摆幅折返，像人转头张望
		InstanceData.IdleTimer -= DeltaTime;
		if (InstanceData.ScanDegreesPerSecond > 0.f)
		{
			const float DeltaYaw = InstanceData.ScanDirection * InstanceData.ScanDegreesPerSecond * DeltaTime;
			InstanceData.ScanAccumulatedDegrees += DeltaYaw;
			if (FMath::Abs(InstanceData.ScanAccumulatedDegrees) >= InstanceData.ScanSwingDegrees)
			{
				InstanceData.ScanDirection *= -1.f; // 到摆幅边界折返
			}
			AI->GetPawn()->AddActorWorldRotation(FRotator(0.f, DeltaYaw, 0.f));
		}
		if (InstanceData.IdleTimer <= 0.f)
		{
			// 发呆结束：取下一个环带随机点出发
			const ACyberEnemyAIController* EnemyAIC = Cast<ACyberEnemyAIController>(AI);
			const FVector Origin = EnemyAIC ? EnemyAIC->HomeLocation : AI->GetPawn()->GetActorLocation();
			const FVector Point = RandomGlitchRingPoint(Origin, InstanceData.RoamInnerRadius, InstanceData.RoamOuterRadius);
			AI->MoveToLocation(Point, 100.f, true, true, true);
			InstanceData.LastRequestTime = World->GetTimeSeconds();
			InstanceData.bIdling = false;
		}
	}
	else if (!IsGlitchMoveActive(AI) && World->GetTimeSeconds() - InstanceData.LastRequestTime > 0.5f)
	{
		// 到点/走不通 → 随机发呆（时长/转向重新随机），坏点自愈
		InstanceData.bIdling = true;
		InstanceData.IdleTimer = FMath::FRandRange(0.f, InstanceData.IdleSecondsMax);
		InstanceData.ScanDirection = FMath::RandBool() ? 1.f : -1.f;
		InstanceData.ScanAccumulatedDegrees = 0.f;
	}
	return EStateTreeRunStatus::Running;
}

// ---------------- 乱拳近战 ----------------

FStateTreeGlitchMeleeTask::FStateTreeGlitchMeleeTask()
{
	bShouldCallTick = true;
	bShouldCopyBoundPropertiesOnTick = false;
	bShouldCopyBoundPropertiesOnExitState = false;
}

EStateTreeRunStatus FStateTreeGlitchMeleeTask::EnterState(FStateTreeExecutionContext& Context, const FStateTreeTransitionResult& Transition) const
{
	FInstanceDataType& InstanceData = Context.GetInstanceData(*this);
	ACyberEnemyAIController* EnemyAIC = Cast<ACyberEnemyAIController>(InstanceData.AIController.Get());
	AActor* Target = EnemyAIC ? EnemyAIC->CurrentTarget.Get() : nullptr;
	UWorld* World = EnemyAIC ? EnemyAIC->GetWorld() : nullptr;
	if (!EnemyAIC || !EnemyAIC->GetPawn() || !Target || !World)
	{
		return EStateTreeRunStatus::Failed;
	}

	// 原地出招：停移动、面向目标、播攻击动画（播完 AIC Tick 自动恢复跑动）
	InstanceData.AIController->StopMovement();
	InstanceData.AIController->SetFocus(Target);
	// 双招随机（12-16 新模型攻/攻2）：副招配置了才参与掷骰——故障体"行为更随机"人设；空则稳定主招
	const bool bSecondary = EnemyAIC->SecondaryActionAnim && FMath::RandBool();
	if (bSecondary)
	{
		EnemyAIC->PlaySecondaryAction();
	}
	else
	{
		EnemyAIC->PlayPrimaryAction();
	}
	EnemyAIC->LastAttackTime = World->GetTimeSeconds(); // 冷却锚点：AttackReady 条件读
	InstanceData.bStruck = false;
	InstanceData.StrikeTimer = InstanceData.StrikeDelay;
	UE_LOG(LogTemp, Display, TEXT("[故障体] %s 对 %s 出招%s（命中判定 %.0fcm / %.0fs 后）"),
		*GetNameSafe(EnemyAIC->GetPawn()), *GetNameSafe(Target), bSecondary ? TEXT("·攻2") : TEXT(""),
		InstanceData.HitRange, InstanceData.StrikeDelay);
	return EStateTreeRunStatus::Running;
}

EStateTreeRunStatus FStateTreeGlitchMeleeTask::Tick(FStateTreeExecutionContext& Context, const float DeltaTime) const
{
	FInstanceDataType& InstanceData = Context.GetInstanceData(*this);
	ACyberEnemyAIController* EnemyAIC = Cast<ACyberEnemyAIController>(InstanceData.AIController.Get());
	AActor* Target = EnemyAIC ? EnemyAIC->CurrentTarget.Get() : nullptr;
	if (!EnemyAIC || !EnemyAIC->GetPawn() || !Target)
	{
		return EStateTreeRunStatus::Failed;
	}

	// 打击点：StrikeDelay 后结算（对上动画打击点，不是出招瞬间扣血）
	if (!InstanceData.bStruck)
	{
		InstanceData.StrikeTimer -= DeltaTime;
		if (InstanceData.StrikeTimer <= 0.f)
		{
			InstanceData.bStruck = true;
			APawn* MyPawn = EnemyAIC->GetPawn();
			APawn* TargetPawn = Cast<APawn>(Target);
			ACyberEnemyAIController* TargetAIC = TargetPawn ? Cast<ACyberEnemyAIController>(TargetPawn->GetController()) : nullptr;
			if (TargetAIC)
			{
				// 敌我不分结算：目标是怪 → TryReceiveHit 真实伤害（对方扣血/受击动画/死亡全链路；
				// 打审计官则其力场期伤害转击退——TryReceiveHit 虚函数自然生效）
				const bool bLanded = TargetAIC->TryReceiveHit(MyPawn, InstanceData.HitRange, InstanceData.Damage);
				UE_LOG(LogTemp, Warning, TEXT("[故障体] %s 乱拳%s怪 %s（伤害 %d）"),
					*GetNameSafe(MyPawn), bLanded ? TEXT("命中") : TEXT("落空"), *GetNameSafe(Target), InstanceData.Damage);
			}
		else
		{
			// 目标是玩家：真实伤害（与其他怪一致，目标实现 BPI_Damageable 就真扣血）
			const float Dist = FVector::Dist2D(MyPawn->GetActorLocation(), Target->GetActorLocation());
			if (Dist <= InstanceData.HitRange)
			{
				const bool bApplied = UCyberAIFunctionLibrary::ApplyDamageToActor(Target, InstanceData.Damage, MyPawn);
				UE_LOG(LogTemp, Warning, TEXT("[故障体] %s 乱拳命中 %s（距离 %.0f ≤ %.0f）造成 %d 点伤害 → %s"),
					*GetNameSafe(MyPawn), *GetNameSafe(Target), Dist, InstanceData.HitRange, InstanceData.Damage,
					bApplied ? TEXT("已调 ApplyDamage 真实扣血") : TEXT("目标未实现伤害接口，等待玩家侧血量系统"));
			}
				else
				{
					UE_LOG(LogTemp, Display, TEXT("[故障体] %s 乱拳落空（%s 已拉开 %.0f > %.0f）"),
						*GetNameSafe(MyPawn), *GetNameSafe(Target), Dist, InstanceData.HitRange);
				}
			}
		}
	}

	// 收招：主行动动画播完即回追击（再出招要等 AttackReady 冷却条件放行）
	return EnemyAIC->IsActionPlaying() ? EStateTreeRunStatus::Running : EStateTreeRunStatus::Succeeded;
}
