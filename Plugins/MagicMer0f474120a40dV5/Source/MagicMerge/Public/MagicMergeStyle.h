// Copyright 2025 Jacob Kostenick, All rights reserved.

#pragma once

#include "CoreMinimal.h"
#include "Styling/ISlateStyle.h"
#include "Styling/SlateStyle.h"

class FMagicMergeStyle
{
	public:
	static void Initialize();
	static void Shutdown();
	static TSharedPtr<class ISlateStyle> Get();
	static FName GetStyleSetName();
	
	private:
	static TSharedPtr<class FSlateStyleSet> Style;
		
};
