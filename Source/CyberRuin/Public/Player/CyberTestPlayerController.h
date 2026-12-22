#pragma once

#include "CoreMinimal.h"
#include "GameFramework/PlayerController.h"
#include "CyberTestPlayerController.generated.h"

/**
 * 测试关卡专用 PlayerController（12-16）：
 * 复刻 BP_ThirdPersonPlayerController 的输入映射挂载（IMC_Default + IMC_MouseLook，键位原样），
 * 但不带 WBP_Countdown 倒计时（徐的对局时限系统只在正式关卡生效，测试关卡 ~3 分钟不再被踢回主菜单）。
 * 背景：项目键位 IMC 挂在 PC 的 BeginPlay 而非角色上——BP_TestGameMode 若用引擎默认 APlayerController
 * 则无人挂 IMC = 键位全断（12-16 用户 PIE 实锤"没法操控人物"）。
 * 由 BP_TestGameMode（烘焙资产）指定；配套 Pawn=BP_ThirdPersonCharacter（无 BPI_Damageable，怪打玩家不掉血）。
 */
UCLASS()
class CYBERRUIN_API ACyberTestPlayerController : public APlayerController
{
	GENERATED_BODY()

public:
	virtual void BeginPlay() override;
};
