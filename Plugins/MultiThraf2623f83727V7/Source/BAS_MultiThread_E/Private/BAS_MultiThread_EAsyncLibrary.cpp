// Copyright 2023-2025, Kibibyte, All rights reserved

#include "BAS_MultiThread_EAsyncLibrary.h"

UBAS_MultiThread_EAsyncLibrary* UBAS_MultiThread_EAsyncLibrary::BAS_MTE_MultiThreadNode()
{
	UBAS_MultiThread_EAsyncLibrary* LocalUBAS_MultiThread_EAsyncLibrary = NewObject<UBAS_MultiThread_EAsyncLibrary>();
	return LocalUBAS_MultiThread_EAsyncLibrary;
}

void UBAS_MultiThread_EAsyncLibrary::Activate()
{
	StartTime = FDateTime::UtcNow();
	(new FAutoDeleteAsyncTask<BAS_MTE_NonAbandonableTask>(this))->StartBackgroundTask();
}

//

BAS_MTE_NonAbandonableTask::BAS_MTE_NonAbandonableTask(UBAS_MultiThread_EAsyncLibrary* LocalUBAS_MultiThread_EAsyncLibrary)
{
	CallingObject = LocalUBAS_MultiThread_EAsyncLibrary;
}

BAS_MTE_NonAbandonableTask::~BAS_MTE_NonAbandonableTask()
{
	double Elapsed = (FDateTime::UtcNow() - CallingObject->StartTime).GetTotalMicroseconds() * pow(10, -6);
	CallingObject->OnFinished.Broadcast(Elapsed);
	CallingObject->SetReadyToDestroy();
}

void BAS_MTE_NonAbandonableTask::DoWork()
{
	CallingObject->MultiThreadTask.Broadcast(-1.0f);
}