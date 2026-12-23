// Copyright 2025 Jacob Kostenick, All rights reserved.
#pragma once

#include "CoreMinimal.h"

#include "Engine/StaticMesh.h"
#include "MaterialShared.h"
#include "Engine/MeshMerging.h"
#include "Engine/SkinnedAssetCommon.h"
#include "Exporters/FbxExportOption.h"
#include "MagicMergeEditorUtils.generated.h"

UCLASS(BlueprintType, Blueprintable, Category= "Magic Merge")
class UMagicMergeCreateMergePresetOptions : public UObject
{
	GENERATED_BODY()

	public:

	// if true, MorphData for each skeletal mesh asset will auto-generated and assigned in the preset
	// this is ONLY needed for runtime merging in a packaged game
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category= "Magic Merge")
	bool bCreateMorphData = false;

	// optional name for the generated preset asset, if empty it will be auto-generated
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category= "Magic Merge")
	FString PresetAssetName;
		
};

// this only exists because UFbxExportOption is not DDL exported -.-
UCLASS()
class UMagicMergeDummyFbxExportOption : public UFbxExportOption
{
	GENERATED_BODY()

	public:
		virtual void LoadOptions() override
		{
		}

		virtual void SaveOptions() override
		{
		}
};


class FMagicMergeEditorUtils
{
	public:
		static void MakeLodsEditable(UStaticMesh* Mesh);
		static void MakeLodsEditable(USkeletalMesh* Mesh);
};
