#pragma once

#include "CoreMinimal.h"
#include "BehaviorTree/BTTaskNode.h"
#include "BTTask_ShijuKeepRange.generated.h"

UCLASS()
class CHAIN_OF_FATE_API UBTTask_ShijuKeepRange : public UBTTaskNode
{
    GENERATED_BODY()

public:
    UBTTask_ShijuKeepRange();

    virtual EBTNodeResult::Type ExecuteTask(UBehaviorTreeComponent& OwnerComp, uint8* NodeMemory) override;
};