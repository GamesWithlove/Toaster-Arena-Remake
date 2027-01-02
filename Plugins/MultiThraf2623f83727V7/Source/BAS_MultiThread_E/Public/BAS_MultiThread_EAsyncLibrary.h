// Copyright 2023-2025, Kibibyte, All rights reserved

#pragma once

#include "CoreMinimal.h"
#include "Kismet/BlueprintAsyncActionBase.h"

#include "Async/AsyncWork.h"

#include "BAS_MultiThread_EAsyncLibrary.generated.h"


DECLARE_DYNAMIC_MULTICAST_DELEGATE_OneParam(FTaskOutput, float, TimeItTook);

UCLASS()
class BAS_MULTITHREAD_E_API UBAS_MultiThread_EAsyncLibrary : public UBlueprintAsyncActionBase
{
	GENERATED_BODY()
	
public:

	UPROPERTY(BlueprintAssignable)
	FTaskOutput MultiThreadTask;

	UPROPERTY(BlueprintAssignable)
	FTaskOutput OnFinished;

	FDateTime StartTime;

	UFUNCTION(BlueprintCallable, meta = (BlueprintInternalUseOnly = "true", DisplayName = "Multi Thread Task (DEPRECATED)", DeprecatedFunction, DeprecationMessage = "This node is unsafe... use 'Run Thread Worker' instead.", Keywords = "Async Multi Thread", ToolTip = "Allows for multi threading any blueprint code"), Category = "Multi Threading")
		static UBAS_MultiThread_EAsyncLibrary* BAS_MTE_MultiThreadNode();

	virtual void Activate() override;
};

//

class BAS_MTE_NonAbandonableTask : public FNonAbandonableTask
{
public:
	BAS_MTE_NonAbandonableTask(UBAS_MultiThread_EAsyncLibrary* LocalUBAS_MultiThread_EAsyncLibrary);

	~BAS_MTE_NonAbandonableTask();

	FORCEINLINE TStatId GetStatId() const
	{
		RETURN_QUICK_DECLARE_CYCLE_STAT(BAS_MTE_NonAbandonableTask, STATGROUP_ThreadPoolAsyncTasks);
	}

	UBAS_MultiThread_EAsyncLibrary* CallingObject = nullptr;

	void DoWork();
};