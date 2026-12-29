#include "UI/LootHoldInteractManager.h"

#include "AI/CyberAIFunctionLibrary.h"
#include "Components/ProgressBar.h"
#include "Components/TextBlock.h"
#include "Engine/Engine.h"
#include "Engine/GameViewportClient.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "GameFramework/PlayerController.h"
#include "InputCoreTypes.h"
#include "Kismet/GameplayStatics.h"
#include "Blueprint/UserWidget.h"

namespace
{
	/** 蓝图变量 CurrentFocus（BP_Player 视线交互目标） */
	AActor* GetCurrentFocus(APawn* PlayerPawn)
	{
		if (!PlayerPawn) return nullptr;
		if (const FObjectProperty* Prop = FindFProperty<FObjectProperty>(PlayerPawn->GetClass(), TEXT("CurrentFocus")))
		{
			return Cast<AActor>(Prop->GetObjectPropertyValue_InContainer(PlayerPawn));
		}
		return nullptr;
	}

	bool IsContainerSearched(const AActor* Container)
	{
		if (!Container) return true;
		if (const FBoolProperty* Prop = FindFProperty<FBoolProperty>(Container->GetClass(), TEXT("bSearched")))
		{
			return Prop->GetPropertyValue_InContainer(Container);
		}
		return false;
	}
}

ALootHoldInteractManager::ALootHoldInteractManager()
{
	PrimaryActorTick.bCanEverTick = true;
}

void ALootHoldInteractManager::BeginPlay()
{
	Super::BeginPlay();
	if (!PromptWidgetClass)
	{
		PromptWidgetClass = LoadClass<UUserWidget>(nullptr,
			TEXT("/Game/Wang/UI/WBP_LootHoldPrompt.WBP_LootHoldPrompt_C"));
	}
	CreatePromptWidget();
	UE_LOG(LogTemp, Display, TEXT("[长按开箱] 管理器启动（%.1f 秒，提示控件=%s）"),
		HoldSeconds, PromptWidgetClass ? TEXT("已加载") : TEXT("缺失"));
}

void ALootHoldInteractManager::CreatePromptWidget()
{
	APlayerController* PC = GetWorld() ? GetWorld()->GetFirstPlayerController() : nullptr;
	if (!PC || !PromptWidgetClass) return;
	PromptWidget = CreateWidget<UUserWidget>(PC, PromptWidgetClass);
	if (!PromptWidget) return;
	ProgressBar = Cast<UProgressBar>(FindObjectFast<UObject>(PromptWidget, TEXT("HoldProgress")));
	if (!ProgressBar) ProgressBar = Cast<UProgressBar>(FindObjectFast<UObject>(PromptWidget, TEXT("PryProgress")));
	PromptText = Cast<UTextBlock>(FindObjectFast<UObject>(PromptWidget, TEXT("PromptText")));
	if (!PromptText) PromptText = Cast<UTextBlock>(FindObjectFast<UObject>(PromptWidget, TEXT("CountdownText")));
	HintText = Cast<UTextBlock>(FindObjectFast<UObject>(PromptWidget, TEXT("HintText")));
	if (!HintText) HintText = Cast<UTextBlock>(FindObjectFast<UObject>(PromptWidget, TEXT("CR_PromptSub")));
	PromptWidget->AddToViewport(20);
	// WBP_LootHoldPrompt 的画布偏移以中心点为原点（左 -230 / 右 +230），放在画面下方中央
	FVector2D ViewSize(1920.f, 1080.f);
	if (GEngine && GEngine->GameViewport)
	{
		GEngine->GameViewport->GetViewportSize(ViewSize);
	}
	PromptWidget->SetPositionInViewport(FVector2D(ViewSize.X * 0.5f, ViewSize.Y * 0.74f), false);
	PromptWidget->SetVisibility(ESlateVisibility::Collapsed);
}

void ALootHoldInteractManager::UpdatePrompt(float Progress, bool bVisible, bool bHolding)
{
	if (!PromptWidget) return;
	PromptWidget->SetVisibility(bVisible ? ESlateVisibility::HitTestInvisible : ESlateVisibility::Collapsed);
	if (ProgressBar) ProgressBar->SetPercent(FMath::Clamp(Progress, 0.f, 1.f));
	if (PromptText)
	{
		PromptText->SetText(FText::FromString(bHolding ? TEXT("正在解锁物资箱…") : TEXT("按住 [E] 搜索物资箱")));
	}
	if (HintText)
	{
		HintText->SetText(FText::FromString(bHolding
			? FString::Printf(TEXT("%.1f / %.1f s  ·  松开或远离将中断"), HoldElapsed, HoldSeconds)
			: TEXT("搜索时蜂群会被吸引，保持警戒")));
	}
}

AActor* ALootHoldInteractManager::ResolveFocusContainer(APawn* PlayerPawn) const
{
	UWorld* World = GetWorld();
	if (!World || !PlayerPawn) return nullptr;
	static const FName ContainerTag(TEXT("LootContainerHold"));
	AActor* Focus = GetCurrentFocus(PlayerPawn);
	if (IsValid(Focus) && !IsContainerSearched(Focus)
		&& FVector::Dist2D(Focus->GetActorLocation(), PlayerPawn->GetActorLocation()) <= MaxInteractDistance)
	{
		const FString CName = Focus->GetClass()->GetName();
		if (CName.Contains(TEXT("LootContainer")) || CName.Contains(TEXT("LootItem")))
		{
			return Focus;
		}
	}
	// 视线未命中时的兜底：附近最近的未搜索物资箱
	AActor* Best = nullptr;
	float BestDist = MaxInteractDistance;
	for (TActorIterator<AActor> It(World); It; ++It)
	{
		AActor* A = *It;
		if (!IsValid(A) || IsContainerSearched(A)) continue;
		const FString CName = A->GetClass()->GetName();
		if (!CName.Contains(TEXT("LootContainer"))) continue;
		const float D = FVector::Dist2D(A->GetActorLocation(), PlayerPawn->GetActorLocation());
		if (D < BestDist) { BestDist = D; Best = A; }
	}
	return Best;
}

void ALootHoldInteractManager::CancelHold()
{
	if (bWasHolding && ActiveContainer.IsValid())
	{
		UCyberAIFunctionLibrary::NotifyLootSearchStopped(ActiveContainer.Get());
	}
	HoldElapsed = 0.f;
	bWasHolding = false;
}

void ALootHoldInteractManager::TriggerContainerInteract(AActor* Container, AActor* Player) const
{
	if (!IsValid(Container) || !IsValid(Player)) return;
	// 反射调用 BPI_LootInteractable.OnInteract(Interactor)，复用物资箱既有战利品结算链
	UFunction* Fn = Container->FindFunction(FName(TEXT("OnInteract")));
	if (!Fn) return;
	uint8* Buf = static_cast<uint8*>(FMemory_Alloca(Fn->ParmsSize));
	FMemory::Memzero(Buf, Fn->ParmsSize);
	for (FProperty* P = Fn->PropertyLink; P; P = P->PropertyLinkNext)
	{
		if (P->GetFName() == FName(TEXT("Interactor")) && P->IsA<FObjectProperty>())
		{
			static_cast<FObjectProperty*>(P)->SetObjectPropertyValue_InContainer(Buf, Player);
		}
	}
	Container->ProcessEvent(Fn, Buf);
}

void ALootHoldInteractManager::Tick(float DeltaSeconds)
{
	Super::Tick(DeltaSeconds);
	UWorld* World = GetWorld();
	if (!World) return;
	APlayerController* PC = World->GetFirstPlayerController();
	APawn* PlayerPawn = PC ? PC->GetPawn() : nullptr;
	AActor* Container = ResolveFocusContainer(PlayerPawn);

	if (!IsValid(Container))
	{
		CancelHold();
		ActiveContainer = nullptr;
		ActivePlayer = nullptr;
		UpdatePrompt(0.f, false, false);
		return;
	}

	if (ActiveContainer.Get() != Container)
	{
		CancelHold();
		ActiveContainer = Container;
		ActivePlayer = PlayerPawn;
	}

	const bool bHoldingE = PC && PC->IsInputKeyDown(EKeys::E);
	if (bHoldingE)
	{
		if (!bWasHolding)
		{
			bWasHolding = true;
			HoldElapsed = 0.f;
			// 仅此时通知蜂群；远离或松手立刻清除
			UCyberAIFunctionLibrary::NotifyLootSearchStarted(Container, PlayerPawn);
		}
		HoldElapsed += DeltaSeconds;
		UpdatePrompt(HoldElapsed / HoldSeconds, true, true);
		if (HoldElapsed >= HoldSeconds)
		{
			UCyberAIFunctionLibrary::NotifyLootSearchStopped(Container);
			bWasHolding = false;
			HoldElapsed = 0.f;
			TriggerContainerInteract(Container, PlayerPawn);
			ActiveContainer = nullptr;
			UpdatePrompt(0.f, false, false);
		}
	}
	else
	{
		CancelHold();
		UpdatePrompt(0.f, true, false);
	}
}
