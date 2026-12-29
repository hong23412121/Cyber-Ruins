#include "AI/SwarmHive.h"

#include "AI/CyberAIFunctionLibrary.h"
#include "AI/SwarmDrone.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "Engine/World.h"
#include "GameFramework/Character.h"
#include "Kismet/GameplayStatics.h"

ASwarmHive::ASwarmHive()
{
	PrimaryActorTick.bCanEverTick = true;
}

void ASwarmHive::BeginPlay()
{
	Super::BeginPlay();

	Anchor = GetActorLocation();
	// 30Hz 足够（蜂群是氛围+威胁，不是精确博弈），省一半移动开销
	SetActorTickInterval(1.f / 30.f);
	SpawnDrones();
}

void ASwarmHive::SpawnDrones()
{
	UWorld* World = GetWorld();
	if (!World || !DroneClass)
	{
		UE_LOG(LogTemp, Warning, TEXT("[蜂群] %s 无法铺无人机（%s）"), *GetNameSafe(this),
			!World ? TEXT("无 World") : TEXT("DroneClass 未指定"));
		return;
	}

	FActorSpawnParameters Params;
	Params.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;

	for (int32 i = 0; i < DroneCount; ++i)
	{
		const FVector Offset = FVector(
			FMath::FRandRange(-1.f, 1.f),
			FMath::FRandRange(-1.f, 1.f),
			FMath::FRandRange(0.f, 1.f)).GetClampedToMaxSize(1.f) * 250.f;

		ASwarmDrone* Drone = World->SpawnActor<ASwarmDrone>(
			DroneClass, Anchor + Offset + FVector(0.f, 0.f, HoverZ), FRotator::ZeroRotator, Params);
		if (Drone)
		{
			Drones.Add(Drone);
		}
	}
	UE_LOG(LogTemp, Display, TEXT("[蜂群] %s 铺开 %d/%d 只无人机（锚点 %s，封锁半径 %.0fcm）"),
		*GetNameSafe(this), Drones.Num(), DroneCount, *Anchor.ToCompactString(), GuardRadius);
}

void ASwarmHive::Alert(float AlertSeconds)
{
	// 物资箱联动模式下蜂群只听开箱，不接受哨兵呼叫/噪音等外部强制激活
	if (bLootTriggeredOnly && IsValid(LinkedLoot))
	{
		return;
	}
	if (UWorld* World = GetWorld())
	{
		AlertedUntil = World->TimeSeconds + AlertSeconds;
	}
}

void ASwarmHive::ClearByEMP()
{
	for (ASwarmDrone* Drone : Drones)
	{
		if (Drone)
		{
			OnCleared.Broadcast(Drone->GetActorLocation());
			Drone->Destroy();
		}
	}
	Drones.Empty();
}

void ASwarmHive::Tick(float DeltaSeconds)
{
	Super::Tick(DeltaSeconds);

	UWorld* World = GetWorld();
	if (!World)
	{
		return;
	}

	ACharacter* Player = UGameplayStatics::GetPlayerCharacter(this, 0);
	bool bEngage = false;

	if (bLootTriggeredOnly && IsValid(LinkedLoot))
	{
		// 新规则：有且仅有「玩家在绑定物资箱旁持续按 E 开箱」才会吸引蜂群并攻击；
		// 玩家松手、完成搜索或跑远离开箱子 → 立刻失去目标回巢，普通路过不触发。
		if (IsValid(Player))
		{
			AActor* Searcher = nullptr;
			const bool bSearching = UCyberAIFunctionLibrary::IsLootBeingSearched(LinkedLoot, Searcher)
				&& IsValid(Searcher) && Searcher == Player;
			const float DistToLoot = FVector::Dist2D(Player->GetActorLocation(), LinkedLoot->GetActorLocation());
			bEngage = bSearching && DistToLoot <= FMath::Min(LootTriggerRadius, LoseTargetRadius);
		}
	}
	else
	{
		// 非联动蜂群（保留旧封锁圈逻辑供其它关卡使用）
		const bool bCrouched = Player && Player->GetCharacterMovement() && Player->GetCharacterMovement()->IsCrouching();
		const bool bInZone = Player && FVector::Dist2D(Player->GetActorLocation(), Anchor) <= GuardRadius;
		const bool bAlerted = World->TimeSeconds < AlertedUntil;

		bool bAnchorLOS = false;
		if (Player)
		{
			FHitResult LosHit;
			FCollisionQueryParams LosParams;
			LosParams.AddIgnoredActor(Player);
			LosParams.TraceTag = TEXT("SwarmAnchorLOS");
			bAnchorLOS = !World->LineTraceSingleByChannel(
				LosHit, Anchor + FVector(0.f, 0.f, HoverZ), Player->GetActorLocation(), ECC_Visibility, LosParams);
		}
		bEngage = bAlerted || (bInZone && !bCrouched && bAnchorLOS);
	}

	const ESwarmState NewState = bEngage ? ESwarmState::Engage : ESwarmState::Idle;
	if (NewState != CurrentState)
	{
		UE_LOG(LogTemp, Display, TEXT("[蜂群] %s %s"), *GetNameSafe(this),
			NewState == ESwarmState::Engage ? TEXT("转入 Engage：玩家正在开绑定物资箱") : TEXT("转回 Idle：停止开箱/远离物资箱"));
		CurrentState = NewState;
	}

	const FVector Target = (bEngage && Player)
		? Player->GetActorLocation() + FVector(0.f, 0.f, 160.f) // 悬在头顶一圈
		: Anchor + FVector(0.f, 0.f, HoverZ);

	SteerAll(DeltaSeconds, Target, bEngage ? EngageSpeed : IdleSpeed);

	// 无人机撞击伤害：Engage 时机身贴到玩家胶囊 → 真实扣血。
	// 12-13 数值削峰定稿（用户：攻击要有但别超标）：单发 5→2 + 每机冷却 1→3s——
	// 最坏 16 只全贴 ~10.7/秒、典型 ~5/秒，持续被蜇但跑得掉（原 5×16×1s = 80/秒融化）。
	// 判定半径 450 覆盖转圈轨道（原 300 稳定轨道够不着 = "进场打几下然后只转圈不打"）；
	// 击退方向用撞击的那只（原用锚点——被哪只撞就从哪只弹开）
	if (bEngage && Player)
	{
		for (ASwarmDrone* Drone : Drones)
		{
			if (!Drone)
			{
				continue;
			}
			const float Dist = FVector::Dist(Drone->GetActorLocation(), Player->GetActorLocation());
			if (Dist <= DroneHitRadius && World->TimeSeconds - Drone->LastHitTime >= DroneHitCooldown)
			{
				Drone->LastHitTime = World->TimeSeconds;
				const bool bApplied = UCyberAIFunctionLibrary::ApplyDamageToActor(Player, DroneHitDamage, Drone);
				UE_LOG(LogTemp, Warning, TEXT("[蜂群] %s 无人机撞击 %s（距离 %.0f ≤ %.0f）造成 %.0f 点伤害 → %s"),
					*GetNameSafe(this), *GetNameSafe(Player), Dist, DroneHitRadius, DroneHitDamage,
					bApplied ? TEXT("已调 ApplyDamage 真实扣血") : TEXT("目标未实现伤害接口，等待玩家侧血量系统"));
			}
		}
	}
}

void ASwarmHive::SteerAll(float DeltaTime, const FVector& Target, float Speed)
{
	UWorld* World = GetWorld();
	if (!World)
	{
		return;
	}

	for (ASwarmDrone* Drone : Drones)
	{
		if (!Drone)
		{
			continue;
		}

		// ---- Boids 三规则（群内两两比较，n≤32 时 O(n²) 完全够用）----
		FVector Sep = FVector::ZeroVector, Align = FVector::ZeroVector, Center = FVector::ZeroVector;
		int32 Neighbors = 0;

		for (ASwarmDrone* Other : Drones)
		{
			if (!Other || Other == Drone)
			{
				continue;
			}
			const FVector Diff = Drone->GetActorLocation() - Other->GetActorLocation();
			const float Dist = Diff.Size();
			if (Dist < SeparationRadius && Dist > 1.f)
			{
				Sep += Diff / Dist * (SeparationRadius - Dist) / SeparationRadius; // 越近推得越狠
				Align += Other->Vel;
				Center += Other->GetActorLocation();
				++Neighbors;
			}
		}

		FVector Steer = (Target - Drone->GetActorLocation()).GetSafeNormal();
		if (Neighbors > 0)
		{
			Steer += Sep.GetSafeNormal() * 1.6f;                                                // 分离权重最高
			Steer += (Align / Neighbors - Drone->Vel).GetSafeNormal() * 0.4f;                  // 对齐
			Steer += (Center / Neighbors - Drone->GetActorLocation()).GetSafeNormal() * 0.5f;  // 聚合
		}

		// ---- 避墙射线：沿"想去方向"探测（贴墙后速度被抹平时仍能探到前方障碍）----
		// 低障碍（箱子级）= 向上翻越（无人机会飞，别趴在箱子面上）；高墙 = 顺墙侧绕
		FVector DesiredDir = (Target - Drone->GetActorLocation()).GetSafeNormal();
		if (DesiredDir.IsNearlyZero())
		{
			DesiredDir = Drone->Vel.GetSafeNormal();
		}
		FHitResult AvoidHit;
		const FVector TraceStart = Drone->GetActorLocation();
		const FVector TraceEnd = TraceStart + DesiredDir * WallLookAhead;
		// 翻越记忆：机身高过箱顶后水平射线就不再命中箱面（升力会瞬间消失），
		// 而朝低处目标的转向此时指向前下方 → 机身在顶棱高度俯冲撞回箱面，观感即"翻箱不够高"。
		// 爬到 箱顶+ClimbClearance 之前记忆顶住升力不撤，干净跨过顶棱才改平。
		bool bClimbing = Drone->ClimbFloorZ > TraceStart.Z;
		if (DesiredDir.SizeSquared() > 0.01f
			&& World->LineTraceSingleByChannel(AvoidHit, TraceStart, TraceEnd, ECC_Visibility)
			&& AvoidHit.Normal.Z < 0.7f) // 忽略地面/坡面，只躲竖直面
		{
			const float ObstacleTop = AvoidHit.GetActor()
				? AvoidHit.GetActor()->GetComponentsBoundingBox().Max.Z
				: AvoidHit.ImpactPoint.Z;
			if (ObstacleTop - TraceStart.Z < ClimbOverHeight)
			{
				// 低障碍：抬升翻越（主修正——蜂群被箱子挡住的根因修复），并记下安全改平高度
				Drone->ClimbFloorZ = FMath::Max(Drone->ClimbFloorZ, ObstacleTop + ClimbClearance);
				Steer += (DesiredDir + FVector::UpVector * 2.f).GetSafeNormal() * 3.5f;
				bClimbing = true;
			}
			else
			{
				Steer += AvoidHit.Normal.GetSafeNormal2D() * 2.5f;
			}
		}
		if (bClimbing)
		{
			// 翻越期间持续升力（射线脱靶后顶住不俯冲），比朝向目标的下坠分量强
			Steer += FVector::UpVector * 2.5f;
		}
		else
		{
			Drone->ClimbFloorZ = -1.f; // 已过顶改平，清翻越记忆
		}

		Drone->Vel = (Drone->Vel + Steer * DeltaTime * 900.f).GetClampedToMaxSize(Speed);

		// sweep 移动是防穿墙硬保证：撞上即停在墙面（依赖墙在 WorldStatic 通道，方案 §3.4 W1/W2）
		FHitResult MoveHit;
		const FVector NewLocation = Drone->GetActorLocation() + Drone->Vel * DeltaTime;
		if (!Drone->SetActorLocation(NewLocation, true, &MoveHit) && MoveHit.IsValidBlockingHit())
		{
			// 贴墙滑动：速度投影到墙面切线继续走 + 轻微离墙推力，避免"趴墙抖动"
			Drone->Vel = FVector::VectorPlaneProject(Drone->Vel, MoveHit.Normal) + MoveHit.Normal * 50.f;

			// 撞上的若是低障碍：额外抬升助力，确保翻过去而不是反复撞击
			const float BlockTop = MoveHit.GetActor()
				? MoveHit.GetActor()->GetComponentsBoundingBox().Max.Z
				: MoveHit.ImpactPoint.Z;
			if (BlockTop - Drone->GetActorLocation().Z < ClimbOverHeight)
			{
				Drone->Vel.Z += 450.f;
				Drone->ClimbFloorZ = FMath::Max(Drone->ClimbFloorZ, BlockTop + ClimbClearance);
			}
		}
	}
}
