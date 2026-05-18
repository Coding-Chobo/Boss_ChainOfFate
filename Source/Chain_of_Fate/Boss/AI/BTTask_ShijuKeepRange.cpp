#include "BTTask_ShijuKeepRange.h"

#include "AIController.h"
#include "AITypes.h"
#include "BehaviorTree/BehaviorTreeComponent.h"
#include "BehaviorTree/BlackboardComponent.h"
#include "Navigation/PathFollowingComponent.h"
#include "../Shiju/ShijuBoss.h"
#include "../Data/ShijuBossDataAsset.h"

UBTTask_ShijuKeepRange::UBTTask_ShijuKeepRange()
{
    NodeName = TEXT("Shiju Keep Range");
}

EBTNodeResult::Type UBTTask_ShijuKeepRange::ExecuteTask(UBehaviorTreeComponent& OwnerComp, uint8* NodeMemory)
{
    AAIController* AIController = OwnerComp.GetAIOwner();
    if (!AIController)
    {
        return EBTNodeResult::Failed;
    }

    AShijuBoss* Boss = Cast<AShijuBoss>(AIController->GetPawn());
    if (!Boss)
    {
        return EBTNodeResult::Failed;
    }

    if (Boss->IsAttackInProgress())
    {
        AIController->StopMovement();
        return EBTNodeResult::Succeeded;
    }

    UBlackboardComponent* BB = OwnerComp.GetBlackboardComponent();
    if (!BB)
    {
        return EBTNodeResult::Failed;
    }

    AActor* Target = Cast<AActor>(BB->GetValueAsObject(TEXT("TargetActor")));
    if (!Target)
    {
        AIController->ClearFocus(EAIFocusPriority::Gameplay);
        return EBTNodeResult::Failed;
    }

    Boss->SetCurrentTarget(Target);

    UShijuBossDataAsset* Data = Boss->GetShijuData();
    if (!Data)
    {
        return EBTNodeResult::Failed;
    }

    const FVector BossLocation = Boss->GetActorLocation();
    const FVector TargetLocation = Target->GetActorLocation();
    const float Distance = FVector::Dist(BossLocation, TargetLocation);

    // 항상 타겟을 보도록 포커스 유지
    AIController->SetFocus(Target, EAIFocusPriority::Gameplay);

    if (Distance < Data->TooCloseRange)
    {
        FVector AwayDirection = (BossLocation - TargetLocation).GetSafeNormal();
        if (AwayDirection.IsNearlyZero())
        {
            AwayDirection = -Boss->GetActorForwardVector();
        }

        const float MoveDistance = (Data->DesiredCombatRange - Distance) + 200.f;
        const FVector DesiredLocation = BossLocation + AwayDirection * MoveDistance;

        FAIMoveRequest MoveRequest;
        MoveRequest.SetGoalLocation(DesiredLocation);
        MoveRequest.SetAcceptanceRadius(50.f);
        MoveRequest.SetUsePathfinding(true);
        MoveRequest.SetAllowPartialPath(true);
        MoveRequest.SetCanStrafe(true);

        AIController->MoveTo(MoveRequest);
        return EBTNodeResult::Succeeded;
    }

    if (Distance > Data->DesiredCombatRange)
    {
        FAIMoveRequest MoveRequest;
        MoveRequest.SetGoalActor(Target);
        MoveRequest.SetAcceptanceRadius(Data->DesiredCombatRange * 0.8f);
        MoveRequest.SetUsePathfinding(true);
        MoveRequest.SetAllowPartialPath(true);
        MoveRequest.SetCanStrafe(true);

        AIController->MoveTo(MoveRequest);
        return EBTNodeResult::Succeeded;
    }

    AIController->StopMovement();
    return EBTNodeResult::Succeeded;
}