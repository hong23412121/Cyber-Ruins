#include "AI/CyberEnemyAIController.h"

#include "AI/CyberAIFunctionLibrary.h"

#include "Animation/AnimInstance.h"
#include "Animation/AnimMontage.h"
#include "Animation/AnimSingleNodeInstance.h"
#include "Animation/AnimSequence.h"
#include "Animation/AnimationAsset.h"
#include "Components/CapsuleComponent.h"
#include "Components/SkeletalMeshComponent.h"
#include "Components/StateTreeAIComponent.h"
#include "Engine/World.h"
#include "GameFramework/Character.h"
#include "GameFramework/Pawn.h"
#include "GameFramework/PlayerController.h"
#include "Navigation/CrowdFollowingComponent.h"
#include "Perception/AIPerceptionComponent.h"
#include "Perception/AIPerceptionTypes.h"
#include "Perception/AISenseConfig_Sight.h"
#include "Perception/AISense_Sight.h"
#include "StateTree.h"

ACyberEnemyAIController::ACyberEnemyAIController()
{
	// StateTree 运行组件（AI 版，Context Actor = 本 AIC）。
	// 同时挂进 AIC 的 Brain 槽：引擎在 Possess 流程自动 StartLogic，与旧 BT 同一套生命周期。
	// Create Default Subobject：创造出厂默认零件
	// TEXT("StateTreeComp")：属性
	UStateTreeAIComponent* STComp = CreateDefaultSubobject<UStateTreeAIComponent>(TEXT("StateTreeComp"));
	StateTreeComp = STComp;  //protected类型，场监
	BrainComponent = STComp;  //  AAIController（父类）带的大脑插槽，插上放映机（场监）

	// 感知组件（方案 §3.3：视觉 20m、正面 140° 锥）——C++ 配置，免蓝图连线
	// AIPerceptionComponent眼睛；AISenseConfig_Sight视力表
	PerceptionComponent = CreateDefaultSubobject<UAIPerceptionComponent>(TEXT("PerceptionComponent"));
	UAISenseConfig_Sight* Sight = CreateDefaultSubobject<UAISenseConfig_Sight>(TEXT("SightConfig"));
	//以下为配置
	Sight->SightRadius = 4000.f;                    // 近于40m标位看到（12-12 地图×2后感知等比×2）
	Sight->LoseSightRadius = 5000.f;                // 远于50m丢失
	Sight->PeripheralVisionAngleDegrees = 70.f;    // 半角 70°（正面 140° 锥）
	Sight->DetectionByAffiliation.bDetectEnemies = true;  //是否报告敌人呢/中立/友方阵营。由于现在没有分阵营，所以全部报告
	Sight->DetectionByAffiliation.bDetectNeutrals = true;
	Sight->DetectionByAffiliation.bDetectFriendlies = true;
	Sight->AutoSuccessRangeFromLastSeenLocation = 300.f; // 贴脸3m内，就算人物被物体挡住也会保持发现状态
	Sight->SetMaxAge(5.f); // 丢失位置记忆保留5s。好处：裁决者搜寻姿态/玩家出现在同一位置不需要重新跑流程，减少流程时长
	
	if (PerceptionComponent)
	{
		PerceptionComponent->ConfigureSense(*Sight); // 把配置好的视力表装到眼睛上。Sight为视力表的指针类，参数为实体
		PerceptionComponent->SetDominantSense(UAISense_Sight::StaticClass()); // 设置主要感知为视觉类的固定类
		// StaticClass() 是每个 UCLASS 自动获得的引擎方法：返回这个类本身的属性列表
		PerceptionComponent->OnTargetPerceptionUpdated.AddDynamic(this, &ACyberEnemyAIController::HandleTargetPerceptionUpdated);
		// 感知系统。AddDynamic订阅有事喊HandleTargetPerceptionUpdated方法。ACyberEnemyAIController就是本类。取地址是取哪一页，类名是身份的一部分
		// this是对象的部分而不是类的部分，属于是伪实例化，是员工，十个怪物有十个this，但是十个怪通用一个HandleTargetPerceptionUpdated方法
	}

	// RVO ·群体避让参数（方案 §3.3）：AAIController 默认已带 CrowdFollowingComponent，这里只调参。
	// PathFollowingComponent 是 private 成员，用公开的 GetPathFollowingComponent() 取
	// 设置通用的群体避让属性/初值
	if (UCrowdFollowingComponent* Crowd = Cast<UCrowdFollowingComponent>(GetPathFollowingComponent()))
	{
		Crowd->SetCrowdSeparation(true, true);                    // 群体分离：防围攻时重叠
		Crowd->SetCrowdSeparationWeight(1.0f, true);                  // 挤的时候互相推开的力度
		Crowd->SetCrowdAvoidanceQuality(ECrowdAvoidanceQuality::Medium, true); // 质量 Medium(2)
	}
}

void ACyberEnemyAIController::OnPossess(APawn* InPawn)
{
	// SetStateTree 在逻辑运行中是 no-op：若组件已随 BeginPlay 自启动，先停再换再启
	// 放映机正在运行时，无法调用setstatetree（若调用会没反应），所以要先暂停放映机，插入剧本后继续执行。核心就是插入剧本
	if (StateTreeComp && EnemyStateTree)
	{
		const bool bWasRunning = StateTreeComp->IsRunning();
		UE_LOG(LogTemp, Warning, TEXT("[AI启动] %s OnPossess：bWasRunning=%d Pawn=%s"),
			*GetNameSafe(InPawn), bWasRunning ? 1 : 0, *GetNameSafe(GetPawn()));
		if (bWasRunning)
		{
			StateTreeComp->StopLogic(TEXT("RebindStateTree")); // TEXT放的是写给日志的停机原因
		}
		StateTreeComp->SetStateTree(EnemyStateTree);
		if (bWasRunning)
		{
			StateTreeComp->StartLogic();
		}
		else
		{
			// UE5.8 possess 链（Controller.cpp:342→378 实锤）：OnPossess 派发在 SetPawn 之前——
			// 此刻 GetPawn()=null，立即补启动 SetContextRequirements 仍找不到 Pawn（12-17 日志实锤 Pawn=None）。
			// 延迟到下一帧（possess 已完成）再补启动；IsRunning 检查天然防双启动：
			// 摆放怪组件 BeginPlay 自启动成功后 IsRunning=true 自动跳过。
			TWeakObjectPtr<ACyberEnemyAIController> WeakThis(this);
			GetWorldTimerManager().SetTimerForNextTick([WeakThis]()
			{
				ACyberEnemyAIController* AIC = WeakThis.Get();
				if (AIC && AIC->StateTreeComp && !AIC->StateTreeComp->IsRunning() && AIC->GetPawn())
				{
					AIC->StateTreeComp->StartLogic();
					UE_LOG(LogTemp, Warning, TEXT("[AI启动] %s 下一帧补启动 IsRunning=%d"),
						*GetNameSafe(AIC->GetPawn()), AIC->StateTreeComp->IsRunning() ? 1 : 0);
				}
			});
		}
	}

	// 记录出生点：哨兵 15m / 裁决者 30m 的 leash 基准（StateTree 条件直接读）
	HomeLocation = InPawn ? InPawn->GetActorLocation() : FVector::ZeroVector;
	// 获取实物此刻的身体坐标，防御性写法

	// 护盾初始化满盾（裁决者 300；其余怪 ShieldHealthMax=0 无盾，分支不进）
	ShieldHealth = ShieldHealthMax;

	// 玩家打怪闭环：玩家武器（RifleHitscan/KnifeHitCheck）走引擎 ApplyDamage → OnTakeAnyDamage，
	// 这里转发进扣血链路（弹道已判定命中，无需再做距离判定）
	if (InPawn)
	{
		InPawn->OnTakeAnyDamage.AddDynamic(this, &ACyberEnemyAIController::HandlePawnDamaged);
	}

	Super::OnPossess(InPawn);
	// 把标记好的身体给父类，让他完成剩下的登记流程。结束后大脑就可以接管怪物的身体了
}

void ACyberEnemyAIController::HandlePawnDamaged(AActor* DamagedActor, float Damage, const UDamageType* DamageType, AController* InstigatedBy, AActor* DamageCauser)
{
	if (bDead || Damage <= 0.f)
	{
		return;
	}

	UE_LOG(LogTemp, Warning, TEXT("[Hurt] %s 被 %s 的攻击命中（引擎伤害 %.0f）"),
		*GetNameSafe(GetPawn()), *GetNameSafe(DamageCauser), Damage);
	ApplyHit(FMath::Max(FMath::RoundToInt(Damage), 1));
}

void ACyberEnemyAIController::HandleTargetPerceptionUpdated(AActor* Actor, FAIStimulus Stimulus)
{
	// 已死不再感知（死了就是死了，别躺着还喊看见）
	if (bDead)
	{
		return;
	}

	// 敌我过滤（方案 §11 集成约束）：普通怪只把玩家当目标，怪与怪互不触发追击/绕后，
	// 否则哨兵会去追掠食者、掠食者绕到哨兵背后——测试关卡多怪同屏时尤其致命。
	// 例外：故障体 bTargetOtherEnemies = 敌我不分——其他活怪（含故障体同伴）也是有效目标
	const APawn* SensedPawn = Cast<APawn>(Actor);
	if (!SensedPawn)
	{
		return;
	}
	if (!SensedPawn->IsPlayerControlled())
	{
		const ACyberEnemyAIController* SensedAIC = Cast<ACyberEnemyAIController>(SensedPawn->GetController());
		const bool bValidMonsterTarget = bTargetOtherEnemies && SensedAIC && !SensedAIC->bDead
			&& SensedPawn != GetPawn();
		if (!bValidMonsterTarget)
		{
			return;
		}
	}

	// 故障体优先玩家（12-22 用户定稿）：视野内同时有玩家和其他怪时打玩家——
	// 当前目标已是玩家时，看见其他怪不换目标不清状态（玩家丢了才会捡怪目标）
	if (bTargetOtherEnemies && CurrentTarget != nullptr)
	{
		const APawn* CurrentTargetPawn = Cast<APawn>(CurrentTarget.Get());
		if (CurrentTargetPawn && CurrentTargetPawn->IsPlayerControlled()
			&& SensedPawn != GetPawn() && !SensedPawn->IsPlayerControlled())
		{
			return;
		}
	}

	bCanSeeTarget = Stimulus.WasSuccessfullySensed();
	// relentless 锁定（掠食者 12-22 用户定稿"只受感知位置影响，不受视觉遮挡影响"）：
	// 丢失翻转时目标还锁着 → 不清目标不发 EnemyLost，追击穿墙跟活体位置；
	// 放弃条件只剩 Tick 的"距家超 RelentlessLeashDistance"（放弃后须重新看见才再锁）
	const bool bKeepLocked = bRelentlessPursuit && !bCanSeeTarget && CurrentTarget == Actor;
	if (!bKeepLocked)
	{
		// 丢失时必须清空 CurrentTarget（12-13 日志实锤：不清空则漫游态"有目标就再绕后"门槛永真，
		// 掠食者对看不见也够不着的目标无限循环绕后/空冲，永不真正脱战）
		CurrentTarget = bCanSeeTarget ? Actor : nullptr;
	}

	UE_LOG(LogTemp, Display, TEXT("[Perception] %s %s %s（距离 %.0fcm%s）"),
		*GetNameSafe(GetPawn()),
		bCanSeeTarget ? TEXT("看见") : TEXT("丢失"),
		*GetNameSafe(Actor),
		Actor ? FVector::Dist(GetPawn() ? GetPawn()->GetActorLocation() : FVector::ZeroVector, Actor->GetActorLocation()) : -1.f,
		bKeepLocked ? TEXT("，锁定不放（无视遮挡）") : TEXT(""));

	if (!StateTreeComp)
	{
		return;
	}

	if (bCanSeeTarget)
	{
		// 看见：事件带目标载荷，追击状态可把 Payload.Target 绑给移动任务
		SeenPayload.Target = Actor;
		StateTreeComp->SendStateTreeEvent(FCyberRuinNativeTags::Get().EnemySeen, FConstStructView::Make(SeenPayload), TEXT("Perception"));
	}
	else if (!bKeepLocked)
	{
		StateTreeComp->SendStateTreeEvent(FCyberRuinNativeTags::Get().EnemyLost, FConstStructView(), TEXT("Perception"));
	}
}

void ACyberEnemyAIController::FreezeLogic()
{
	StopMovement();
	if (StateTreeComp)
	{
		StateTreeComp->PauseLogic(TEXT("Freeze"));
	}
}

void ACyberEnemyAIController::UnfreezeLogic()
{
	if (StateTreeComp)
	{
		StateTreeComp->ResumeLogic(TEXT("Unfreeze"));
	}
}

void ACyberEnemyAIController::Tick(float DeltaSeconds)
{
	Super::Tick(DeltaSeconds);

	// 已死：死亡动画播完（非循环引擎自动冻末帧）→ 留尸倒计时 → 销毁退场；步态/调试全停
	if (bDead)
	{
		if (ActionRemaining > 0.f)
		{
			ActionRemaining -= DeltaSeconds;
			if (ActionRemaining <= 0.f)
			{
				ActionRemaining = 0.f;
				// ABP 模式死亡蒙太奇播完：停动画定格末帧（ABP 会自动回 Idle 状态机，尸体"诈尸"不行）
				if (bDeathMontagePlaying)
				{
					bDeathMontagePlaying = false;
					if (USkeletalMeshComponent* EnemyMesh = GetEnemyMesh())
					{
						EnemyMesh->Stop();
					}
				}
				CorpseRemaining = CorpseLifespanSeconds; // 动画播完，进入留尸期（保持倒地姿势躺 5s）
			}
		}
		else if (CorpseRemaining > 0.f)
		{
			CorpseRemaining -= DeltaSeconds;
			if (CorpseRemaining <= 0.f)
			{
				UE_LOG(LogTemp, Display, TEXT("[Death] %s 留尸 %.0fs 期满，销毁退场"), *GetNameSafe(GetPawn()), CorpseLifespanSeconds);
				if (APawn* MyPawn = GetPawn())
				{
					MyPawn->Destroy();
				}
				Destroy(); // 控制器随身体一起退场，别留孤儿 AIC 占内存
			}
		}
		return;
	}

	// 目标已死清理（故障体敌我不分引入的通路）：怪目标被击杀后尸体仍可见，
	// 感知刺激不翻转、不会发丢失事件——主动判死：目标是已死怪 → 清空 + 发 EnemyLost
	// （追击/攻击态据此折回漫游，不会对着尸体永续挥拳）
	if (CurrentTarget != nullptr)
	{
		const APawn* TargetPawn = Cast<APawn>(CurrentTarget.Get());
		const ACyberEnemyAIController* TargetAIC = TargetPawn ? Cast<ACyberEnemyAIController>(TargetPawn->GetController()) : nullptr;
		if (TargetAIC && TargetAIC->bDead)
		{
			UE_LOG(LogTemp, Display, TEXT("[Perception] %s 的目标 %s 已死亡，视为丢失"),
				*GetNameSafe(GetPawn()), *GetNameSafe(CurrentTarget.Get()));
			CurrentTarget = nullptr;
			bCanSeeTarget = false;
			if (StateTreeComp)
			{
				StateTreeComp->SendStateTreeEvent(FCyberRuinNativeTags::Get().EnemyLost, FConstStructView(), TEXT("TargetDead"));
			}
		}
	}

	// relentless 追击距离（掠食者 12-22 用户定稿 20000）：距家超此值放弃锁定（清目标+发 EnemyLost），
	// ST 走既有丢失转换回待机——放弃后须重新看见才再锁，防"leash 拉回→立刻再锁"乒乓
	if (bRelentlessPursuit && CurrentTarget != nullptr && GetPawn())
	{
		const float HomeDist = FVector::Dist2D(GetPawn()->GetActorLocation(), HomeLocation);
		if (HomeDist > RelentlessLeashDistance)
		{
			UE_LOG(LogTemp, Warning, TEXT("[掠食者] %s 追出 %.0fcm（距家超 %.0f），放弃锁定"),
				*GetNameSafe(GetPawn()), HomeDist, RelentlessLeashDistance);
			CurrentTarget = nullptr;
			bCanSeeTarget = false;
			if (StateTreeComp)
			{
				StateTreeComp->SendStateTreeEvent(FCyberRuinNativeTags::Get().EnemyLost, FConstStructView(), TEXT("RelentlessLeash"));
			}
		}
	}

	// 调试自动挨刀（受击链路测试通路，玩家侧攻击就绪后关旗）：玩家贴近 250cm 内每 1.5s 挨一刀（DebugHitDamage）
	if (bDebugAutoTakeHit)
	{
		UWorld* World = GetWorld();
		APlayerController* PC = World ? World->GetFirstPlayerController() : nullptr;
		APawn* PlayerPawn = PC ? PC->GetPawn() : nullptr;
		if (PlayerPawn && GetPawn() && FVector::Dist2D(GetPawn()->GetActorLocation(), PlayerPawn->GetActorLocation()) <= 250.f)
		{
			DebugHitTimer -= DeltaSeconds;
			if (DebugHitTimer <= 0.f)
			{
				DebugHitTimer = 1.5f;
				TryReceiveHit(PlayerPawn, 250.f, DebugHitDamage);
			}
		}
		else
		{
			DebugHitTimer = 1.5f; // 离范围重置满弦：走近后第 1.5s 才挨第一刀
		}
	}

	// 灰盒单节点动画驱动（走 ABP 的怪如哨兵在此直接返回，零开销）：
	// 速度 → BlendSpace 混合位置；一次性动作（背刺/开火/受击）播完恢复跑动
	UAnimSingleNodeInstance* SingleNode = GetSingleNodeAnim();
	if (!SingleNode)
	{
		// ABP 模式（审计官）：无 idle 资产，纯静止（不在攻击/受击动作中）时冻帧代替走秀待机；
		// 攻击/受击期间速度也为 0，必须靠 ActionRemaining 区分，否则会冻坏蒙太奇
		if (APawn* ABPPawn = GetPawn())
		{
			if (USkeletalMeshComponent* ABPMesh = ABPPawn->FindComponentByClass<USkeletalMeshComponent>())
			{
				const float ABPSpeed = ABPPawn->GetVelocity().Size2D();
				ABPMesh->bPauseAnims = !(ActionRemaining > 0.f || ABPSpeed > 30.f);
			}
		}
		// 12-13 修：ABP 模式也必须倒计时一次性动作——原在此直接 return，ActionRemaining 永不归零，
		// IsActionPlaying() 永真 → 审计官攻击任务永不收招，ST 卡死在攻击态
		//（出招一次后站桩：跑开不追、靠近不打——12-13 三轮 PIE 日志实锤：出招后 13s 零状态日志）
		if (ActionRemaining > 0.f)
		{
			ActionRemaining = FMath::Max(0.f, ActionRemaining - DeltaSeconds);
		}
		return;
	}

	if (ActionRemaining > 0.f)
	{
		ActionRemaining -= DeltaSeconds;
		if (ActionRemaining <= 0.f)
		{
			ActionRemaining = 0.f;
			if (LocomotionBlendSpace)
			{
				// 非循环动作播到末尾时引擎自动 SetPlaying(false)（AnimSingleNodeInstanceProxy 非循环分支），
				// 而 SetAnimationAsset 不会拉回播放状态——不显式 SetPlaying(true)，怪会永远冻在动作末帧姿势平移
				SingleNode->SetAnimationAsset(LocomotionBlendSpace, true, LocomotionPlayRate);
				SingleNode->SetPlaying(true);
				// 立即喂当前速度，避免恢复瞬间闪一帧零速待机
				const APawn* MyPawn = GetPawn();
				SingleNode->SetBlendSpacePosition(FVector(MyPawn ? MyPawn->GetVelocity().Size2D() : 0.f, 0.f, 0.f));
			}
		}
		return;
	}

	if (LocomotionBlendSpace)
	{
		const APawn* MyPawn = GetPawn();
		const float Speed2D = MyPawn ? MyPawn->GetVelocity().Size2D() : 0.f;
		SingleNode->SetBlendSpacePosition(FVector(Speed2D, 0.f, 0.f));
		SingleNode->SetPlayRate(LocomotionPlayRate);
		// 单动画混合空间没有 idle 资产（Chen 只提供 move/attack/death）：静止时冻帧，
		// 避免速度归零后播行走动画开头（原地踏步观感）
		SingleNode->SetPlaying(Speed2D > 30.f);
	}
}

void ACyberEnemyAIController::PlayPrimaryAction()
{
	PlayOneShot(PrimaryActionAnim);
}

void ACyberEnemyAIController::PlaySecondaryAction()
{
	PlayOneShot(SecondaryActionAnim);
}

void ACyberEnemyAIController::PlayHitReact()
{
	PlayOneShot(HitReactAnim);
}

USkeletalMeshComponent* ACyberEnemyAIController::GetEnemyMesh() const
{
	APawn* MyPawn = GetPawn();
	return MyPawn ? MyPawn->FindComponentByClass<USkeletalMeshComponent>() : nullptr;
}

UAnimSingleNodeInstance* ACyberEnemyAIController::GetSingleNodeAnim() const
{
	USkeletalMeshComponent* EnemyMesh = GetEnemyMesh();
	return EnemyMesh ? Cast<UAnimSingleNodeInstance>(EnemyMesh->GetAnimInstance()) : nullptr;
}

void ACyberEnemyAIController::PlayOneShot(UAnimationAsset* Anim, float PlayRate)
{
	if (!Anim || ActionRemaining > 0.f)
	{
		return;
	}

	// 单节点模式（四怪灰盒步态）：SetAnimationAsset 直播（AnimSequence/BlendSpace；蒙太奇走原生 Montage_Play 分支）
	if (UAnimSingleNodeInstance* SingleNode = GetSingleNodeAnim())
	{
		if (!LocomotionBlendSpace)
		{
			return;
		}
		SingleNode->SetAnimationAsset(Anim, false, PlayRate);
		SingleNode->SetPlaying(true);
		ActionRemaining = Anim->GetPlayLength() / FMath::Max(PlayRate, 0.01f) + 0.05f;
		return;
	}

	// ABP 模式（审计官正式 AnimBP）：蒙太奇走 AnimInstance 原生 Montage_Play（生效帧通知照常触发）
	if (UAnimMontage* Montage = Cast<UAnimMontage>(Anim))
	{
		USkeletalMeshComponent* EnemyMesh = GetEnemyMesh();
		UAnimInstance* AnimInst = EnemyMesh ? EnemyMesh->GetAnimInstance() : nullptr;
		if (AnimInst && AnimInst->Montage_Play(Montage, FMath::Max(PlayRate, 0.01f)) > 0.f)
		{
			ActionRemaining = Montage->GetPlayLength() / FMath::Max(PlayRate, 0.01f) + 0.05f;
		}
	}
}

void ACyberEnemyAIController::HandleAttackHit(float HitRange, int32 Damage, bool bIsAOE, float AoeRadius, bool bIsGrab)
{
	// 攻击生效帧结算（蒙太奇通知回调）：对当前目标按距离判定，命中后调 BPI_Damageable 真实扣血
	AActor* Target = CurrentTarget.Get();
	if (!Target || !GetPawn())
	{
		UE_LOG(LogTemp, Display, TEXT("[Attack] %s 出招生效帧无目标，落空"), *GetNameSafe(GetPawn()));
		return;
	}

	const float Dist = FVector::Dist2D(GetPawn()->GetActorLocation(), Target->GetActorLocation());
	const float Range = bIsAOE ? AoeRadius : HitRange;
	if (Dist <= Range)
	{
		// 怪→玩家真实伤害：目标实现了 BPI_Damageable 就真扣血；没实现（当前玩家 Pawn 未挂血量系统）保持日志
		const bool bApplied = UCyberAIFunctionLibrary::ApplyDamageToActor(Target, Damage, GetPawn());
		UE_LOG(LogTemp, Warning, TEXT("[Attack] %s 攻击命中 %s（距离 %.0f ≤ %.0f%s）造成 %d 点伤害 → %s"),
			*GetNameSafe(GetPawn()), *GetNameSafe(Target), Dist, Range, bIsAOE ? TEXT("，AOE") : TEXT(""), Damage,
			bApplied ? TEXT("已调 ApplyDamage 真实扣血") : TEXT("目标未实现伤害接口，等待玩家侧血量系统"));
	}
	else
	{
		UE_LOG(LogTemp, Display, TEXT("[Attack] %s 攻击落空（%s 在 %.0fcm，超出命中距离 %.0f）"),
			*GetNameSafe(GetPawn()), *GetNameSafe(Target), Dist, Range);
	}
}

bool ACyberEnemyAIController::TryReceiveHit(AActor* Attacker, float HitRange, int32 Damage)
{
	if (bDead || !Attacker || !GetPawn() || Damage <= 0)
	{
		return false;
	}

	// 距离击中判定（灰盒约定：进圈即中；正式弹道/投掷物/碰撞由 Gameplay 层接管后替换）
	const float Dist = FVector::Dist2D(GetPawn()->GetActorLocation(), Attacker->GetActorLocation());
	if (Dist > HitRange)
	{
		UE_LOG(LogTemp, Display, TEXT("[Hurt] %s 未被 %s 击中（距离 %.0f > %.0f）"),
			*GetNameSafe(GetPawn()), *GetNameSafe(Attacker), Dist, HitRange);
		return false;
	}

	UE_LOG(LogTemp, Warning, TEXT("[Hurt] %s 被 %s 击中（距离 %.0f ≤ %.0f）"),
		*GetNameSafe(GetPawn()), *GetNameSafe(Attacker), Dist, HitRange);
	ApplyHit(Damage);
	return true;
}

void ACyberEnemyAIController::ApplyHit(int32 Damage)
{
	if (bDead)
	{
		return;
	}

	// 护盾期（裁决者，12-22 伤害驱动破盾）：伤害由盾吸收不进血量；盾血耗尽 = 破盾转追杀
	// （bShieldBroken → ST_Arbiter 的 IsShieldBroken 条件放行守盾警戒 → 追杀转换）
	if (ShieldHealthMax > 0.f && !bShieldBroken)
	{
		ShieldHealth -= Damage;
		if (ShieldHealth <= 0.f)
		{
			ShieldHealth = 0.f;
			bShieldBroken = true;
			PlayHitReact(); // 破盾表现（MM_Attack_03 替身）
			// 破盾时目标不在视野（超视距狙盾）：追杀态无目标进不去，留在守盾态保持破盾——看见即追，
			// 不秒回岗重铸白送满盾（12-22 修复：原日志固定喊"转入追杀"但实际秒重铸，15 发白打）
			UE_LOG(LogTemp, Warning, TEXT("[裁决者] %s 护盾被击破！%s"),
				*GetNameSafe(GetPawn()),
				CurrentTarget ? TEXT("转入追杀") : TEXT("目标不在视野——保持破盾，看见即追"));
		}
		else
		{
			PlayHitReact();
			UE_LOG(LogTemp, Warning, TEXT("[裁决者] %s 护盾吸收伤害 %d，剩余盾血 %.0f / %.0f"),
				*GetNameSafe(GetPawn()), Damage, ShieldHealth, ShieldHealthMax);
		}
		return;
	}

	Health -= Damage;
	if (Health <= 0.f)
	{
		Die();
	}
	else
	{
		// 受击表现：攻击动作播到一半时挨刀不顶掉攻击（PlayOneShot 在播即跳过）——出招者不轻易硬直
		PlayHitReact();
		UE_LOG(LogTemp, Warning, TEXT("[Hurt] %s 剩余血量 %.0f"), *GetNameSafe(GetPawn()), Health);
	}
}

void ACyberEnemyAIController::Die()
{
	bDead = true;
	StopMovement();
	if (StateTreeComp)
	{
		StateTreeComp->StopLogic(TEXT("Death")); // 行为全停（巡逻/追击/攻击全下岗）
	}
	// 死亡方式由下方分支自述（死亡动画冻末帧 / 无动画布娃娃兜底）——主日志保持中性，
	// 原"播放死亡动画"在无动画资产时与布娃娃兜底日志自相矛盾（12-22 哨兵死亡实锤双日志）
	UE_LOG(LogTemp, Warning, TEXT("[Death] %s 血量归零（留尸 %.0fs 后销毁）"),
		*GetNameSafe(GetPawn()), CorpseLifespanSeconds);

	// 播死亡动画：非循环播完引擎自动冻末帧；Tick 的 bDead 分支不进跑动恢复，倒地姿势定格到底
	if (UAnimSingleNodeInstance* SingleNode = GetSingleNodeAnim(); SingleNode && DeathAnim)
	{
		SingleNode->SetAnimationAsset(DeathAnim, false, 1.f);
		SingleNode->SetPlaying(true);
		ActionRemaining = DeathAnim->GetPlayLength() + 0.05f;
	}
	else if (UAnimMontage* DeathMontage = Cast<UAnimMontage>(DeathAnim))
	{
		// ABP 模式：死亡蒙太奇走 Montage_Play，播完 Tick 停动画定格末帧
		USkeletalMeshComponent* EnemyMesh = GetEnemyMesh();
		UAnimInstance* AnimInst = EnemyMesh ? EnemyMesh->GetAnimInstance() : nullptr;
		if (AnimInst && AnimInst->Montage_Play(DeathMontage, 1.f) > 0.f)
		{
			ActionRemaining = DeathMontage->GetPlayLength() + 0.05f;
			bDeathMontagePlaying = true;
		}
		else
		{
			CorpseRemaining = CorpseLifespanSeconds;
		}
	}
	else
	{
		// 死亡动画没配（或皮不在）：布娃娃兜底（12-17 队友定稿——哨兵无死亡动画资产，ragdoll 倒地比定格自然）。
		// 有 PhysicsAsset 才开物理模拟；胶囊碰撞顺手关掉防尸体挡路。留尸期照常 5s 销毁。
		if (USkeletalMeshComponent* EnemyMesh = GetEnemyMesh())
		{
			if (EnemyMesh->GetPhysicsAsset())
			{
				EnemyMesh->SetCollisionProfileName(TEXT("Ragdoll"));
				EnemyMesh->SetCollisionEnabled(ECollisionEnabled::QueryAndPhysics);
				EnemyMesh->SetAllBodiesSimulatePhysics(true);
				EnemyMesh->WakeAllRigidBodies();
				EnemyMesh->bBlendPhysics = true;
				if (ACharacter* Char = Cast<ACharacter>(GetPawn()))
				{
					if (UCapsuleComponent* Capsule = Char->GetCapsuleComponent())
					{
						Capsule->SetCollisionEnabled(ECollisionEnabled::NoCollision);
					}
				}
				UE_LOG(LogTemp, Warning, TEXT("[Death] %s 无死亡动画，布娃娃倒地"), *GetNameSafe(GetPawn()));
			}
		}
		CorpseRemaining = CorpseLifespanSeconds;
	}
}
