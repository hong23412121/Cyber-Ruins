#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "LootHoldInteractManager.generated.h"

class UUserWidget;
class UProgressBar;
class UTextBlock;
class AActor;

/**
 * 物资箱长按 E 搜索管理器（12-29 用户定稿）：
 * - 靠近未搜索的物资箱显示交互提示（WBP_LootHoldPrompt）
 * - 持续按住 E 3 秒才能完成搜索；中途松开/离开/移开视线立即中断
 * - 搜索开始/结束通过 UCyberAIFunctionLibrary 通知蜂群（仅蜂群与物资箱联动）
 * - 完成后直接复用 BP_LootContainer 的 OnInteract 事件结算战利品
 */
UCLASS()
class CYBERRUIN_API ALootHoldInteractManager : public AActor
{
	GENERATED_BODY()

public:
	ALootHoldInteractManager();
	virtual void BeginPlay() override;
	virtual void Tick(float DeltaSeconds) override;

	UPROPERTY(EditAnywhere, Category = "交互")
	float HoldSeconds = 3.0f;

	UPROPERTY(EditAnywhere, Category = "交互")
	float MaxInteractDistance = 1100.f;

	UPROPERTY(EditAnywhere, Category = "交互")
	TSubclassOf<UUserWidget> PromptWidgetClass;

private:
	void CreatePromptWidget();
	void UpdatePrompt(float Progress, bool bVisible, bool bHolding);
	void CancelHold();
	AActor* ResolveFocusContainer(class APawn* PlayerPawn) const;
	void TriggerContainerInteract(AActor* Container, AActor* Player) const;

	UPROPERTY(Transient)
	TObjectPtr<UUserWidget> PromptWidget;

	UPROPERTY(Transient)
	TObjectPtr<UProgressBar> ProgressBar;

	UPROPERTY(Transient)
	TObjectPtr<UTextBlock> PromptText;

	UPROPERTY(Transient)
	TObjectPtr<UTextBlock> HintText;

	TWeakObjectPtr<AActor> ActiveContainer;
	TWeakObjectPtr<AActor> ActivePlayer;
	float HoldElapsed = 0.f;
	bool bWasHolding = false;
};
