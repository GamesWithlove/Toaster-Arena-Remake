// Copyright 2025 Jacob Kostenick, All rights reserved.

#pragma once

#include "CoreMinimal.h"
#include "Modules/ModuleManager.h"

class FMagicMergeModule : public IModuleInterface
{
	public:
		/** IModuleInterface implementation */
		virtual void StartupModule() override;
		virtual void ShutdownModule() override;

	protected:
		void OnPostEngineInit();
		TArray<FName> RegisteredClassLayouts;
};
