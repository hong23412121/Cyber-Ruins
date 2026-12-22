#include "AI/StateTreeArbiterTasks.h"

#include "AI/CyberAIFunctionLibrary.h"
#include "AI/CyberEnemyAIController.h"
#include "AIController.h"
#include "Components/CapsuleComponent.h"
#include "Components/SkeletalMeshComponent.h"
#include "DrawDebugHelpers.h"
#include "Engine/Blueprint.h"
#include "Engine/World.h"
#include "GameFramework/Character.h"
#include "GameFramework/CharacterMovementComponent.h"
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

	/** 开火管线（守盾/追杀共用，12-13 抽取）：播开火动画 → 找枪口 → 画弹道 → 生成陈昊天子弹 BP → 距离命中判定 */
	void ArbiterFireShot(ACyberEnemyAIController* EnemyAIC, AActor* Target, int32 Damage, float FireRange, float FireHitRange)
	{
		UWorld* World = EnemyAIC->GetWorld();
		const FVector PawnLoc = EnemyAIC->GetPawn()->GetActorLocation();
		const float Dist = FVector::Dist2D(PawnLoc, Target->GetActorLocation());
		EnemyAIC->PlayPrimaryAction();
		// 出膛点：右手天平（优先右手/武器骨骼 socket，找不到退回右侧估算）；正式特效资产就绪后换 Niagara
		FVector MuzzleLoc = PawnLoc + EnemyAIC->GetPawn()->GetActorRightVector() * 120.f + FVector(0.f, 0.f, 520.f);
		if (USkeletalMeshComponent* MeshComp = EnemyAIC->GetPawn()->FindComponentByClass<USkeletalMeshComponent>())
		{
			static bool bSocketDumped = false;
			if (!bSocketDumped)
			{
				bSocketDumped = true;
				FString SocketNames;
				for (const FName& SN : MeshComp->GetAllSocketNames())
				{
					SocketNames += SN.ToString() + TEXT(", ");
				}
				UE_LOG(LogTemp, Display, TEXT("[裁决者] arbiter_move 骨架 socket 列表: %s"), *SocketNames);
			}
			for (const FName& SN : MeshComp->GetAllSocketNames())
			{
				const FString Sn = SN.ToString();
				if (Sn.Contains(TEXT("ight")) && (Sn.Contains(TEXT("and")) || Sn.Contains(TEXT("rm")) || Sn.Contains(TEXT("eapon"))))
				{
					MuzzleLoc = MeshComp->GetSocketLocation(SN);
					break;
				}
			}
		}
		const FVector TargetLoc = Target->GetActorLocation();
		DrawDebugLine(World, MuzzleLoc, TargetLoc,
			Dist <= FireHitRange ? FColor::Red : FColor::Yellow, false, 0.5f, 0, 6.f);
		// 正式弹道：spawn 陈昊天的 BP_ArbiterBullet（视觉飞行；伤害判定仍走 hitscan 距离制，
		// 若子弹 BP 自带伤害逻辑出现双扣，去掉下方 ApplyDamageToActor 或改由子弹接管）
		if (UBlueprint* BulletBP = LoadObject<UBlueprint>(nullptr, TEXT("/Game/Chen/Monsters/arbiter/BP_ArbiterBullet.BP_ArbiterBullet")))
		{
			if (UClass* BulletClass = BulletBP->GeneratedClass)
			{
				FActorSpawnParameters SpawnParams;
				SpawnParams.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
				SpawnParams.Owner = EnemyAIC->GetPawn();
				SpawnParams.Instigator = Cast<APawn>(EnemyAIC->GetPawn());
				World->SpawnActor<AActor>(BulletClass, MuzzleLoc,
					FRotationMatrix::MakeFromX(TargetLoc - MuzzleLoc).Rotator(), SpawnParams);
			}
		}
		// 距离命中判定（主角方距离击中判定的怪侧来源）：出膛瞬间超出 FireHitRange 即落空
		if (Dist <= FireHitRange)
		{
			// 怪→玩家真实伤害：目标实现 BPI_Damageable 就真扣血，否则保持日志（玩家侧血量系统就绪自动闭环）
			const bool bApplied = UCyberAIFunctionLibrary::ApplyDamageToActor(Target, Damage, EnemyAIC->GetPawn());
			UE_LOG(LogTemp, Warning, TEXT("[Attack] %s 开火命中 %s（距离 %.0f ≤ %.0f）造成 %d 点伤害 → %s"),
				*GetNameSafe(EnemyAIC->GetPawn()), *GetNameSafe(Target), Dist, FireHitRange, Damage,
				bApplied ? TEXT("已调 ApplyDamage 真实扣血") : TEXT("目标未实现伤害接口，等待玩家侧血量系统"));
		}
		else
		{
			UE_LOG(LogTemp, Display, TEXT("[Attack] %s 开火落空（%s 在 %.0fcm，超出命中距离 %.0f，仍在开火射程 %.0f 内）"),
				*GetNameSafe(EnemyAIC->GetPawn()), *GetNameSafe(Target), Dist, FireHitRange, FireRange);
		}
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

	// 离岗超距 → 走回岗位点（不朝向目标，专心回岗）——守点怪设定，12-12 用户确认保留
	if (FVector::Dist2D(PawnLoc, EnemyAIC->HomeLocation) > InstanceData.ReturnDistance)
	{
		EnemyAIC->ClearFocus(EAIFocusPriority::Gameplay);
		// 回岗转身（12-15 用户要求"别倒退回去"）：悬浮怪 bUseControllerRotationYaw=true 无焦点不转身，
		// 岗位点在身后时观感=倒滑回岗；清对目标聚焦后把岗位点设为焦点 → 面向岗位点正走回去
		EnemyAIC->SetFocalPoint(EnemyAIC->HomeLocation);
		if (!IsArbiterMoveActive(EnemyAIC))
		{
			// 悬浮怪回岗：目标 Z 压平到自身高度 + 直线移动（地面 NavMesh 路径点会把悬空怪卡在垂直差上）
			const APawn* ArbiterPawn = EnemyAIC->GetPawn();
			const ACharacter* ArbChar = Cast<ACharacter>(ArbiterPawn);
			if (ArbChar && ArbChar->GetCharacterMovement() && ArbChar->GetCharacterMovement()->MovementMode == MOVE_Flying && ArbiterPawn)
			{
				FVector HoverHome = EnemyAIC->HomeLocation;
				// 压平基准用【脚底】而非胶囊中心（PathFollowing 用 GetFeetLocation 算方向，中心 Z 会造成持续上升正反馈）
				const float CapsuleHalf = ArbChar->GetCapsuleComponent()
					? static_cast<float>(ArbChar->GetCapsuleComponent()->GetScaledCapsuleHalfHeight()) : 0.f;
				HoverHome.Z = ArbiterPawn->GetActorLocation().Z - CapsuleHalf;
				EnemyAIC->MoveToLocation(HoverHome, 100.f, true, false, false);
			}
			else
			{
				EnemyAIC->MoveToLocation(EnemyAIC->HomeLocation, 100.f, true, true, true);
			}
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
			ArbiterFireShot(EnemyAIC, Target, InstanceData.FireDamage, InstanceData.FireRange, InstanceData.FireHitRange);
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

// ---------------- 追杀开火 ----------------

FStateTreeArbiterFireTask::FStateTreeArbiterFireTask()
{
	bShouldCallTick = true;
	bShouldCopyBoundPropertiesOnTick = false;
	bShouldCopyBoundPropertiesOnExitState = false;
}

EStateTreeRunStatus FStateTreeArbiterFireTask::EnterState(FStateTreeExecutionContext& Context, const FStateTreeTransitionResult& Transition) const
{
	FInstanceDataType& InstanceData = Context.GetInstanceData(*this);
	ACyberEnemyAIController* EnemyAIC = Cast<ACyberEnemyAIController>(InstanceData.AIController.Get());
	AActor* Target = EnemyAIC ? EnemyAIC->CurrentTarget.Get() : nullptr;
	UWorld* World = EnemyAIC ? EnemyAIC->GetWorld() : nullptr;
	if (!EnemyAIC || !EnemyAIC->GetPawn() || !Target || !World)
	{
		return EStateTreeRunStatus::Failed;
	}

	// 停移动、面向目标、单发开火（守盾同款管线）；冷却锚点写 LastAttackTime（AttackReady 条件读）
	InstanceData.AIController->StopMovement();
	InstanceData.AIController->SetFocus(Target);
	ArbiterFireShot(EnemyAIC, Target, InstanceData.FireDamage, InstanceData.FireRange, InstanceData.FireHitRange);
	EnemyAIC->LastAttackTime = World->GetTimeSeconds();
	return EStateTreeRunStatus::Running;
}

EStateTreeRunStatus FStateTreeArbiterFireTask::Tick(FStateTreeExecutionContext& Context, const float DeltaTime) const
{
	FInstanceDataType& InstanceData = Context.GetInstanceData(*this);
	const ACyberEnemyAIController* EnemyAIC = Cast<ACyberEnemyAIController>(InstanceData.AIController.Get());

	// 收招：开火动画播完回追杀（再开火要等 AttackReady 1s 冷却放行）
	if (EnemyAIC && !EnemyAIC->IsActionPlaying())
	{
		return EStateTreeRunStatus::Succeeded;
	}
	return EStateTreeRunStatus::Running;
}
