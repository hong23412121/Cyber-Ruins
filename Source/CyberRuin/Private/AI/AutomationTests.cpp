// 怪物 AI 寻路件自动化测试（方案 §五 巡逻折返 / §十 攻击名额）
// 运行方式（无头）：
//   UnrealEditor-Cmd.exe CyberRuin.uproject -ExecCmds="Automation RunTests CyberRuin; Quit" -TestExit="Automation Test Queue Empty" -unattended -nullrhi

#if WITH_DEV_AUTOMATION_TESTS

#include "Misc/AutomationTest.h"

#include "AI/AttackSlotSubsystem.h"
#include "AI/CyberEnemyAIController.h"
#include "AI/CyberEnemySpawner.h"
#include "AI/PatrolRouteComponent.h"
#include "Engine/TargetPoint.h"
#include "Engine/World.h"
#include "GameFramework/Character.h"

namespace
{
	UWorld* MakeTestWorld(const TCHAR* WorldName)
	{
		// CreateWorld 内部已自带持久关卡与子系统初始化（含 WorldSettings 生成）。
		// 不要再手动调 InitializeNewWorld：会导致 WorldSettings 二次生成 →
		// "Cannot generate unique name for 'WorldSettings'" 致命错（UE 5.8 实测）。
		return UWorld::CreateWorld(EWorldType::Game, false, FName(WorldName));
	}

	ATargetPoint* SpawnPoint(UWorld* World, const FVector& Location)
	{
		ATargetPoint* Point = World ? World->SpawnActor<ATargetPoint>() : nullptr;
		if (Point)
		{
			Point->SetActorLocation(Location);
		}
		return Point;
	}
}

// ---- 巡逻往返折返：Num=3 期望 GetCurrentPoint 序列 1,2,1,0,1,2（端点折返跳过、无重复无死循环）----
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCyberRuinPatrolPingPongTest, "CyberRuin.AI.PatrolRoute.PingPong",
	EAutomationTestFlags::EngineFilter | EAutomationTestFlags::EditorContext)

bool FCyberRuinPatrolPingPongTest::RunTest(const FString& Parameters)
{
	UWorld* World = MakeTestWorld(TEXT("CyberRuinPatrolRouteTest"));
	if (!TestNotNull(TEXT("测试世界"), World))
	{
		return false;
	}

	UPatrolRouteComponent* Route = NewObject<UPatrolRouteComponent>(World);
	ATargetPoint* P0 = SpawnPoint(World, FVector(0.f, 0.f, 0.f));
	ATargetPoint* P1 = SpawnPoint(World, FVector(400.f, 0.f, 0.f));
	ATargetPoint* P2 = SpawnPoint(World, FVector(800.f, 0.f, 0.f));
	Route->Points.Add(P0);
	Route->Points.Add(P1);
	Route->Points.Add(P2);

	TestTrue(TEXT("初始点"), Route->GetCurrentPoint() == P0);
	Route->Advance(); TestTrue(TEXT("→1"), Route->GetCurrentPoint() == P1);
	Route->Advance(); TestTrue(TEXT("→2"), Route->GetCurrentPoint() == P2);
	Route->Advance(); TestTrue(TEXT("折返→1"), Route->GetCurrentPoint() == P1);
	Route->Advance(); TestTrue(TEXT("→0"), Route->GetCurrentPoint() == P0);
	Route->Advance(); TestTrue(TEXT("折返→1"), Route->GetCurrentPoint() == P1);
	Route->Advance(); TestTrue(TEXT("→2"), Route->GetCurrentPoint() == P2);

	// 循环模式：2 → 0 → 1 → 2
	Route->bPingPong = false;
	Route->Advance(); TestTrue(TEXT("循环→0"), Route->GetCurrentPoint() == P0);
	Route->Advance(); TestTrue(TEXT("循环→1"), Route->GetCurrentPoint() == P1);
	Route->Advance(); TestTrue(TEXT("循环→2"), Route->GetCurrentPoint() == P2);

	// 单点：恒定
	UPatrolRouteComponent* RouteSingle = NewObject<UPatrolRouteComponent>(World);
	RouteSingle->Points.Add(P0);
	RouteSingle->Advance();
	TestTrue(TEXT("单点恒定"), RouteSingle->GetCurrentPoint() == P0);

	// 无路线：返回空（关掉自动抓点，专测纯空路线语义；惰性补抓在实关另有验证）
	UPatrolRouteComponent* RouteEmpty = NewObject<UPatrolRouteComponent>(World);
	RouteEmpty->bAutoCollectNearbyPoints = false;
	RouteEmpty->Advance();
	TestNull(TEXT("无路线→空"), RouteEmpty->GetCurrentPoint());

	World->DestroyWorld(false);
	return true;
}

// ---- 攻击名额：8 方向 8 名额互异、满员拒绝、释放后复用 ----
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCyberRuinAttackSlotTest, "CyberRuin.AI.AttackSlot.Sectors",
	EAutomationTestFlags::EngineFilter | EAutomationTestFlags::EditorContext)

bool FCyberRuinAttackSlotTest::RunTest(const FString& Parameters)
{
	UWorld* World = MakeTestWorld(TEXT("CyberRuinAttackSlotTest"));
	UAttackSlotSubsystem* Slots = World ? World->GetSubsystem<UAttackSlotSubsystem>() : nullptr;
	if (!TestNotNull(TEXT("名额子系统"), Slots))
	{
		return false;
	}

	ATargetPoint* Target = SpawnPoint(World, FVector(0.f, 0.f, 0.f));

	// 8 个攻击者站在 45° 间隔、半径 300 的环上：每人应占到不同扇区
	TArray<ATargetPoint*> Attackers;
	TArray<FVector> AcquiredPoints;
	for (int32 AngleDeg = 0; AngleDeg < 360; AngleDeg += 45)
	{
		ATargetPoint* Attacker = SpawnPoint(World,
			FVector(FMath::Cos(FMath::DegreesToRadians(AngleDeg)), FMath::Sin(FMath::DegreesToRadians(AngleDeg)), 0.f) * 300.f);
		Attackers.Add(Attacker);

		FVector OutPoint = FVector::ZeroVector;
		TestTrue(*FString::Printf(TEXT("角度 %d 占位成功"), AngleDeg), Slots->TryAcquireSlot(Attacker, Target, OutPoint));
		AcquiredPoints.Add(OutPoint);

		// 站位都落在半径 160 的站位环上
		TestTrue(*FString::Printf(TEXT("角度 %d 站位在环上"), AngleDeg),
			FMath::IsNearlyEqual(OutPoint.Size2D(), 160.f, 1.f));
	}

	// 8 个站位两两互异
	for (int32 i = 0; i < AcquiredPoints.Num(); ++i)
	{
		for (int32 j = i + 1; j < AcquiredPoints.Num(); ++j)
		{
			TestTrue(*FString::Printf(TEXT("站位 %d 与 %d 不重合"), i, j), !(AcquiredPoints[i] == AcquiredPoints[j]));
		}
	}

	// 第 9 个：满员，拒绝（调用方应转游走，不硬挤）
	ATargetPoint* Ninth = SpawnPoint(World, FVector(1000.f, 1000.f, 0.f));
	FVector Ignored = FVector::ZeroVector;
	TestFalse(TEXT("第 9 名额满员拒绝"), Slots->TryAcquireSlot(Ninth, Target, Ignored));

	// 释放 0 号方向后：同方向新攻击者能占到位置
	Slots->Release(Attackers[0]);
	ATargetPoint* Replacement = SpawnPoint(World, FVector(305.f, 0.f, 0.f));
	TestTrue(TEXT("释放后复用"), Slots->TryAcquireSlot(Replacement, Target, Ignored));

	World->DestroyWorld(false);
	return true;
}

// ---- 故障体互殴链路：TryReceiveHit 怪对怪真实伤害（超距落空→扣血→死亡→尸体免疫） ----
// 故障体敌我不分的核心通路：乱拳任务对怪目标直接调对方 AIC 的 TryReceiveHit，
// 本测试无头验证该链路（扣血/死亡置位/死后免疫/距离判定），不依赖项目 Content 资产
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCyberRuinGlitchMutualCombatTest, "CyberRuin.AI.Glitch.MutualCombat",
	EAutomationTestFlags::EngineFilter | EAutomationTestFlags::EditorContext)

bool FCyberRuinGlitchMutualCombatTest::RunTest(const FString& Parameters)
{
	UWorld* World = MakeTestWorld(TEXT("CyberRuinGlitchCombatTest"));
	if (!TestNotNull(TEXT("测试世界"), World))
	{
		return false;
	}

	// 两个怪壳 + 两个 AIC（无 StateTree 资产：OnPossess 跳过绑树，空树 StartLogic 仅告警，不影响战斗底座）
	ACharacter* PawnA = World->SpawnActor<ACharacter>();
	ACharacter* PawnB = World->SpawnActor<ACharacter>();
	ACyberEnemyAIController* AICA = World->SpawnActor<ACyberEnemyAIController>();
	ACyberEnemyAIController* AICB = World->SpawnActor<ACyberEnemyAIController>();
	if (!TestNotNull(TEXT("怪壳 A"), PawnA) || !TestNotNull(TEXT("怪壳 B"), PawnB)
		|| !TestNotNull(TEXT("AIC A"), AICA) || !TestNotNull(TEXT("AIC B"), AICB))
	{
		return false;
	}

	PawnA->SetActorLocation(FVector(0.f, 0.f, 0.f));
	PawnB->SetActorLocation(FVector(100.f, 0.f, 0.f));
	AICA->Possess(PawnA);
	AICB->Possess(PawnB);
	AICB->Health = 50.f;

	// 超距落空：HitRange 250，把 B 拉到 400cm 外
	PawnB->SetActorLocation(FVector(400.f, 0.f, 0.f));
	TestFalse(TEXT("超距落空"), AICB->TryReceiveHit(PawnA, 250.f, 30));

	// 贴身命中：真实扣血（50 → 20）
	PawnB->SetActorLocation(FVector(100.f, 0.f, 0.f));
	TestTrue(TEXT("贴身命中"), AICB->TryReceiveHit(PawnA, 250.f, 30));
	TestTrue(TEXT("扣血 50→20"), FMath::IsNearlyEqual(AICB->Health, 20.f));

	// 二连击致死：血量归零转死亡（bDead 置位，行为全停）
	TestTrue(TEXT("二连击"), AICB->TryReceiveHit(PawnA, 250.f, 30));
	TestTrue(TEXT("死亡置位"), AICB->bDead);

	// 尸体免疫：死后不再挨打（故障体不会对着尸体永续挥拳的底座保障）
	TestFalse(TEXT("尸体免疫"), AICB->TryReceiveHit(PawnA, 250.f, 30));

	World->DestroyWorld(false);
	return true;
}

// ---- 生成系统：数量逐只生成 + 掠食者单局全局上限（多 Spawner 共享全场活体计数） ----
// 注入引擎 ACharacter 类当"怪"（不依赖 Content 资产）；间隔 0 = 同步连发，测试环境无需定时器 tick
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCyberRuinSpawnerTest, "CyberRuin.AI.Spawner.SpawnCountAndLimit",
	EAutomationTestFlags::EngineFilter | EAutomationTestFlags::EditorContext)

bool FCyberRuinSpawnerTest::RunTest(const FString& Parameters)
{
	UWorld* World = MakeTestWorld(TEXT("CyberRuinSpawnerTest"));
	if (!TestNotNull(TEXT("测试世界"), World))
	{
		return false;
	}

	// Spawner A：哨兵型，数量 3，同步连发，无 navmesh 校验（测试环境）
	ACyberEnemySpawner* SpawnerA = World->SpawnActorDeferred<ACyberEnemySpawner>(
		ACyberEnemySpawner::StaticClass(), FTransform::Identity);
	if (!TestNotNull(TEXT("Spawner A"), SpawnerA))
	{
		return false;
	}
	SpawnerA->bAutoBegin = false;
	SpawnerA->OverrideEnemyClass = ACharacter::StaticClass();
	SpawnerA->EnemyType = ECyberSpawnerEnemy::Sentinel;
	SpawnerA->SpawnCount = 3;
	SpawnerA->SpawnInterval = 0.f;
	SpawnerA->bRequireNavigableSpawn = false;
	SpawnerA->FinishSpawning(FTransform::Identity);
	SpawnerA->BeginSpawning();
	TestEqual(TEXT("A 逐只生成 3/3"), SpawnerA->GetSpawnedCount(), 3);

	// Spawner B：掠食者型，数量 5，上限 2——全场已有 3 只活体（A 生成的）→ 全部拦截
	ACyberEnemySpawner* SpawnerB = World->SpawnActorDeferred<ACyberEnemySpawner>(
		ACyberEnemySpawner::StaticClass(), FTransform::Identity);
	if (!TestNotNull(TEXT("Spawner B"), SpawnerB))
	{
		return false;
	}
	SpawnerB->bAutoBegin = false;
	SpawnerB->OverrideEnemyClass = ACharacter::StaticClass();
	SpawnerB->EnemyType = ECyberSpawnerEnemy::Predator;
	SpawnerB->SpawnCount = 5;
	SpawnerB->SpawnInterval = 0.f;
	SpawnerB->bRequireNavigableSpawn = false;
	SpawnerB->PredatorGlobalLimit = 2;
	SpawnerB->FinishSpawning(FTransform::Identity);
	SpawnerB->BeginSpawning();
	TestEqual(TEXT("B 掠食者上限拦截（0 只）"), SpawnerB->GetSpawnedCount(), 0);

	// 全场活体计数（上限判定的底层通路）：A 生成的 3 只都在
	TestEqual(TEXT("全场活体计数 3"), ACyberEnemySpawner::CountAliveEnemies(World, ACharacter::StaticClass()), 3);

	World->DestroyWorld(false);
	return true;
}

#endif // WITH_DEV_AUTOMATION_TESTS
