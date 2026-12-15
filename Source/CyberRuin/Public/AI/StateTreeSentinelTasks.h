#pragma once

#include "CoreMinimal.h"
#include "Tasks/StateTreeAITask.h"
#include "StateTreeSentinelTasks.generated.h"

class AAIController;
class AActor;

/** 取巡逻点任务的实例数据 */
USTRUCT()
struct CYBERRUIN_API FStateTreeGetPatrolPointTaskInstanceData
{
	GENERATED_BODY()

	/** 由 AI Schema 自动绑定的上下文（同引擎 MoveTo 任务） */
	UPROPERTY(EditAnywhere, Category = "Context")
	TObjectPtr<AAIController> AIController = nullptr;

	/** 输出：当前巡逻点（属性绑定喂给移动任务） */
	UPROPERTY(EditAnywhere, Category = "Output")
	TObjectPtr<AActor> OutPoint = nullptr;
};

/**
 * 取巡逻点（方案 §五）：从怪的 PatrolRouteComponent 拿当前巡逻点写到输出，
 * 同时推进索引——不可达的坏点会在下一轮被自动跳过（巡逻自愈）。
 */
USTRUCT(Meta = (DisplayName = "取巡逻点 (Get Patrol Point)", Category = "AI|Patrol"))
struct CYBERRUIN_API FStateTreeGetPatrolPointTask : public FStateTreeAITaskBase
{
	GENERATED_BODY()

	using FInstanceDataType = FStateTreeGetPatrolPointTaskInstanceData;

	FStateTreeGetPatrolPointTask();

	virtual const UStruct* GetInstanceDataType() const override { return FInstanceDataType::StaticStruct(); }

	virtual EStateTreeRunStatus EnterState(FStateTreeExecutionContext& Context, const FStateTreeTransitionResult& Transition) const override;
};

/** 巡逻移动任务的实例数据 */
USTRUCT()
struct CYBERRUIN_API FStateTreePatrolMoveTaskInstanceData
{
	GENERATED_BODY()

	/** 由 AI Schema 自动绑定的上下文 */
	UPROPERTY(EditAnywhere, Category = "Context")
	TObjectPtr<AAIController> AIController = nullptr;

	/** 到达判定半径(cm) */
	UPROPERTY(EditAnywhere, Category = "Parameter")
	float AcceptanceRadius = 60.f;

	/** 巡逻移速(cm/s)：12-13 用户定稿——巡逻要慢"像漫无目的"，追击保持原速；
	 * 进巡逻态降速，ExitState 恢复原速 */
	UPROPERTY(EditAnywhere, Category = "Parameter")
	float PatrolSpeed = 400.f;

	/** 运行期：进状态前的原移速（ExitState 恢复用） */
	UPROPERTY(Transient)
	float OriginalSpeed = 0.f;

	/** 运行期：上次请求是否 AlreadyAtGoal（已站在点旁，单点路线常态）——已到位不再每帧换点重发 */
	UPROPERTY(Transient)
	bool bLastRequestAtGoal = false;
};

/**
 * 巡逻移动（方案 §五）：任务内自循环——到达或走不通时自动取下一个巡逻点继续走，
 * 永不完成（状态保持 Running，只被事件/卡死转换切走）。坏点自动跳过，巡逻自愈。
 * 自包含零绑定：不依赖跨状态属性绑定。
 */
USTRUCT(Meta = (DisplayName = "巡逻移动 (Patrol Move)", Category = "AI|Patrol"))
struct CYBERRUIN_API FStateTreePatrolMoveTask : public FStateTreeAITaskBase
{
	GENERATED_BODY()

	using FInstanceDataType = FStateTreePatrolMoveTaskInstanceData;

	FStateTreePatrolMoveTask();

	virtual const UStruct* GetInstanceDataType() const override { return FInstanceDataType::StaticStruct(); }

	virtual EStateTreeRunStatus EnterState(FStateTreeExecutionContext& Context, const FStateTreeTransitionResult& Transition) const override;
	virtual EStateTreeRunStatus Tick(FStateTreeExecutionContext& Context, const float DeltaTime) const override;
	virtual void ExitState(FStateTreeExecutionContext& Context, const FStateTreeTransitionResult& Transition) const override;
};

/** 追击目标任务的实例数据 */
USTRUCT()
struct CYBERRUIN_API FStateTreeChaseTargetTaskInstanceData
{
	GENERATED_BODY()

	/** 由 AI Schema 自动绑定的上下文 */
	UPROPERTY(EditAnywhere, Category = "Context")
	TObjectPtr<AAIController> AIController = nullptr;

	/** 到达判定半径(cm) */
	UPROPERTY(EditAnywhere, Category = "Parameter")
	float AcceptanceRadius = 120.f;

	/** 追击移速(cm/s)：>0 = 追击期提速（进状态改 MaxWalkSpeed，ExitState 恢复原速）；
	 * 0 = 不改用 Pawn 默认。12-13 掠食者定稿：基础 840 追不上玩家 2400，追击期冲刺 3000 */
	UPROPERTY(EditAnywhere, Category = "Parameter")
	float ChaseSpeed = 0.f;

	/** 站定面向目标（12-13 审计官专属，默认关）：追停圈内站着不动时持续 SetFocus 盯目标，
	 * 防朝向冻结导致目标正常走位滑出感知锥 = "人就在眼前却丢失"；移动中清面向防倒退走。
	 * 其他怪不开——用户定稿：其余怪行为已验证无此毛病，保持原样 */
	UPROPERTY(EditAnywhere, Category = "Parameter")
	bool bFaceTargetWhileStanding = false;

	/** 运行期：进状态前的原移速（ExitState 恢复用） */
	UPROPERTY(Transient)
	float OriginalSpeed = 0.f;

	/** 运行期：当前正在追的目标（换了目标自动重新寻路） */
	UPROPERTY(Transient)
	TObjectPtr<AActor> LastTarget = nullptr;

	/** 运行期：上次直线请求发出的目标点（悬浮怪 MoveToLocation 是固定点不追踪目标，
	 * 目标挪动超阈值须重发，否则"玩家移动时不追、停下才追"） */
	UPROPERTY(Transient)
	FVector LastRequestedGoal = FVector::ZeroVector;

	/** 运行期：上次请求是否 AlreadyAtGoal（已停进追停半径）——已到位不再每帧重发刷日志 */
	UPROPERTY(Transient)
	bool bLastRequestAtGoal = false;

	/** 运行期：寻路连续失败累计秒数——超阈值放弃追击（目标在导航网格外时 AntiStuck 救不了，
	 * 它只认 Moving 状态；不清零会"不追不打不回家"变雕像，12-13 日志实锤） */
	UPROPERTY(Transient)
	float PathFailSeconds = 0.f;

	/** 运行期：上次请求是否寻路失败——失败重发按 0.25s 节流（放弃窗口内不再每帧刷百行日志） */
	UPROPERTY(Transient)
	bool bLastRequestFailed = false;

	/** 运行期：上次失败重发时刻（节流用） */
	UPROPERTY(Transient)
	float LastFailRetryTime = -1.f;
};

/**
 * 追击目标（方案 §五）：直接读 AIC 的 CurrentTarget（感知写入，见 ACyberEnemyAIController），
 * 目标变化或走完/走不通时自动重新寻路。目标丢失返回 Failed（由转换兜回巡逻）。
 * 自包含零绑定。
 */
USTRUCT(Meta = (DisplayName = "追击目标 (Chase Target)", Category = "AI|Patrol"))
struct CYBERRUIN_API FStateTreeChaseTargetTask : public FStateTreeAITaskBase
{
	GENERATED_BODY()

	using FInstanceDataType = FStateTreeChaseTargetTaskInstanceData;

	FStateTreeChaseTargetTask();

	virtual const UStruct* GetInstanceDataType() const override { return FInstanceDataType::StaticStruct(); }

	virtual EStateTreeRunStatus EnterState(FStateTreeExecutionContext& Context, const FStateTreeTransitionResult& Transition) const override;
	virtual EStateTreeRunStatus Tick(FStateTreeExecutionContext& Context, const float DeltaTime) const override;
	virtual void ExitState(FStateTreeExecutionContext& Context, const FStateTreeTransitionResult& Transition) const override;
};

/** 解卡挪窝任务的实例数据 */
USTRUCT()
struct CYBERRUIN_API FStateTreeWarpUnstuckTaskInstanceData
{
	GENERATED_BODY()

	/** 由 AI Schema 自动绑定的上下文 */
	UPROPERTY(EditAnywhere, Category = "Context")
	TObjectPtr<AAIController> AIController = nullptr;

	/** 搜索半径(cm)：掠食者/审计官用小半径防大位移穿帮 */
	UPROPERTY(EditAnywhere, Category = "Parameter")
	float SearchRadius = 200.f;
};

/**
 * 解卡挪窝（方案 §四）：调 WarpToNearestNavigable 把怪挪回最近的导航网格点。
 * 挪窝失败返回 Running：停留本状态下一 tick 再试，不大位移穿帮。
 */
USTRUCT(Meta = (DisplayName = "解卡挪窝 (Warp Unstuck)", Category = "AI|Patrol"))
struct CYBERRUIN_API FStateTreeWarpUnstuckTask : public FStateTreeAITaskBase
{
	GENERATED_BODY()

	using FInstanceDataType = FStateTreeWarpUnstuckTaskInstanceData;

	FStateTreeWarpUnstuckTask();

	virtual const UStruct* GetInstanceDataType() const override { return FInstanceDataType::StaticStruct(); }

	virtual EStateTreeRunStatus EnterState(FStateTreeExecutionContext& Context, const FStateTreeTransitionResult& Transition) const override;
};

/** 待机任务的实例数据 */
USTRUCT()
struct CYBERRUIN_API FStateTreeIdleTaskInstanceData
{
	GENERATED_BODY()

	/** 由 AI Schema 自动绑定的上下文 */
	UPROPERTY(EditAnywhere, Category = "Context")
	TObjectPtr<AAIController> AIController = nullptr;

	/** 原地扫描角速度(度/秒)：0 = 完全站桩不转 */
	UPROPERTY(EditAnywhere, Category = "Parameter")
	float ScanDegreesPerSecond = 60.f;

	/** 左右张望模式（12-13 审计官定稿，默认关=360° 连续转）：来回扫 ±OscillateSweepDegrees，
	 * 哨兵站岗式张望，不再雷达式空转 */
	UPROPERTY(EditAnywhere, Category = "Parameter")
	bool bOscillateScan = false;

	/** 张望幅度(度)：左右各转此角度后折返 */
	UPROPERTY(EditAnywhere, Category = "Parameter")
	float OscillateSweepDegrees = 90.f;

	/** 运行期：已扫角度（正=右，负=左） */
	UPROPERTY(Transient)
	float ScanAccum = 0.f;

	/** 运行期：扫描方向（1=右 -1=左，折返回收） */
	UPROPERTY(Transient)
	float ScanDirection = 1.f;
};

/**
 * 原地待机：停移动、原地慢速扫描（等视野锥扫到目标），保持 Running 等事件转换切走。
 * 审计官移动桩的"索敌待机"态用（§九：审计官行为不进 StateTree，此处仅测试其感知→移动链路）。
 */
USTRUCT(Meta = (DisplayName = "待机 (Idle)", Category = "AI|Common"))
struct CYBERRUIN_API FStateTreeIdleTask : public FStateTreeAITaskBase
{
	GENERATED_BODY()

	using FInstanceDataType = FStateTreeIdleTaskInstanceData;

	FStateTreeIdleTask();

	virtual const UStruct* GetInstanceDataType() const override { return FInstanceDataType::StaticStruct(); }

	virtual EStateTreeRunStatus EnterState(FStateTreeExecutionContext& Context, const FStateTreeTransitionResult& Transition) const override;
	virtual EStateTreeRunStatus Tick(FStateTreeExecutionContext& Context, const float DeltaTime) const override;
};

/** 近战挥击任务的实例数据 */
USTRUCT()
struct CYBERRUIN_API FStateTreeMeleeAttackTaskInstanceData
{
	GENERATED_BODY()

	/** 由 AI Schema 自动绑定的上下文 */
	UPROPERTY(EditAnywhere, Category = "Context")
	TObjectPtr<AAIController> AIController = nullptr;

	/** 命中判定距离(cm)：出招瞬间目标不超出此距离才算命中（主角方距离击中判定的怪侧来源） */
	UPROPERTY(EditAnywhere, Category = "Parameter")
	float HitRange = 500.f;

	/** 单次命中伤害（对玩家）：玩家基准 100 血 + 100 盾——哨兵 12/刀，审计官在资产里设 20 */
	UPROPERTY(EditAnywhere, Category = "Parameter")
	int32 Damage = 12;

	/** 出招延迟(s)：进入攻击后隔多久做命中判定（对上动画打击点） */
	UPROPERTY(EditAnywhere, Category = "Parameter")
	float StrikeDelay = 0.35f;

	/** 弹道可视化（12-12 哨兵激光远程）：出招判定时画眼睛→目标弹道线，命中红/落空黄 */
	UPROPERTY(EditAnywhere, Category = "Parameter")
	bool bShowTracer = false;

	/** 运行期：是否已做过命中判定 */
	UPROPERTY(Transient)
	bool bStruck = false;

	/** 运行期：命中判定倒计时 */
	UPROPERTY(Transient)
	float StrikeTimer = 0.f;
};

/**
 * 近战挥击（方案 §五 哨兵攻击 / §九 审计官攻击）：贴身出招——停移动、面向目标、
 * 播主行动动画（PlayPrimaryAction，播完 AIC Tick 自动恢复跑动）；StrikeDelay 后按 HitRange 做距离
 * 命中判定（命中只打日志，玩家侧受伤由主角组接）；动作播完 Succeeded 回追击。
 * 出招时写 AIC->LastAttackTime（追击→攻击的 AttackReady 冷却条件读它，冷却内不再进攻击态）。
 */
USTRUCT(Meta = (DisplayName = "近战挥击 (Melee Attack)", Category = "AI|Combat"))
struct CYBERRUIN_API FStateTreeMeleeAttackTask : public FStateTreeAITaskBase
{
	GENERATED_BODY()

	using FInstanceDataType = FStateTreeMeleeAttackTaskInstanceData;

	FStateTreeMeleeAttackTask();

	virtual const UStruct* GetInstanceDataType() const override { return FInstanceDataType::StaticStruct(); }

	virtual EStateTreeRunStatus EnterState(FStateTreeExecutionContext& Context, const FStateTreeTransitionResult& Transition) const override;
	virtual EStateTreeRunStatus Tick(FStateTreeExecutionContext& Context, const float DeltaTime) const override;
};
