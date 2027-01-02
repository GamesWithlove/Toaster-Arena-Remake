// Copyright 2023-2025, Kibibyte, All rights reserved

#include "BAS_AsyncRunner.h"
#include "Async/Async.h"

UBAS_AsyncRunner* UBAS_AsyncRunner::RunThreadWorker(UObject* WorldContextObject, UBP_ThreadWorker* WorkerInstance)
{
    UBAS_AsyncRunner* Node = NewObject<UBAS_AsyncRunner>(WorldContextObject);
    Node->CurrentWorker = WorkerInstance;
    return Node;
}

void UBAS_AsyncRunner::Activate()
{
    if (!CurrentWorker)
    {
        SetReadyToDestroy();
        return;
    }
    StartTime = FDateTime::UtcNow();
    (new FAutoDeleteAsyncTask<BAS_WorkerTask>(this, CurrentWorker))->StartBackgroundTask();
}

void UBAS_AsyncRunner::HandleFinished()
{
    double Duration = (FDateTime::UtcNow() - StartTime).GetTotalSeconds();
    OnFinished.Broadcast(CurrentWorker, Duration);
    SetReadyToDestroy();
}

void BAS_WorkerTask::DoWork()
{
    if (UBP_ThreadWorker* StrongWorker = WorkerWeakPtr.Get())
    {
        StrongWorker->OnExecute();
    }
    TWeakObjectPtr<UBAS_AsyncRunner> LocalRunnerWeak = RunnerWeakPtr;
    AsyncTask(ENamedThreads::GameThread, [LocalRunnerWeak]()
        {
            if (LocalRunnerWeak.IsValid())
            {
                LocalRunnerWeak->HandleFinished();
            }
        });
}