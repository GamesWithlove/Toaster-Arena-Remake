// Copyright 2023-2025, Kibibyte, All rights reserved

#pragma once

#include "CoreMinimal.h"
#include "UObject/NoExportTypes.h"
#include "BP_ThreadWorker.generated.h"

UCLASS(Blueprintable, BlueprintType, Abstract)
class BAS_MULTITHREAD_E_API UBP_ThreadWorker : public UObject
{
    GENERATED_BODY()

public:
    UFUNCTION(BlueprintNativeEvent, Category = "Threading")
    void OnExecute();

    virtual void OnExecute_Implementation();
};