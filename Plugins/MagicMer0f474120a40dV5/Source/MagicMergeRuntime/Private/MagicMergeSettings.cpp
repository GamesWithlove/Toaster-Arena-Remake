// Copyright 2025 Jacob Kostenick, All rights reserved.
#include "MagicMergeSettings.h"

UMagicMergeSettings::UMagicMergeSettings(const FObjectInitializer& ObjectInitializer)
{
	LoadConfig();
}

UMaterialInterface* UMagicMergeSettings::GetFlattenMaterial(UObject* Outer) const
{
	UMaterialInterface* Material = FlattenMaterial.LoadSynchronous();
	if (Material)
	{
		return Material;
	}
	// backup in case config gets messed up
	Material = LoadObject<UMaterialInterface>(Outer, TEXT("/MagicMerge/M_MagicFlattenMaterial.M_MagicFlattenMaterial"));
	return Material;
}
