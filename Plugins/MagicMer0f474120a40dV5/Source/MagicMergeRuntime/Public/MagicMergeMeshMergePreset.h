// Copyright 2025 Jacob Kostenick, All rights reserved.

#pragma once
#include "CoreMinimal.h"
#include "Engine/DataAsset.h"
#include "MagicSkeletalMerger.h"

#include "MagicMergeMeshMergePreset.generated.h"

UCLASS(BlueprintType, Category="Magic Merge")
class MAGICMERGERUNTIME_API UMagicMergeMeshMergePreset : public UDataAsset
{
	GENERATED_BODY()

	public:
#if WITH_EDITOR
		static UMagicMergeMeshMergePreset* CreateAssetFromMeshes(const TArray<USkeletalMesh*>& Meshes, const bool bCreateMorphData, const FString& PresetAssetName = "");
#endif
		UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Magic Merge")
		FMagicMeshMergeParams Params;
};
