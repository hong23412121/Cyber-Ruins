#include "AI/CyberAuditorAIController.h"

#include "AI/CyberAIFunctionLibrary.h"
#include "AIController.h"
#include "Animation/AnimMontage.h"
#include "Components/CapsuleComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/EngineTypes.h"
#include "Engine/StaticMesh.h"
#include "Engine/World.h"
#include "GameFramework/Character.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "GameFramework/Pawn.h"
#include "Materials/MaterialInterface.h"
#include "TimerManager.h"

ACyberAuditorAIController::ACyberAuditorAIController() = default;

void ACyberAuditorAIController::OnPossess(APawn* InPawn)
{
	Super::OnPossess(InPawn);

	// 灰盒相位计时：Possess 起 AutoPhaseDelay 秒力场碎（对局系统就绪后关 bAutoPhaseTimer 改外部调）
	if (bAutoPhaseTimer)
	{
		GetWorldTimerManager().SetTimer(PhaseTimer, this, &ACyberAuditorAIController::EnterExecutePhase, AutoPhaseDelay, false);
	}
}

bool ACyberAuditorAIController::TryReceiveHit(AActor* Attacker, float HitRange, int32 Damage)
{
	// 力场期（设定：琥珀力场护体打不死）：伤害不走扣血，转累计击退值，满值回舱
	if (bForceFieldActive && !bDead)
	{
		if (!Attacker || !GetPawn() || Damage <= 0)
		{
			return false;
		}

		const float Dist = FVector::Dist2D(GetPawn()->GetActorLocation(), Attacker->GetActorLocation());
		if (Dist > HitRange)
		{
			UE_LOG(LogTemp, Display, TEXT("[Hurt] %s 未被 %s 击中（距离 %.0f > %.0f）"),
				*GetNameSafe(GetPawn()), *GetNameSafe(Attacker), Dist, HitRange);
			return false;
		}

		KnockbackAccum += Damage;
		UE_LOG(LogTemp, Warning, TEXT("[审计官] %s 力场吸收 %s 的攻击（距离 %.0f ≤ %.0f）：伤害 %d 转击退值，累计 %.0f / %.0f"),
			*GetNameSafe(GetPawn()), *GetNameSafe(Attacker), Dist, HitRange, Damage, KnockbackAccum, KnockbackThreshold);

		if (KnockbackAccum >= KnockbackThreshold)
		{
			EnterPodReturn(false);
		}
		return true;
	}

	// 狂暴期：走普通扣血（Health 资产烘焙 350 = 玩家 18 发）
	return Super::TryReceiveHit(Attacker, HitRange, Damage);
}

void ACyberAuditorAIController::HandleAttackHit(float HitRange, int32 Damage, bool bIsAOE, float AoeRadius, bool bIsGrab)
{
	if (bIsGrab)
	{
		// 勾取臂：命中即偷最贵遗物（C++ 反射直连 BP_InventoryComponent.RemoveItem，物资侧就绪前不依赖 BP 手工绑定）
		AActor* Target = CurrentTarget.Get();
		if (!Target || !GetPawn())
		{
			UE_LOG(LogTemp, Display, TEXT("[Attack] %s 勾取臂无目标，落空"), *GetNameSafe(GetPawn()));
			return;
		}

		const float Dist = FVector::Dist2D(GetPawn()->GetActorLocation(), Target->GetActorLocation());
		if (Dist <= HitRange)
		{
			UE_LOG(LogTemp, Warning, TEXT("[Attack] %s 勾取臂命中 %s（距离 %.0f ≤ %.0f）→ 偷取最贵遗物"),
				*GetNameSafe(GetPawn()), *GetNameSafe(Target), Dist, HitRange);
			const FName StolenRelic = UCyberAIFunctionLibrary::StealMostValuableItem(Cast<APawn>(Target));
			if (!StolenRelic.IsNone())
			{
				StoreStolenRelic(StolenRelic);
			}
			// BP 侧扩展钩子保留：物资系统就绪后可在此事件里做 UI 提示等表现
			OnGrabSteal(Cast<APawn>(Target));
		}
		else
		{
			UE_LOG(LogTemp, Display, TEXT("[Attack] %s 勾取臂落空（%s 在 %.0fcm，超出 %.0f）"),
				*GetNameSafe(GetPawn()), *GetNameSafe(Target), Dist, HitRange);
		}
		return;
	}

	// AOE 生效帧结算完毕 → 红圈熄灭（圈只在前摇期间示警）
	Super::HandleAttackHit(HitRange, Damage, bIsAOE, AoeRadius, bIsGrab);
	if (bIsAOE)
	{
		HideAoeTelegraph();
	}
}

void ACyberAuditorAIController::HandlePawnDamaged(AActor* DamagedActor, float Damage, const UDamageType* DamageType, AController* InstigatedBy, AActor* DamageCauser)
{
	// 力场期（设定：琥珀力场护体打不死）：引擎伤害同样转累计击退值，满值回舱——与 TryReceiveHit 同规则
	if (bForceFieldActive && !bDead)
	{
		if (Damage <= 0.f)
		{
			return;
		}

		KnockbackAccum += Damage;
		UE_LOG(LogTemp, Warning, TEXT("[审计官] %s 力场吸收 %s 的攻击：伤害 %.0f 转击退值，累计 %.0f / %.0f"),
			*GetNameSafe(GetPawn()), *GetNameSafe(DamageCauser), Damage, KnockbackAccum, KnockbackThreshold);

		if (KnockbackAccum >= KnockbackThreshold)
		{
			EnterPodReturn(false);
		}
		return;
	}

	// 狂暴期：走普通扣血（Health 资产烘焙 350 = 玩家 18 发）
	Super::HandlePawnDamaged(DamagedActor, Damage, DamageType, InstigatedBy, DamageCauser);
}

void ACyberAuditorAIController::EnterExecutePhase()
{
	if (bDead || Phase == ECyberAuditorPhase::Execute)
	{
		return;
	}

	const bool bWasInPod = (Phase == ECyberAuditorPhase::PodReturn);
	bForceFieldActive = false;
	Phase = ECyberAuditorPhase::Execute;
	KnockbackAccum = 0.f;
	GetWorldTimerManager().ClearTimer(PhaseTimer);

	// 回舱途中力场碎：立刻出舱开追
	if (bWasInPod)
	{
		GetWorldTimerManager().ClearTimer(PodTimer);
		UnfreezeLogic();
	}

	// 力场碎表现 + 狂暴移速
	PlayHitReact();
	if (ACharacter* AuditorChar = Cast<ACharacter>(GetPawn()))
	{
		if (AuditorChar->GetCharacterMovement())
		{
			AuditorChar->GetCharacterMovement()->MaxWalkSpeed *= FMath::Max(BerserkSpeedMultiplier, 0.1f);
		}
	}

	UE_LOG(LogTemp, Warning, TEXT("[审计官] %s 240s 力场碎！进入可击杀狂暴追击（移速 ×%.1f）"),
		*GetNameSafe(GetPawn()), BerserkSpeedMultiplier);
}

void ACyberAuditorAIController::AcceptBribe()
{
	if (bDead)
	{
		return;
	}

	if (Phase == ECyberAuditorPhase::Execute)
	{
		UE_LOG(LogTemp, Display, TEXT("[审计官] %s 狂暴期不吃贿赂！"), *GetNameSafe(GetPawn()));
		return;
	}

	if (Phase == ECyberAuditorPhase::PodReturn)
	{
		return; // 已在舱里
	}

	EnterPodReturn(true);
}

void ACyberAuditorAIController::StoreStolenRelic(FName RelicId)
{
	if (RelicId.IsNone())
	{
		return;
	}

	StolenRelics.AddUnique(RelicId);
	UE_LOG(LogTemp, Warning, TEXT("[审计官] %s 勾取臂得手：暂存遗物 %s（死亡时掉落返还）"),
		*GetNameSafe(GetPawn()), *RelicId.ToString());
}

bool ACyberAuditorAIController::PlayAttackMontage(EAuditorAttackType Type)
{
	UAnimMontage* Montage = nullptr;
	switch (Type)
	{
	case EAuditorAttackType::Punch:    Montage = PunchMontage;    break;
	case EAuditorAttackType::Backhand: Montage = BackhandMontage; break;
	case EAuditorAttackType::AOE:      Montage = AoeMontage;      break;
	case EAuditorAttackType::Grab:     Montage = GrabMontage;     break;
	}

	if (!Montage)
	{
		UE_LOG(LogTemp, Warning, TEXT("[审计官] %s 攻击蒙太奇未配置（类型 %d），出招取消"),
			*GetNameSafe(GetPawn()), static_cast<int32>(Type));
		return false;
	}

	// 单节点蒙太奇通路：SetAnimationAsset 对蒙太奇走引擎原生 Montage_Play 分支
	// 12-13 定稿：四招统一 1.4x 压前摇；12-22 用户定稿：拳/反手提速 2.5x——生效帧放回视觉接触帧后
	// 伤害与画面同步（拳 0.32s / 反手 0.57s 真实前摇；原 1.4x 时伤害比动画接触早 0.36s 实锤脱节）；
	// AOE/勾取保持 1.4x（AOE 红圈 1.2s 预警反应窗不能被提速吃掉）
	const float MontagePlayRate = (Type == EAuditorAttackType::Punch || Type == EAuditorAttackType::Backhand) ? 2.5f : 1.4f;
	PlayOneShot(Montage, MontagePlayRate);
	if (!IsActionPlaying())
	{
		return false; // 上一发没播完（受击表现占着一次性动作槽）
	}

	// AOE 红圈预警：出招亮圈（生效帧 HandleAttackHit 熄灭）——参考光遇冥龙的落点提示
	if (Type == EAuditorAttackType::AOE)
	{
		ShowAoeTelegraph();
	}

	UWorld* World = GetWorld();
	const float Now = World ? World->GetTimeSeconds() : 0.f;
	LastAttackTime = Now; // 追击→攻击的通用冷却锚点（AttackReady 条件读）
	switch (Type)
	{
	case EAuditorAttackType::Punch:    LastPunchTime = Now;    break;
	case EAuditorAttackType::Backhand: LastBackhandTime = Now; break;
	case EAuditorAttackType::AOE:      LastAoeTime = Now;      break;
	case EAuditorAttackType::Grab:     LastGrabTime = Now;     break;
	}
	return true;
}

void ACyberAuditorAIController::EnterPodReturn(bool bByBribery)
{
	if (bDead)
	{
		return;
	}

	Phase = ECyberAuditorPhase::PodReturn;
	KnockbackAccum = 0.f;
	ClearFocus(EAIFocusPriority::Gameplay);
	StopMovement();
	HideAoeTelegraph(); // 出招途中被满值击退/贿赂打断：圈立即熄灭

	// 回舱 = 相位瞬移回出生点（设定"无距离感"），行为暂停 PodReturnSeconds 秒
	if (APawn* MyPawn = GetPawn())
	{
		MyPawn->SetActorLocation(HomeLocation, false, nullptr, ETeleportType::TeleportPhysics);
	}
	FreezeLogic();

	GetWorldTimerManager().ClearTimer(PodTimer); // 防重入
	GetWorldTimerManager().SetTimer(PodTimer, this, &ACyberAuditorAIController::ExitPodReturn, FMath::Max(PodReturnSeconds, 1.f), false);

	UE_LOG(LogTemp, Warning, TEXT("[审计官] %s %s，回舱重整（%.0fs 后再来）"),
		*GetNameSafe(GetPawn()), bByBribery ? TEXT("收下贿赂放你一马") : TEXT("击退值满"), PodReturnSeconds);
}

void ACyberAuditorAIController::ExitPodReturn()
{
	Phase = bForceFieldActive ? ECyberAuditorPhase::Harass : ECyberAuditorPhase::Execute;
	UnfreezeLogic();
	UE_LOG(LogTemp, Warning, TEXT("[审计官] %s 回舱期满，%s再来"),
		*GetNameSafe(GetPawn()), bForceFieldActive ? TEXT("力场完好") : TEXT("力场已碎（狂暴）"));
}

void ACyberAuditorAIController::Die()
{
	Super::Die();
	HideAoeTelegraph(); // 死亡瞬间圈熄灭（组件随 Pawn 销毁，这里只管可见性）

	// 掉落与撤离钩子：T4 审计核心 + 追缴的暂存遗物；撤离系统绑定 OnAuditorKilled 开 E8 清算之门
	UE_LOG(LogTemp, Warning, TEXT("[审计官] %s 死亡：掉落 T4 审计核心 + 追缴遗物 ×%d，通知撤离系统开启 E8 清算之门"),
		*GetNameSafe(GetPawn()), StolenRelics.Num());
	for (const FName& RelicId : StolenRelics)
	{
		UE_LOG(LogTemp, Warning, TEXT("[审计官] 追缴掉落：%s"), *RelicId.ToString());
	}
	OnAuditorKilled.Broadcast(this);
}

void ACyberAuditorAIController::ShowAoeTelegraph()
{
	APawn* MyPawn = GetPawn();
	if (!MyPawn || !AoeTelegraphMesh)
	{
		return;
	}

	// 懒建圆盘：压扁圆柱当地垫，无碰撞不投影，世界对齐（不随怪转向/缩放）
	if (!AoeTelegraphComp)
	{
		AoeTelegraphComp = NewObject<UStaticMeshComponent>(MyPawn, TEXT("AoeTelegraphDisc"));
		AoeTelegraphComp->SetStaticMesh(AoeTelegraphMesh);
		AoeTelegraphComp->SetCollisionEnabled(ECollisionEnabled::NoCollision);
		AoeTelegraphComp->SetCastShadow(false);
		AoeTelegraphComp->SetAbsolute(true, true, true);
		if (AoeTelegraphMaterial)
		{
			AoeTelegraphComp->SetMaterial(0, AoeTelegraphMaterial);
		}
		AoeTelegraphComp->RegisterComponent();
	}

	// 贴地：脚底 +3cm 防 z-fighting；引擎圆柱基准半径 50cm → XY 缩放 = 半径/50，Z 压到 4cm
	float CapsuleHalf = 200.f;
	if (const UCapsuleComponent* Capsule = MyPawn->FindComponentByClass<UCapsuleComponent>())
	{
		CapsuleHalf = Capsule->GetScaledCapsuleHalfHeight();
	}
	const FVector PawnLoc = MyPawn->GetActorLocation();
	AoeTelegraphComp->SetWorldLocation(FVector(PawnLoc.X, PawnLoc.Y, PawnLoc.Z - CapsuleHalf + 3.f));
	const float DiscScale = FMath::Max(AoeTelegraphRadius, 50.f) / 50.f;
	AoeTelegraphComp->SetWorldScale3D(FVector(DiscScale, DiscScale, 0.04f));
	AoeTelegraphComp->SetVisibility(true);
}

void ACyberAuditorAIController::HideAoeTelegraph()
{
	if (AoeTelegraphComp)
	{
		AoeTelegraphComp->SetVisibility(false);
	}
}
