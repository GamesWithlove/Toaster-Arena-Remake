// Copyright 2023-2025, Kibibyte, All rights reserved

#pragma once

#include "CoreMinimal.h"
#include "Kismet/BlueprintAsyncActionBase.h"
#include "Async/AsyncWork.h"
#include "BP_ThreadWorker.h"
#include "BAS_AsyncRunner.generated.h"

DECLARE_DYNAMIC_MULTICAST_DELEGATE_TwoParams(FWorkerOutput, UBP_ThreadWorker*, WorkerInstance, float, Duration);

class UBAS_AsyncRunner;

class BAS_WorkerTask : public FNonAbandonableTask
{
public:
    TWeakObjectPtr<UBAS_AsyncRunner> RunnerWeakPtr;
    TWeakObjectPtr<UBP_ThreadWorker> WorkerWeakPtr;

    BAS_WorkerTask(UBAS_AsyncRunner* InRunner, UBP_ThreadWorker* InWorker)
        : RunnerWeakPtr(InRunner), WorkerWeakPtr(InWorker) {
    }

    FORCEINLINE TStatId GetStatId() const
    {
        RETURN_QUICK_DECLARE_CYCLE_STAT(BAS_WorkerTask, STATGROUP_ThreadPoolAsyncTasks);
    }

    void DoWork();
};

UCLASS()
class BAS_MULTITHREAD_E_API UBAS_AsyncRunner : public UBlueprintAsyncActionBase
{
    GENERATED_BODY()

public:
    UPROPERTY(BlueprintAssignable)
    FWorkerOutput OnFinished;

    UPROPERTY()
    UBP_ThreadWorker* CurrentWorker;

    FDateTime StartTime;

    UFUNCTION(BlueprintCallable, meta = (BlueprintInternalUseOnly = "true", WorldContext = "WorldContextObject", UnsafeDuringActorConstruction = "true", DisplayName = "Run Thread Worker"), Category = "Threading")
    static UBAS_AsyncRunner* RunThreadWorker(UObject* WorldContextObject, UBP_ThreadWorker* WorkerInstance);


    virtual void Activate() override;
    void HandleFinished();
};