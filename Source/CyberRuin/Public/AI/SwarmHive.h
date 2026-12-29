#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "SwarmHive.generated.h"

class ASwarmDrone;

DECLARE_DYNAMIC_MULTICAST_DELEGATE_OneParam(FOnSwarmDroneCleared, FVector, Location);

UENUM(BlueprintType)
enum class ESwarmState : uint8
{
	Idle,
	Engage
};

/**
 * 蜂群导演：不做导航寻路，整群 = 锚点 + 蜂群算法（Boids）+ 射线避墙 + sweep 贴墙滑动。
 * 不进 RVO——它自己就是避让算法；"蹲行可穿"由对蹲行玩家失明实现（行为层，非碰撞层）；
 * 锚点→玩家被墙挡住则整群回锚点（断视线 = 玩家的战术解）。
 * 摆放：各区主理人按密度表摆进 _Gameplay（或对应 Data Layer）。
 */
UCLASS()
class CYBERRUIN_API ASwarmHive : public AActor
{
	GENERATED_BODY()

public:
	ASwarmHive();

	virtual void BeginPlay() override;
	virtual void Tick(float DeltaSeconds) override;

	/** EMP 清组入口（道具调用），全灭并广播爆点位置给特效 */
	UFUNCTION(BlueprintCallable, Category = "蜂群")
	void ClearByEMP();

	/** 被哨兵点名：无视蹲行与断视线强制追击 AlertSeconds 秒（呼叫支援的联动入口） */
	UFUNCTION(BlueprintCallable, Category = "蜂群")
	void Alert(float AlertSeconds = 10.f);

	/** 每只无人机消灭时的爆点（粒子特效挂这里） */
	UPROPERTY(BlueprintAssignable)
	FOnSwarmDroneCleared OnCleared;

	UPROPERTY(EditAnywhere, Category = "蜂群")
	TSubclassOf<AActor> DroneClass;

	UPROPERTY(EditAnywhere, Category = "蜂群", Meta = (ClampMin = "4", ClampMax = "32"))
	int32 DroneCount = 16;

	/** 当前状态（供 UI / 调试读取） */
	UPROPERTY(BlueprintReadOnly, Category = "蜂群")
	ESwarmState CurrentState = ESwarmState::Idle;

	UPROPERTY(EditAnywhere, Category = "蜂群")
	float GuardRadius = 4000.f; // 封锁范围（12-12 用户定稿 4000：1800 出圈即折返观感"追一段就跑"）

	UPROPERTY(EditAnywhere, Category = "蜂群")
	float EngageSpeed = 1400.f; // 追玩家速度

	UPROPERTY(EditAnywhere, Category = "蜂群")
	float IdleSpeed = 600.f; // 盘旋速度

	UPROPERTY(EditAnywhere, Category = "蜂群")
	float SeparationRadius = 260.f;

	/** 无人机撞击伤害（对玩家）：12-13 削峰 5→2（每机独立 3s 冷却，见下） */
	UPROPERTY(EditAnywhere, Category = "蜂群")
	float DroneHitDamage = 2.f;

	/** 无人机撞击判定半径(cm)：机身到玩家胶囊中心。
	 * 12-13 修 300→450：转向目标在头顶 +160cm，Boids 分离把 16 只摊成水平半径 ~300+ 的转圈轨道，
	 * 300 判定窗换算水平只有 ~254——稳定轨道永远够不着 = "进场打几下然后只转圈不打" */
	UPROPERTY(EditAnywhere, Category = "蜂群")
	float DroneHitRadius = 450.f;

	/** 无人机撞击冷却(s)：每机独立。12-13 数值削峰定稿：单发 5→2 + 冷却 1→3s
	 * （原 5×16只×1s = 80/秒融化；现最坏 ~10.7/秒、典型 ~5/秒，持续被蜇但跑得掉） */
	UPROPERTY(EditAnywhere, Category = "蜂群")
	float DroneHitCooldown = 3.f;

	UPROPERTY(EditAnywhere, Category = "蜂群")
	float WallLookAhead = 160.f; // 避墙探测距离

	/** 低障碍翻越高度：障碍顶与机身的落差在此值内 → 向上翻越（箱子可翻）；超出 → 视为墙顺墙绕行。500 = 悬停 150 时约 6.5m 以下障碍都能翻（无人机会飞，测试关 400cm 演示墙也翻） */
	UPROPERTY(EditAnywhere, Category = "蜂群")
	float ClimbOverHeight = 500.f;

	/** 翻越安全裕度(cm)：改平高度 = 障碍顶 + 此值——顶住爬过顶棱再改平，防止在棱上俯冲撞回 */
	UPROPERTY(EditAnywhere, Category = "蜂群")
	float ClimbClearance = 100.f;

	UPROPERTY(EditAnywhere, Category = "蜂群")
	float HoverZ = 150.f; // 距地悬停高度

	/** 仅当玩家在绑定物资箱旁长按 E 开箱时才追击；普通怪物完全不参与物资箱联动 */
	UPROPERTY(EditAnywhere, Category = "蜂群|物资箱联动")
	bool bLootTriggeredOnly = true;

	/** 绑定的物资箱（由刷怪导演设置；空则退化为旧封锁圈逻辑） */
	UPROPERTY(EditAnywhere, Category = "蜂群|物资箱联动")
	TObjectPtr<AActor> LinkedLoot = nullptr;

	/** 玩家离绑定物资箱多近、且正在开箱时触发蜂群 */
	UPROPERTY(EditAnywhere, Category = "蜂群|物资箱联动")
	float LootTriggerRadius = 1600.f;

	/** 玩家离绑定物资箱超过此距离立即脱战回巢 */
	UPROPERTY(EditAnywhere, Category = "蜂群|物资箱联动")
	float LoseTargetRadius = 2800.f;

private:
	void SpawnDrones();
	void SteerAll(float DeltaTime, const FVector& Target, float Speed);

	UPROPERTY(Transient)
	TArray<TObjectPtr<ASwarmDrone>> Drones;

	FVector Anchor = FVector::ZeroVector;
	float AlertedUntil = -1.f;
};
