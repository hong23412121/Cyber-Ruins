#include "Player/CyberTestPlayerController.h"

#include "EnhancedInputSubsystems.h"
#include "Engine/LocalPlayer.h"
#include "InputMappingContext.h"

void ACyberTestPlayerController::BeginPlay()
{
	Super::BeginPlay();

	// 与 BP_ThirdPersonPlayerController 同款映射（键位原样），仅去掉倒计时 UI
	if (UEnhancedInputLocalPlayerSubsystem* Subsystem =
		ULocalPlayer::GetSubsystem<UEnhancedInputLocalPlayerSubsystem>(GetLocalPlayer()))
	{
		const TCHAR* Contexts[] = {
			TEXT("/Game/Input/IMC_Default.IMC_Default"),
			TEXT("/Game/Input/IMC_MouseLook.IMC_MouseLook"),
		};
		for (const TCHAR* ContextPath : Contexts)
		{
			if (UInputMappingContext* Context = LoadObject<UInputMappingContext>(nullptr, ContextPath))
			{
				Subsystem->AddMappingContext(Context, 0);
			}
		}
	}
}
