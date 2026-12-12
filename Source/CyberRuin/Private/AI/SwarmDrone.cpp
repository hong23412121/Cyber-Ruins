#include "AI/SwarmDrone.h"

#include "Components/SkeletalMeshComponent.h"
#include "Components/SphereComponent.h"

ASwarmDrone::ASwarmDrone()
{
	PrimaryActorTick.bCanEverTick = false; // 运动全在 Hive 的 Tick 里，个体零开销

	Sphere = CreateDefaultSubobject<USphereComponent>(TEXT("Sphere"));
	Sphere->SetSphereRadius(25.f);
	Sphere->SetCollisionEnabled(ECollisionEnabled::QueryOnly); // 可被打，不推玩家
	Sphere->SetCollisionResponseToAllChannels(ECR_Ignore);
	Sphere->SetCollisionResponseToChannel(ECC_WorldStatic, ECR_Block); // sweep 防穿墙
	SetRootComponent(Sphere);

	// 骨骼网格体（陈昊天 swarm 模型 + ABP_Swarm 由 commandlet 烘焙；灰盒期曾是静态立方体）
	Mesh = CreateDefaultSubobject<USkeletalMeshComponent>(TEXT("Mesh"));
	Mesh->SetupAttachment(Sphere);
	Mesh->SetCollisionEnabled(ECollisionEnabled::NoCollision);
}
