#include "AI/StateTreeAuditorTasks.h"

#include "AI/CyberAuditorAIController.h"
#include "Engine/World.h"
#include "GameFramework/Pawn.h"
#include "StateTreeExecutionContext.h"

FStateTreeAuditorAttackTask::FStateTreeAuditorAttackTask()
{
	bShouldCallTick = true;
	bShouldCopyBoundPropertiesOnTick = false;
	bShouldCopyBoundPropertiesOnExitState = false;
}

EStateTreeRunStatus FStateTreeAuditorAttackTask::EnterState(FStateTreeExecutionContext& Context, const FStateTreeTransitionResult& Transition) const
{
	FInstanceDataType& InstanceData = Context.GetInstanceData(*this);
	ACyberAuditorAIController* AuditorAIC = Cast<ACyberAuditorAIController>(InstanceData.AIController.Get());
	AActor* Target = AuditorAIC ? AuditorAIC->CurrentTarget.Get() : nullptr;
	if (!AuditorAIC || !Target || !AuditorAIC->GetPawn())
	{
		return EStateTreeRunStatus::Failed;
	}

	UWorld* World = AuditorAIC->GetWorld();
	const float Now = World ? World->GetTimeSeconds() : 0.f;
	const float Dist = FVector::Dist2D(AuditorAIC->GetPawn()->GetActorLocation(), Target->GetActorLocation());

	// 选型（方案 §九：距离 + 冷却决定攻击时机）：优先级 勾取臂 > AOE > 反手 > 拳击，
	// 取第一个"允许 + 够近 + 冷却就绪"的类型；勾取臂只在力场期（狂暴期专注击杀不偷东西）
	struct FCandidate
	{
		EAuditorAttackType Type;
		float Range;
		float Cooldown;
		float LastTime;
		bool bAllowed;
	};
	const FCandidate Candidates[] = {
		{ EAuditorAttackType::Grab,     InstanceData.GrabRange,     InstanceData.GrabCooldown,     AuditorAIC->LastGrabTime,     InstanceData.bAllowGrab && AuditorAIC->bForceFieldActive },
		{ EAuditorAttackType::AOE,      InstanceData.AoeRange,      InstanceData.AoeCooldown,      AuditorAIC->LastAoeTime,      InstanceData.bAllowAoe },
		{ EAuditorAttackType::Backhand, InstanceData.BackhandRange, InstanceData.BackhandCooldown, AuditorAIC->LastBackhandTime, true },
		{ EAuditorAttackType::Punch,    InstanceData.PunchRange,    InstanceData.PunchCooldown,    AuditorAIC->LastPunchTime,    true },
	};

	for (const FCandidate& Candidate : Candidates)
	{
		if (!Candidate.bAllowed || Dist > Candidate.Range || Now - Candidate.LastTime < Candidate.Cooldown)
		{
			continue;
		}

		if (AuditorAIC->PlayAttackMontage(Candidate.Type))
		{
			// 12-13 修：出招先站定面向目标（站定施法才是 boss 站桩观感，与近战/开火任务一致）。
			// 选型成功才停——门槛带内全类型未就绪时本任务 Failed 兜回追击，若先停再选，
			// 门槛(900)带内每帧 StopMovement 会掐断追击移动 = 贴身途中反复急停
			InstanceData.AIController->StopMovement();
			InstanceData.AIController->SetFocus(Target);
			UE_LOG(LogTemp, Display, TEXT("[审计官] %s 出招（类型 %d：0拳击 1反手 2AOE 3勾取臂，距离 %.0fcm）"),
				*GetNameSafe(AuditorAIC->GetPawn()), static_cast<int32>(Candidate.Type), Dist);
			return EStateTreeRunStatus::Running;
		}
	}

	// 全类型未就绪：Failed 兜回追击（贴身等下一拍）。
	// 12-13 修：失败也写通用冷却锚点——否则 AttackReady 恒就绪，追击↔攻击每帧乒乓
	//（日志实锤：连续 40 帧每帧一条"进入追杀"），每帧重发寻路还会把 AntiStuck 喂成假卡死 → 解卡自循环脑死亡
	AuditorAIC->LastAttackTime = Now;
	return EStateTreeRunStatus::Failed;
}

EStateTreeRunStatus FStateTreeAuditorAttackTask::Tick(FStateTreeExecutionContext& Context, const float DeltaTime) const
{
	FInstanceDataType& InstanceData = Context.GetInstanceData(*this);
	const ACyberAuditorAIController* AuditorAIC = Cast<ACyberAuditorAIController>(InstanceData.AIController.Get());

	// 收招：蒙太奇播完（AIC 一次性动作倒计时归零）→ Succeeded 回追击
	if (AuditorAIC && !AuditorAIC->IsActionPlaying())
	{
		return EStateTreeRunStatus::Succeeded;
	}
	return EStateTreeRunStatus::Running;
}
