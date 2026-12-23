// Copyright 2025 Jacob Kostenick, All rights reserved.

#pragma once
#include "CoreMinimal.h"
#include "Engine/DeveloperSettingsBackedByCVars.h"
#include "Materials/MaterialInterface.h"
#include "MagicMergeSettings.generated.h"

UCLASS(BlueprintType, config=MagicMerge)
class MAGICMERGERUNTIME_API UMagicMergeSettings : public UDeveloperSettingsBackedByCVars
{
	GENERATED_BODY()

	UMagicMergeSettings(const FObjectInitializer& ObjectInitializer = FObjectInitializer::Get());

	public:
		virtual FName GetContainerName() const override { return FName("Project"); }
		virtual FName GetCategoryName() const override { return FName("Plugins"); }
		virtual FName GetSectionName() const override { return FName("Magic Merge"); }

		UMaterialInterface* GetFlattenMaterial(UObject* Outer = nullptr) const;

	protected:
		UPROPERTY(config, EditAnywhere, BlueprintReadWrite, Category = "Material")
		TSoftObjectPtr<UMaterialInterface> FlattenMaterial;

};
