#include "AI/StateTreeArbiterTasks.h"

#include "AI/CyberAIFunctionLibrary.h"
#include "AI/CyberEnemyAIController.h"
#include "AIController.h"
#include "Engine/World.h"
#include "GameFramework/Pawn.h"
#include "Navigation/PathFollowingComponent.h"
#include "StateTreeExecutionContext.h"

namespace
{
	bool IsArbiterMoveActive(AAIController* AI)
	{
		return AI && AI->GetPathFollowingComponent()
			&& AI->GetPathFollowingComponent()->GetStatus() == EPathFollowingStatus::Moving;
	}
}

FStateTreeArbiterGuardTask::FStateTreeArbiterGuardTask()
{
	bShouldCallTick = true;
	bShouldCopyBoundPropertiesOnTick = false;
	bShouldCopyBoundPropertiesOnExitState = false;
}

EStateTreeRunStatus FStateTreeArbiterGuardTask::EnterState(FStateTreeExecutionContext& Context, const FStateTreeTransitionResult& Transition) const
{
	FInstanceDataType& InstanceData = Context.GetInstanceData(*this);
	ACyberEnemyAIController* EnemyAIC = Cast<ACyberEnemyAIController>(InstanceData.AIController.Get());
	if (!EnemyAIC)
	{
		return EStateTreeRunStatus::Failed;
	}

	InstanceData.LastFireLogTime = -1.f;
	InstanceData.VisibleAccum = 0.f;

	// 调试循环：回岗即视为换了一面新盾（真循环里破盾→击杀/丢失后回岗同理）
	if (EnemyAIC->bDebugAutoBreakShield)
	{
		EnemyAIC->bShieldBroken = false;
	}

	UE_LOG(LogTemp, Display, TEXT("[裁决者] %s 进入守盾警戒（岗位点 %s）"),
		*GetNameSafe(EnemyAIC->GetPawn()), *EnemyAIC->HomeLocation.ToCompactString());
	return EStateTreeRunStatus::Running;
}

EStateTreeRunStatus FStateTreeArbiterGuardTask::Tick(FStateTreeExecutionContext& Context, const float DeltaTime) const
{
	FInstanceDataType& InstanceData = Context.GetInstanceData(*this);
	ACyberEnemyAIController* EnemyAIC = Cast<ACyberEnemyAIController>(InstanceData.AIController.Get());
	UWorld* World = EnemyAIC ? EnemyAIC->GetWorld() : nullptr;
	AActor* Target = EnemyAIC ? EnemyAIC->CurrentTarget.Get() : nullptr;
	if (!EnemyAIC || !EnemyAIC->GetPawn() || !World)
	{
		return EStateTreeRunStatus::Failed;
	}

	const FVector PawnLoc = EnemyAIC->GetPawn()->GetActorLocation();

	// 离岗超距 → 走回岗位点（不朝向目标，专心回岗）
	if (FVector::Dist2D(PawnLoc, EnemyAIC->HomeLocation) > InstanceData.ReturnDistance)
	{
		EnemyAIC->ClearFocus(EAIFocusPriority::Gameplay);
		if (!IsArbiterMoveActive(EnemyAIC))
		{
			EnemyAIC->MoveToLocation(EnemyAIC->HomeLocation, 100.f, true, true, true);
		}
		InstanceData.VisibleAccum = 0.f;
		return EStateTreeRunStatus::Running;
	}

	// 在岗位上：目标可见就面朝
	const bool bVisible = EnemyAIC->bCanSeeTarget && Target != nullptr;
	if (bVisible)
	{
		EnemyAIC->SetFocus(Target);
		const float Dist = FVector::Dist2D(PawnLoc, Target->GetActorLocation());

		// 射程内开火（大伤害由 Gameplay 层挂钩，测试期节流打日志 + 灰盒开火动画）
		if (Dist <= InstanceData.FireRange && World->GetTimeSeconds() - InstanceData.LastFireLogTime > 1.f)
		{
			InstanceData.LastFireLogTime = World->GetTimeSeconds();
			EnemyAIC->PlayPrimaryAction();
			// 距离命中判定（主角方距离击中判定的怪侧来源）：出膛瞬间超出 FireHitRange 即落空
			if (Dist <= InstanceData.FireHitRange)
			{
				// 怪→玩家真实伤害：目标实现 BPI_Damageable 就真扣血，否则保持日志（玩家侧血量系统就绪自动闭环）
				const bool bApplied = UCyberAIFunctionLibrary::ApplyDamageToActor(Target, InstanceData.FireDamage, EnemyAIC->GetPawn());
				UE_LOG(LogTemp, Warning, TEXT("[Attack] %s 开火命中 %s（距离 %.0f ≤ %.0f，盾未破不追击）造成 %d 点伤害 → %s"),
					*GetNameSafe(EnemyAIC->GetPawn()), *GetNameSafe(Target), Dist, InstanceData.FireHitRange, InstanceData.FireDamage,
					bApplied ? TEXT("已调 ApplyDamage 真实扣血") : TEXT("目标未实现伤害接口，等待玩家侧血量系统"));
			}
			else
			{
				UE_LOG(LogTemp, Display, TEXT("[Attack] %s 开火落空（%s 在 %.0fcm，超出命中距离 %.0f，仍在开火射程 %.0f 内）"),
					*GetNameSafe(EnemyAIC->GetPawn()), *GetNameSafe(Target), Dist, InstanceData.FireHitRange, InstanceData.FireRange);
			}
		}

		// 调试自动破盾：目标持续在射程内可见 → 视为火力压制破盾
		if (EnemyAIC->bDebugAutoBreakShield && !EnemyAIC->bShieldBroken && Dist <= InstanceData.FireRange)
		{
			InstanceData.VisibleAccum += DeltaTime;
			if (InstanceData.VisibleAccum >= InstanceData.DebugBreakSeconds)
			{
				EnemyAIC->bShieldBroken = true;
				EnemyAIC->PlayHitReact();
				UE_LOG(LogTemp, Warning, TEXT("[裁决者] %s 护盾被持续火力击破！转入追杀"),
					*GetNameSafe(EnemyAIC->GetPawn()));
			}
		}
	}
	else
	{
		EnemyAIC->ClearFocus(EAIFocusPriority::Gameplay);
		InstanceData.VisibleAccum = 0.f;
	}
	return EStateTreeRunStatus::Running;
}
