// Copyright 2025 Jacob Kostenick, All rights reserved.
#include "MagicSectionMergeOptions.h"
#include "MagicSectionMergeLibrary.h"

inline static bool SortAlphabetically(const FString& String1, const FString& String2)
{
	return String1 < String2;
}
TArray<FString> IMagicMergeMeshSectionMergeOptionsInterface::GetSectionOptionsImpl(const TArray<FString>& CurrentSelected, const int32 LodIdx, bool bAllowClothSections /*= false*/)
{
	TArray<FString> Ret;
#if WITH_EDITOR && WITH_EDITORONLY_DATA
	if (!AllSectionNames.Contains(LodIdx))
	{
		TArray<FString>& Names = AllSectionNames.Add(LodIdx);
		const UStreamableRenderAsset* Static = StaticMesh.Get();
		const UStreamableRenderAsset* Skel = SkeletalMesh.Get();
		if (Skel || Static)
		{
			Names = FMagicMeshSectionMergerLibrary::GetSectionNames(Static ? Static : Skel, LodIdx, bAllowClothSections);
		}
	}


	for (const FString Name : AllSectionNames[LodIdx])
	{
		if (!CurrentSelected.Contains(Name))
		{
			Ret.Add(Name);
		}
	}
	Ret.Sort(SortAlphabetically);
#endif
	return Ret;
}

TArray<FString> UMagicMergeMeshSectionMergeOptions_Textures::GetAvailableMaterialSelectionOptions(int32 LodIdx)
{
	TArray<FString> CurrentSelection;
	if (const auto Conf = LodMergeConfigs.Find(FString::FromInt(LodIdx)))
	{
		if (Conf != nullptr && (*Conf) != nullptr)
		{
			for(const FMagicMergeTextureArray& Sec : (*Conf)->Sections)
			{
				CurrentSelection.Add(Sec.SectionName);
			}
		}
	}
	return GetSectionOptionsImpl(CurrentSelection, LodIdx);
}

TArray<FString> UMagicMergeMeshSectionMergeOptions_BakedMaterials::GetAvailableMaterialSelectionOptions(int32 LodIdx)
{
	TArray<FString> CurrentSelection;
	if (const auto Conf = LodMergeConfigs.Find(FString::FromInt(LodIdx)))
	{
		if (Conf != nullptr && (*Conf) != nullptr)
		{
			CurrentSelection = (*Conf)->Sections;
		}
	}
	return GetSectionOptionsImpl(CurrentSelection, LodIdx);
}
