#include "AI/CyberAttackHitAnimNotify.h"

#include "AI/CyberEnemyAIController.h"
#include "Components/SkeletalMeshComponent.h"
#include "GameFramework/Controller.h"
#include "GameFramework/Pawn.h"

void UCyberAttackHitAnimNotify::Notify(USkeletalMeshComponent* MeshComp, UAnimSequenceBase* Animation, const FAnimNotifyEventReference& EventReference)
{
	Super::Notify(MeshComp, Animation, EventReference);

	// 出招者 → 控制它的 AIC：命中/伤害/偷取钩子的结算入口都在控制器上
	APawn* OwnerPawn = MeshComp ? Cast<APawn>(MeshComp->GetOwner()) : nullptr;
	ACyberEnemyAIController* EnemyAIC = OwnerPawn ? Cast<ACyberEnemyAIController>(OwnerPawn->GetController()) : nullptr;
	if (!EnemyAIC)
	{
		UE_LOG(LogTemp, Warning, TEXT("[Attack] 攻击生效帧通知找不到怪物 AIC（%s），结算跳过"),
			*GetNameSafe(MeshComp ? MeshComp->GetOwner() : nullptr));
		return;
	}

	EnemyAIC->HandleAttackHit(HitRange, Damage, bIsAOE, AoeRadius, bIsGrab);
}
