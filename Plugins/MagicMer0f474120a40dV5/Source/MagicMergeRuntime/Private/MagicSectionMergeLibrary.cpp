// Copyright 2025 Jacob Kostenick, All rights reserved.
#if WITH_EDITOR && WITH_EDITORONLY_DATA
#include "MagicSectionMergeLibrary.h"
#include "AssetToolsModule.h"
#include "ClothingAssetBase.h"
#include "ContentBrowserModule.h"
#include "Engine/MeshMerging.h"
#include "MaterialOptions.h"
#include "IMaterialBakingModule.h"
#include "Misc/PackageName.h"
#include "MaterialUtilities.h"
#include "Materials/MaterialInstanceConstant.h"
#include "UObject/UObjectBaseUtility.h"
#include "UObject/Package.h"
#include "Materials/Material.h"
#include "Modules/ModuleManager.h"
#include "MeshMergeData.h"
#include "Engine/StaticMesh.h"
#include "MeshUtilities.h"
#include "ImageUtils.h"
#include "MeshMergeDataTracker.h"
#include "MeshMergeHelpers.h"
#include "MaterialBakingStructures.h"
#include "Async/ParallelFor.h"
#include "IContentBrowserSingleton.h"
#include "MaterialBakingHelpers.h"
#include "MaterialDomain.h"
#include "RawMesh.h"
#include "StaticMeshAttributes.h"
#include "StaticMeshOperations.h"
#include "SkinnedAssetCompiler.h"
#include "StaticMeshCompiler.h"
#include "TexturePaintHelpers.h"
#include "Async/Future.h"
#include "Async/Async.h"
#include "Engine/TextureRenderTarget2D.h"
#include "Kismet/KismetRenderingLibrary.h"
#include "Rendering/SkeletalMeshModel.h"
#include "FileHelpers.h"
#include "MagicMergeSettings.h"
#include "PackageTools.h"
#include "TextureReferenceResolver.h"
#include "UDIMUtilities.h"
#include "AssetRegistry/AssetRegistryModule.h"
#include "Factories/TextureFactory.h"
#include "Rendering/SkeletalMeshRenderData.h"
#if ENGINE_MINOR_VERSION > 4
#include "MeshMerge/MeshMergingSettings.h"
#endif
#define LOCTEXT_NAMESPACE "MagicSectionMerger"

DEFINE_LOG_CATEGORY(LogMagicSectionMerge);

struct FSectionAndLodIndex
{
	FSectionAndLodIndex(int32 InLODIndex, int32 InSectionIndex)
		: LODIndex(InLODIndex)
		  , SectionIndex(InSectionIndex)
	{
	}

	int32 LODIndex;
	int32 SectionIndex;
};

FString MaterialPropToString(EMaterialProperty PropName)
{
	const UEnum* Enum = StaticEnum<EMaterialProperty>();
	FName Name = Enum->GetNameByValue(PropName);
	FString TrimmedName = Name.ToString();
	TrimmedName.RemoveFromStart(TEXT("MP_"), ESearchCase::CaseSensitive);
	return TrimmedName;
}

void DeleteStaticMaterialSlot(UStaticMesh* StaticMesh, int32 MaterialIndex)
{
	StaticMesh->GetStaticMaterials().RemoveAt(MaterialIndex);

	//Fix the section info, the FMeshDescription use FName to retrieve the indexes when we build so no need to fix it
	for (int32 LodIndex = 0; LodIndex < StaticMesh->GetNumLODs(); ++LodIndex)
	{
		for (int32 SectionIndex = 0; SectionIndex < StaticMesh->GetNumSections(LodIndex); ++SectionIndex)
		{
			if (StaticMesh->GetSectionInfoMap().IsValidSection(LodIndex, SectionIndex))
			{
				FMeshSectionInfo SectionInfo = StaticMesh->GetSectionInfoMap().Get(LodIndex, SectionIndex);
				if (SectionInfo.MaterialIndex > MaterialIndex)
				{
					SectionInfo.MaterialIndex -= 1;
					StaticMesh->GetSectionInfoMap().Set(LodIndex, SectionIndex, SectionInfo);
				}
			}
		}
	}
}

// FPersonaMeshDetails::OnDeleteMaterialSlot
void DeleteSkeletalMaterialSlot(USkeletalMesh* Mesh, int32 MaterialIndex)
{
	{
		Mesh->GetMaterials().RemoveAt(MaterialIndex);
		FSkeletalMeshModel* Model = Mesh->GetImportedModel();

		const int32 NumLODInfos = Mesh->GetLODNum();

		//When we delete a material slot we need to fix all MaterialIndex after the deleted index
		for (int32 LODInfoIdx = 0; LODInfoIdx < NumLODInfos; LODInfoIdx++)
		{
			TArray<int32>& LODMaterialMap = Mesh->GetLODInfo(LODInfoIdx)->LODMaterialMap;
			for (int32 SectionIndex = 0; SectionIndex < Model->LODModels[LODInfoIdx].Sections.Num(); ++SectionIndex)
			{
				int32 SectionMaterialIndex = Model->LODModels[LODInfoIdx].Sections[SectionIndex].MaterialIndex;
				if (LODMaterialMap.IsValidIndex(SectionIndex) && LODMaterialMap[SectionIndex] != INDEX_NONE)
				{
					SectionMaterialIndex = LODMaterialMap[SectionIndex];
				}
				if (SectionMaterialIndex > MaterialIndex)
				{
					SectionMaterialIndex--;
				}
				if (SectionMaterialIndex != Model->LODModels[LODInfoIdx].Sections[SectionIndex].MaterialIndex)
				{
					while (!LODMaterialMap.IsValidIndex(SectionIndex))
					{
						LODMaterialMap.Add(INDEX_NONE);
					}
					LODMaterialMap[SectionIndex] = SectionMaterialIndex;
				}
			}
		}
	}
}

// material slot index -> sections using the slot
TMap<int32, TArray<FSectionAndLodIndex>> GetMaterialUsedMap(UStreamableRenderAsset* Mesh)
{
	// material slot index -> sections using the slot
	TMap<int32, TArray<FSectionAndLodIndex>> Ret;

	if (USkeletalMesh* SkelMesh = Cast<USkeletalMesh>(Mesh))
	{
		// from FPersonaMeshDetails::OnMaterialListDirty
		auto GetMaterialIndex = [SkelMesh](int32 LODIndex, int32 SectionIndex)
		{
			check(LODIndex < SkelMesh->GetLODNum());
			if (SkelMesh->IsCompiling())
			{
				return 0;
			}

			FSkeletalMeshModel* ImportedResource = SkelMesh->GetImportedModel();
			check(ImportedResource && ImportedResource->LODModels.IsValidIndex(LODIndex));
			const int32 MaterialIndex = ImportedResource->LODModels[LODIndex].Sections[SectionIndex].MaterialIndex;
			FSkeletalMeshLODInfo& Info = *(SkelMesh->GetLODInfo(LODIndex));
			if (Info.LODMaterialMap.IsValidIndex(SectionIndex) && SkelMesh->GetMaterials().IsValidIndex(Info.LODMaterialMap[SectionIndex]))
			{
				return Info.LODMaterialMap[SectionIndex];
			}
			return MaterialIndex;
		};

		const int32 MaterialCount = SkelMesh->GetMaterials().Num();
		for (int32 MaterialIndex = 0; MaterialIndex < MaterialCount; ++MaterialIndex)
		{
			TArray<FSectionAndLodIndex> SectionLocalizers;
			FSkeletalMeshModel* ImportedResource = SkelMesh->GetImportedModel();
			check(ImportedResource);
			for (int32 LODIndex = 0; LODIndex < ImportedResource->LODModels.Num(); ++LODIndex)
			{
				FSkeletalMeshLODInfo& Info = *(SkelMesh->GetLODInfo(LODIndex));

				for (int32 SectionIndex = 0; SectionIndex < ImportedResource->LODModels[LODIndex].Sections.Num(); ++SectionIndex)
				{
					if (GetMaterialIndex(LODIndex, SectionIndex) == MaterialIndex)
					{
						SectionLocalizers.Add(FSectionAndLodIndex(LODIndex, SectionIndex));
					}
				}
			}
			Ret.Add(MaterialIndex, SectionLocalizers);
		}
	}
	else
	{
		// from FMeshMaterialsLayout::OnMaterialListDirty
		UStaticMesh* StaticMesh = CastChecked<UStaticMesh>(Mesh);
		for (int32 MaterialIndex = 0; MaterialIndex < StaticMesh->GetStaticMaterials().Num(); ++MaterialIndex)
		{
			TArray<FSectionAndLodIndex> SectionLocalizers;
			for (int32 LODIndex = 0; LODIndex < StaticMesh->GetNumLODs(); ++LODIndex)
			{
				for (int32 SectionIndex = 0; SectionIndex < StaticMesh->GetNumSections(LODIndex); ++SectionIndex)
				{
					FMeshSectionInfo Info = StaticMesh->GetSectionInfoMap().Get(LODIndex, SectionIndex);

					if (Info.MaterialIndex == MaterialIndex)
					{
						SectionLocalizers.Add(FSectionAndLodIndex(LODIndex, SectionIndex));
					}
				}
			}
			Ret.Add(MaterialIndex, SectionLocalizers);
		}
	}

	return Ret;
}

bool RemoveUnusedMaterials(UStreamableRenderAsset* Mesh)
{
	// TODO, could i just use FLODUtilities::RemoveUnusedMaterialSlot ?
	TMap<int32, TArray<FSectionAndLodIndex>> MaterialUsedMap = GetMaterialUsedMap(Mesh);
	const bool bSkeletal = Mesh->IsA(USkeletalMesh::StaticClass());

	auto IsMaterialUsed = [&](int32 CheckIdx)
	{
		bool bMaterialIsUsed = false;
		if (MaterialUsedMap.Contains(CheckIdx))
		{
			bMaterialIsUsed = MaterialUsedMap.Find(CheckIdx)->Num() > 0;
		}
		return bMaterialIsUsed;
	};

	int32 MaterialIndex = 0;
	const int32 NumMaterialsToCheck = MaterialUsedMap.Num();
	int32 NumRemoved = 0;
	while (MaterialIndex < NumMaterialsToCheck)
	{
		if (!MaterialUsedMap.Contains(MaterialIndex))
		{
			MaterialIndex++;
			continue;
		}
		const bool bUsed = IsMaterialUsed(MaterialIndex);
		if (!bUsed)
		{
			if (bSkeletal)
			{
				DeleteSkeletalMaterialSlot(CastChecked<USkeletalMesh>(Mesh), MaterialIndex - NumRemoved);
				NumRemoved++;
			}
			else
			{
				DeleteStaticMaterialSlot(CastChecked<UStaticMesh>(Mesh), MaterialIndex - NumRemoved);
				NumRemoved++;
			}
			MaterialUsedMap.Remove(MaterialIndex);
			MaterialIndex = 0;
		}
		else
		{
			MaterialIndex++;
		}
	}
	return NumRemoved > 0;
}

// keep identical to: FMeshSectionSettingsLayout::OnSectionChanged
void RemapStaticSection(UStaticMesh* StaticMesh, int32 LODIndex, int32 SectionIndex, int32 NewMaterialSlotIndex, FName NewMaterialSlotName)
{
	check(StaticMesh->GetStaticMaterials().IsValidIndex(NewMaterialSlotIndex));

	int32 NewStaticMaterialIndex = INDEX_NONE;
	for (int StaticMaterialIndex = 0; StaticMaterialIndex < StaticMesh->GetStaticMaterials().Num(); ++StaticMaterialIndex)
	{
		if (NewMaterialSlotIndex == StaticMaterialIndex && StaticMesh->GetStaticMaterials()[StaticMaterialIndex].MaterialSlotName == NewMaterialSlotName)
		{
			NewStaticMaterialIndex = StaticMaterialIndex;
			break;
		}
	}
	check(NewStaticMaterialIndex != INDEX_NONE);
	check(StaticMesh->GetRenderData());
	FStaticMeshRenderData* RenderData = StaticMesh->GetRenderData();
	if (RenderData && RenderData->LODResources.IsValidIndex(LODIndex))
	{
		FStaticMeshLODResources& LOD = RenderData->LODResources[LODIndex];
		if (LOD.Sections.IsValidIndex(SectionIndex))
		{
			FMeshSectionInfo Info = StaticMesh->GetSectionInfoMap().Get(LODIndex, SectionIndex);
			int32 CancelOldValue = Info.MaterialIndex;
			Info.MaterialIndex = NewStaticMaterialIndex;
			StaticMesh->GetSectionInfoMap().Set(LODIndex, SectionIndex, Info);
		}
	}
}

// keep identical to: FPersonaMeshDetails::OnSectionChanged
void RemapSkelSection(USkeletalMesh* Mesh, int32 LODIndex, int32 SectionIndex, int32 NewMaterialSlotIndex, FName NewMaterialSlotName)
{
	if (Mesh)
	{
		check(!Mesh->IsCompiling());
		FSkeletalMeshModel* ImportedResource = Mesh->GetImportedModel();
		check(ImportedResource && ImportedResource->LODModels.IsValidIndex(LODIndex));
		const int32 TotalSectionCount = ImportedResource->LODModels[LODIndex].Sections.Num();

		check(TotalSectionCount > SectionIndex);

		FString NewMaterialSlotNameString = NewMaterialSlotName.ToString();
		NewMaterialSlotNameString.RemoveFromEnd(" (Default)", ESearchCase::CaseSensitive);
		FName CleanNewMaterialSlotName(*NewMaterialSlotNameString);

		int32 NewSkeletalMaterialIndex = INDEX_NONE;
		FName NewImportedMaterialSlotName = NAME_None;
		const TArray<FSkeletalMaterial>& MeshMaterials = Mesh->GetMaterials();
		for (int SkeletalMaterialIndex = 0; SkeletalMaterialIndex < MeshMaterials.Num(); ++SkeletalMaterialIndex)
		{
			if (NewMaterialSlotIndex == SkeletalMaterialIndex && MeshMaterials[SkeletalMaterialIndex].MaterialSlotName == CleanNewMaterialSlotName)
			{
				NewSkeletalMaterialIndex = SkeletalMaterialIndex;
				NewImportedMaterialSlotName = MeshMaterials[SkeletalMaterialIndex].ImportedMaterialSlotName;
				break;
			}
		}

		check(NewSkeletalMaterialIndex != INDEX_NONE);

		{
			int32 NumSections = ImportedResource->LODModels[LODIndex].Sections.Num();
			FSkeletalMeshLODInfo& Info = *(Mesh->GetLODInfo(LODIndex));

			auto SetLODMaterialMapValue = [&LODIndex, &Info, &ImportedResource](int32 InSectionIndex, int32 OverrideMaterialIndex)
			{
				if (ImportedResource->LODModels[LODIndex].Sections[InSectionIndex].MaterialIndex == OverrideMaterialIndex)
				{
					if (Info.LODMaterialMap.IsValidIndex(InSectionIndex))
					{
						Info.LODMaterialMap[InSectionIndex] = INDEX_NONE;
					}
				}
				else
				{
					while (Info.LODMaterialMap.Num() <= InSectionIndex)
					{
						Info.LODMaterialMap.Add(INDEX_NONE);
					}
					check(InSectionIndex < Info.LODMaterialMap.Num());
					Info.LODMaterialMap[InSectionIndex] = OverrideMaterialIndex;
				}
			};

			SetLODMaterialMapValue(SectionIndex, NewSkeletalMaterialIndex);
			//Set the chunked section 
			for (int32 SectionIdx = SectionIndex + 1; SectionIdx < NumSections; SectionIdx++)
			{
				if (ImportedResource->LODModels[LODIndex].Sections[SectionIdx].ChunkedParentSectionIndex == SectionIndex)
				{
					SetLODMaterialMapValue(SectionIdx, NewSkeletalMaterialIndex);
				}
				else
				{
					//Chunked section are contiguous
					break;
				}
			}
		}
	}
}

// FPersonaMeshDetails::OnClothingSelectionChanged
void RemapClothAsset(USkeletalMesh* Mesh, UClothingAssetBase* ClothingAsset, int32 InLodIdx, int32 InSectionIdx)
{
	FSkeletalMeshLODModel& LODModel = Mesh->GetImportedModel()->LODModels[InLodIdx];
	const FSkelMeshSection& Section = LODModel.Sections[InSectionIdx];
	{
		FScopedSkeletalMeshPostEditChange ScopedPostEditChange(Mesh);
		// FScopedTransaction Transaction(LOCTEXT("PersonaOnSectionClothChangedTransaction", "Persona editor: Section cloth changed"));
		Mesh->Modify();

		FSkelMeshSourceSectionUserData& OriginalSectionData = LODModel.UserSectionsData.FindOrAdd(Section.OriginalDataSectionIndex);
		auto ClearOriginalSectionUserData = [&OriginalSectionData]()
		{
			OriginalSectionData.CorrespondClothAssetIndex = INDEX_NONE;
			OriginalSectionData.ClothingData.AssetGuid = FGuid();
			OriginalSectionData.ClothingData.AssetLodIndex = INDEX_NONE;
		};
		if (ClothingAsset)
		{
			ClothingAsset->Modify();

			// Look for a currently bound asset an unbind it if necessary first
			if (UClothingAssetBase* CurrentAsset = Mesh->GetSectionClothingAsset(InLodIdx, InSectionIdx))
			{
				CurrentAsset->Modify();
				CurrentAsset->UnbindFromSkeletalMesh(Mesh, InLodIdx);
				ClearOriginalSectionUserData();
			}

			if (!ClothingAsset->BindToSkeletalMesh(Mesh, InLodIdx, InSectionIdx, InLodIdx))
			{
				// We failed to bind the clothing asset, reset box selection to "None"
				// SClothComboBoxPtr BoxPtr = ClothComboBoxes[BoxIndex];
				// if (BoxPtr.IsValid())
				// {
				// 	BoxPtr->SetSelectedItem(ClothingNoneEntry);
				// }
			}
			else
			{
				//Successful bind so set the SectionUserData
				int32 AssetIndex = INDEX_NONE;
				check(Mesh->GetMeshClothingAssets().Find(ClothingAsset, AssetIndex));
				OriginalSectionData.CorrespondClothAssetIndex = static_cast<int16>(AssetIndex);
				OriginalSectionData.ClothingData.AssetGuid = ClothingAsset->GetAssetGuid();
				OriginalSectionData.ClothingData.AssetLodIndex = InLodIdx;
			}
		}
		else if (Mesh)
		{
			//User set none, so unbind anything that is bind
			if (UClothingAssetBase* CurrentAsset = Mesh->GetSectionClothingAsset(InLodIdx, InSectionIdx))
			{
				CurrentAsset->Modify();
				CurrentAsset->UnbindFromSkeletalMesh(Mesh, InLodIdx);
				ClearOriginalSectionUserData();
			}
		}
	}
}


TArray<int32> GetTargetLodSectionIndexToBaseLODSectionIndex(const int32 SourceLOD, const int32 TargetLod, UStaticMesh* StaticMesh)
{
	const FMeshSectionInfoMap& InfoMap = StaticMesh->GetSectionInfoMap();

	const int32 NumTargetSection = StaticMesh->GetNumSections(TargetLod); //.InfoMap.GetSectionNumber(TargetLod);
	const int32 NumSourceSection = StaticMesh->GetNumSections(SourceLOD); //InfoMap.GetSectionNumber(SourceLOD);

	auto GetBaseSectionMaterialIndex = [SourceLOD, &InfoMap](int32 SectionIndex)-> int32
	{
		int32 Index = InfoMap.Get(SourceLOD, SectionIndex).MaterialIndex;
		return Index;
	};

	auto GetTargetSectionMaterialIndex = [&TargetLod, &InfoMap](int32 SectionIndex)-> int32
	{
		int32 Index = InfoMap.Get(TargetLod, SectionIndex).MaterialIndex;
		return Index;
	};

	TArray<int32> TargetSectionMatchBaseIndex;
	//Initialize the array to INDEX_NONE
	TargetSectionMatchBaseIndex.AddUninitialized(NumTargetSection);
	for (int32 TargetSectionIndex = 0; TargetSectionIndex < NumTargetSection; ++TargetSectionIndex)
	{
		TargetSectionMatchBaseIndex[TargetSectionIndex] = INDEX_NONE;
	}

	TBitArray<> BaseSectionMatch;
	BaseSectionMatch.Init(false, NumSourceSection);
	//Find corresponding section indices from Source LOD for Target LOD
	for (int32 TargetSectionIndex = 0; TargetSectionIndex < NumTargetSection; ++TargetSectionIndex)
	{
		int32 TargetSectionMaterialIndex = GetTargetSectionMaterialIndex(TargetSectionIndex);
		for (int32 BaseSectionIndex = 0; BaseSectionIndex < NumSourceSection; ++BaseSectionIndex)
		{
			if (BaseSectionMatch[BaseSectionIndex])
			{
				continue;
			}
			int32 BaseSectionMaterialIndex = GetBaseSectionMaterialIndex(BaseSectionIndex);
			if (TargetSectionMaterialIndex == BaseSectionMaterialIndex)
			{
				TargetSectionMatchBaseIndex[TargetSectionIndex] = BaseSectionIndex;
				BaseSectionMatch[BaseSectionIndex] = true;
				break;
			}
		}
	}
	return TargetSectionMatchBaseIndex;
}

// this logic is from FLODUtilities::ApplyMorphTargetsToLOD
TArray<int32> GetTargetLodSectionIndexToBaseLODSectionIndex(const int32 SourceLOD, const int32 TargetLod, USkeletalMesh* SkeletalMesh)
{
	const FSkeletalMeshLODInfo* BaseLODInfo = SkeletalMesh->GetLODInfo(SourceLOD);
	const FSkeletalMeshLODInfo* TargetLODInfo = SkeletalMesh->GetLODInfo(TargetLod);

	const FSkeletalMeshLODModel& BaseLODModel = SkeletalMesh->GetImportedModel()->LODModels[SourceLOD];
	const FSkeletalMeshLODModel& TargetLODModel = SkeletalMesh->GetImportedModel()->LODModels[TargetLod];

	auto InternalGetSectionMaterialIndex = [](const FSkeletalMeshLODModel& LODModel, int32 SectionIndex)-> int32
	{
		if (!LODModel.Sections.IsValidIndex(SectionIndex))
		{
			return 0;
		}
		return LODModel.Sections[SectionIndex].MaterialIndex;
	};

	// NOTE, using LODMaterialMap is giving wrong results here and im not sure why... 
	auto GetBaseSectionMaterialIndex = [&BaseLODModel, &InternalGetSectionMaterialIndex, &BaseLODInfo](int32 SectionIndex)-> int32
	{
		int32 Index = InternalGetSectionMaterialIndex(BaseLODModel, SectionIndex);
		// if(BaseLODInfo && BaseLODInfo->LODMaterialMap.IsValidIndex(SectionIndex) && BaseLODInfo->LODMaterialMap[SectionIndex] != INDEX_NONE)
		// {
		// 	Index = BaseLODInfo->LODMaterialMap[SectionIndex];
		// }
		return Index;
	};

	auto GetTargetSectionMaterialIndex = [&TargetLODModel, &InternalGetSectionMaterialIndex, &TargetLODInfo](int32 SectionIndex)-> int32
	{
		int32 Index = InternalGetSectionMaterialIndex(TargetLODModel, SectionIndex);
		// if(TargetLODInfo && TargetLODInfo->LODMaterialMap.IsValidIndex(SectionIndex) && TargetLODInfo->LODMaterialMap[SectionIndex] != INDEX_NONE)
		// {
		// 	Index = TargetLODInfo->LODMaterialMap[SectionIndex];
		// }
		return Index;
	};

	TArray<int32> TargetSectionMatchBaseIndex;
	//Initialize the array to INDEX_NONE
	TargetSectionMatchBaseIndex.AddUninitialized(TargetLODModel.Sections.Num());
	for (int32 TargetSectionIndex = 0; TargetSectionIndex < TargetLODModel.Sections.Num(); ++TargetSectionIndex)
	{
		TargetSectionMatchBaseIndex[TargetSectionIndex] = INDEX_NONE;
	}

	TBitArray<> BaseSectionMatch;
	BaseSectionMatch.Init(false, BaseLODModel.Sections.Num());
	//Find corresponding section indices from Source LOD for Target LOD
	for (int32 TargetSectionIndex = 0; TargetSectionIndex < TargetLODModel.Sections.Num(); ++TargetSectionIndex)
	{
		int32 TargetSectionMaterialIndex = GetTargetSectionMaterialIndex(TargetSectionIndex);
		for (int32 BaseSectionIndex = 0; BaseSectionIndex < BaseLODModel.Sections.Num(); ++BaseSectionIndex)
		{
			if (BaseSectionMatch[BaseSectionIndex])
			{
				continue;
			}
			int32 BaseSectionMaterialIndex = GetBaseSectionMaterialIndex(BaseSectionIndex);
			if (TargetSectionMaterialIndex == BaseSectionMaterialIndex)
			{
				TargetSectionMatchBaseIndex[TargetSectionIndex] = BaseSectionIndex;
				BaseSectionMatch[BaseSectionIndex] = true;
				break;
			}
		}
	}
	return TargetSectionMatchBaseIndex;
}

void RemapClothSectionsIfNeeded(UStreamableRenderAsset* Mesh, const TMap<int32, int32>& NewSectionIndexToOldSectionIndex, const TMap<int32, UClothingAssetBase*>& OldSectionToClothAsset, int32 TargetLodIdx, const int32 BaseLod)
{
	// NOTE: NewSectionIndexToOldSectionIndex might have multiple things mapped to the baked material section but that doesnt matter since we dont allow merging clothing

	if (!OldSectionToClothAsset.Num()) return;


	if (USkeletalMesh* SkMesh = Cast<USkeletalMesh>(Mesh))
	{
		TArray<int32> TargetLodSectionIndexToBaseLODSectionIndex;
		if (TargetLodIdx != BaseLod && BaseLod != INDEX_NONE)
		{
			TargetLodSectionIndexToBaseLODSectionIndex = GetTargetLodSectionIndexToBaseLODSectionIndex(BaseLod, TargetLodIdx, SkMesh);
		}


		const FSkeletalMeshModel* ImportedModel = SkMesh->GetImportedModel();
		if (ImportedModel && ImportedModel->LODModels.IsValidIndex(TargetLodIdx))
		{
			const FSkeletalMeshLODModel& LodModel = ImportedModel->LODModels[TargetLodIdx];
			const int32 NumSections = LodModel.Sections.Num();

			// first unbind all current for this lod
			for (int32 SecIdx = 0; SecIdx < NumSections; SecIdx++)
			{
				RemapClothAsset(SkMesh, nullptr, TargetLodIdx, SecIdx);
			}

			// now add them back if its present
			for (int32 TargetSectionIdx = 0; TargetSectionIdx < NumSections; TargetSectionIdx++)
			{
				int32 SrcSectionIndex = TargetSectionIdx;
				if (TargetLodSectionIndexToBaseLODSectionIndex.IsValidIndex(TargetSectionIdx) && TargetLodSectionIndexToBaseLODSectionIndex[TargetSectionIdx] != INDEX_NONE)
				{
					SrcSectionIndex = TargetLodSectionIndexToBaseLODSectionIndex[TargetSectionIdx];
				}
				if (NewSectionIndexToOldSectionIndex.Contains(SrcSectionIndex))
				{
					if (OldSectionToClothAsset.Contains(NewSectionIndexToOldSectionIndex[SrcSectionIndex]))
					{
						if (UClothingAssetBase* AssetForSection = OldSectionToClothAsset.FindChecked(NewSectionIndexToOldSectionIndex[SrcSectionIndex]))
						{
							RemapClothAsset(SkMesh, AssetForSection, TargetLodIdx, SrcSectionIndex);
						}
					}
				}
			}
		}
	}
}


void RemapLODSectionsIfNeeded(UStreamableRenderAsset* Mesh, const TMap<int32, UMaterialInterface*>& Mapping, const int32 LodIdx, bool bForceEvenIfAutoGenerated, const int32 BaseLod)
{
	const bool bSkeletal = Mesh->IsA(USkeletalMesh::StaticClass());
	if (bSkeletal)
	{
		USkeletalMesh* SkeletalMesh = CastChecked<USkeletalMesh>(Mesh);
		if (SkeletalMesh->IsReductionActive(LodIdx) && !bForceEvenIfAutoGenerated)
		{
			return;
		}

		const int32 NumSection = SkeletalMesh->GetImportedModel()->LODModels[LodIdx].Sections.Num();
		TArray<int32> TargetLodSectionIndexToBaseLODSectionIndex;
		if (LodIdx != BaseLod && BaseLod != INDEX_NONE)
		{
			TargetLodSectionIndexToBaseLODSectionIndex = GetTargetLodSectionIndexToBaseLODSectionIndex(BaseLod, LodIdx, SkeletalMesh);
		}

		TArray<int32> AssignedMaterialIndexes;
		auto FindMaterialIndex = [&](const UMaterialInterface* TargetMat)
		{
			int32 Found = INDEX_NONE;
			for (int32 MatIdx = 0; MatIdx < SkeletalMesh->GetMaterials().Num(); MatIdx++)
			{
				if (SkeletalMesh->GetMaterials()[MatIdx].MaterialInterface == TargetMat)
				{
					Found = MatIdx;
					if (!AssignedMaterialIndexes.Contains(Found))
					{
						break;
					}
				}
			}
			return Found;
		};

		for (int32 TargetSectionIdx = 0; TargetSectionIdx < NumSection; TargetSectionIdx++)
		{
			int32 SrcSectionIndex = TargetSectionIdx;
			if (TargetLodSectionIndexToBaseLODSectionIndex.IsValidIndex(TargetSectionIdx) && TargetLodSectionIndexToBaseLODSectionIndex[TargetSectionIdx] != INDEX_NONE)
			{
				SrcSectionIndex = TargetLodSectionIndexToBaseLODSectionIndex[TargetSectionIdx];
			}

			if (Mapping.Contains(SrcSectionIndex))
			{
				const UMaterialInterface* TargetMaterial = Mapping.FindChecked(SrcSectionIndex);
				if (!TargetMaterial) continue;

				// remap it
				// find the right slot index, keep track of materials we have already assigned or we may end up accidentally merging sections we dont want
				const int32 CorrectMaterialIndex = FindMaterialIndex(TargetMaterial);
				AssignedMaterialIndexes.Add(CorrectMaterialIndex);

				check(CorrectMaterialIndex != INDEX_NONE);
				RemapSkelSection(SkeletalMesh, LodIdx, TargetSectionIdx, CorrectMaterialIndex, SkeletalMesh->GetMaterials()[CorrectMaterialIndex].MaterialSlotName);
			}
		}
	}
	else
	{
		UStaticMesh* Static = CastChecked<UStaticMesh>(Mesh);
		if (Static->IsReductionActive(LodIdx) && !bForceEvenIfAutoGenerated)
		{
			return;
		}
		const int32 NumSection = Static->GetNumSections(LodIdx);
		TArray<int32> TargetLodSectionIndexToBaseLODSectionIndex;
		if (LodIdx != BaseLod && BaseLod != INDEX_NONE)
		{
			TargetLodSectionIndexToBaseLODSectionIndex = GetTargetLodSectionIndexToBaseLODSectionIndex(BaseLod, LodIdx, Static);
		}

		TArray<int32> AssignedMaterialIndexes;
		auto FindMaterialIndex = [&](const UMaterialInterface* TargetMat)
		{
			int32 Found = INDEX_NONE;
			for (int32 MatIdx = 0; MatIdx < Static->GetStaticMaterials().Num(); MatIdx++)
			{
				if (Static->GetStaticMaterials()[MatIdx].MaterialInterface == TargetMat)
				{
					Found = MatIdx;
					if (!AssignedMaterialIndexes.Contains(Found))
					{
						break;
					}
				}
			}
			return Found;
		};

		for (int32 TargetSectionIdx = 0; TargetSectionIdx < NumSection; TargetSectionIdx++)
		{
			int32 SrcSectionIndex = TargetSectionIdx;
			if (TargetLodSectionIndexToBaseLODSectionIndex.IsValidIndex(TargetSectionIdx) && TargetLodSectionIndexToBaseLODSectionIndex[TargetSectionIdx] != INDEX_NONE)
			{
				SrcSectionIndex = TargetLodSectionIndexToBaseLODSectionIndex[TargetSectionIdx];
			}

			if (Mapping.Contains(SrcSectionIndex))
			{
				const UMaterialInterface* TargetMaterial = Mapping.FindChecked(SrcSectionIndex);
				if (!TargetMaterial) continue;

				// remap it
				// find the right slot index, keep track of materials we have already assigned or we may end up accidentally merging sections we dont want
				const int32 CorrectMaterialIndex = FindMaterialIndex(TargetMaterial);
				AssignedMaterialIndexes.Add(CorrectMaterialIndex);

				check(CorrectMaterialIndex != INDEX_NONE);
				RemapStaticSection(Static, LodIdx, TargetSectionIdx, CorrectMaterialIndex, Static->GetStaticMaterials()[CorrectMaterialIndex].MaterialSlotName);
			}
		}
	}
}


// sectionidx ->material
TMap<int32, UMaterialInterface*> FMagicMeshSectionMergerLibrary::GetAllMaterialsUsedbyLOD(const UStreamableRenderAsset* Mesh, const int32 LodIdx)
{
	TMap<int32, UMaterialInterface*> Ret;
	if (const USkeletalMesh* const SkMesh = Cast<USkeletalMesh>(Mesh))
	{
		const FSkeletalMeshLODInfo* LODInfoPtr = SkMesh->GetLODInfo(LodIdx);

		const FSkeletalMeshRenderData* RenderData = SkMesh->GetResourceForRendering();
		if (RenderData && RenderData->LODRenderData.IsValidIndex(LodIdx))
		{
			const FSkeletalMeshLODRenderData& LodRenderData = SkMesh->GetResourceForRendering()->LODRenderData[LodIdx];
			const auto& Materials = SkMesh->GetMaterials();
			int32 SecIdx = 0;
			for (const FSkelMeshRenderSection& Sec : LodRenderData.RenderSections)
			{
				if (LODInfoPtr && LODInfoPtr->LODMaterialMap.IsValidIndex(SecIdx) && LODInfoPtr->LODMaterialMap[SecIdx] != INDEX_NONE)
				{
					Ret.Add(SecIdx, Materials[LODInfoPtr->LODMaterialMap[SecIdx]].MaterialInterface);
				}
				else if (Materials.IsValidIndex(Sec.MaterialIndex))
				{
					Ret.Add(SecIdx, Materials[Sec.MaterialIndex].MaterialInterface);
				}
				SecIdx++;
			}
		}
	}
	else if (const UStaticMesh* StaticMesh = Cast<UStaticMesh>(Mesh))
	{
		// i think it might be wrong...
		const FStaticMeshRenderData* RenderData = StaticMesh->GetRenderData();
		if (RenderData && RenderData->LODResources.IsValidIndex(LodIdx))
		{
			const FStaticMeshLODResources& LodRenderData = StaticMesh->GetRenderData()->LODResources[LodIdx];
			const auto& Materials = StaticMesh->GetStaticMaterials();
			int32 SecIdx = 0;
			for (const auto& Sec : LodRenderData.Sections)
			{
				const int32 MaterialIdx = StaticMesh->GetSectionInfoMap().Get(LodIdx, SecIdx).MaterialIndex;
				Ret.Add(SecIdx, Materials[MaterialIdx].MaterialInterface);
				SecIdx++;
			}
		}
	}
	return Ret;
}


TMap<int32, TMap<int32, UMaterialInterface*>> GetSectionToMaterialPerLOD(const UStreamableRenderAsset* Mesh)
{
	TMap<int32, TMap<int32, UMaterialInterface*>> Ret;
	const USkeletalMesh* SkMesh = Cast<USkeletalMesh>(Mesh);
	const UStaticMesh* Static = Cast<UStaticMesh>(Mesh);
	const int32 NumLods = SkMesh ? SkMesh->GetLODNum() : Static->GetNumLODs();
	for (int32 LodIdx = 0; LodIdx < NumLods; LodIdx++)
	{
		Ret.Add(LodIdx, FMagicMeshSectionMergerLibrary::GetAllMaterialsUsedbyLOD(Mesh, LodIdx));
	}
	return Ret;
}

bool GenerateNewUVs(const FMeshDescription& MeshDescription, int32 TextureResolution, bool bMergeIdenticalMaterials, TArray<FVector2D>& OutTexCoords)
{
#if ENGINE_MINOR_VERSION < 4
	return FStaticMeshOperations::GenerateUniqueUVsForStaticMesh(MeshDescription, TextureResolution, bMergeIdenticalMaterials, OutTexCoords);
#else
	FStaticMeshOperations::FGenerateUVOptions GenerateUVOptions;
	GenerateUVOptions.TextureResolution = TextureResolution;
	GenerateUVOptions.bMergeTrianglesWithIdenticalAttributes = bMergeIdenticalMaterials;

	// TODO, consider trying out other methods
	GenerateUVOptions.UVMethod = FStaticMeshOperations::EGenerateUVMethod::Legacy;

	return FStaticMeshOperations::GenerateUV(MeshDescription, GenerateUVOptions, OutTexCoords);
#endif
}

// this is directly copied unmodified from UUDIMTextureFunctionLibrary::MakeUDIMVirtualTextureFromTexture2Ds
// its not exported so i cant use it -.-
UTexture2D* MakeUDIMVirtualTextureFromTexture2Ds(FString OutputPathName, const TArray<UTexture2D*>& SourceTextures, const TArray<FIntPoint>& BlockCoords, bool bKeepExistingSettings, bool bCheckOutAndSave)
{
	struct FScopedTextureSourceExtracts
	{
		const TArray<UTexture2D*>& Textures;
		TArray<const uint8*> DataArray;
		TArray<FTextureSourceBlock> Blocks;
		ETextureSourceFormat Format;

		FScopedTextureSourceExtracts(const TArray<UTexture2D*>& InTextures, const TArray<FIntPoint>& BlockCoords)
			: Textures(InTextures)
			  , Format(TSF_Invalid)
		{
			bool bMismatchedFormat = false;

			DataArray.Reserve(Textures.Num());
			Blocks.Reserve(Textures.Num());

			for (int32 TextureIndex = 0; TextureIndex < Textures.Num(); ++TextureIndex)
			{
				UTexture2D* Texture = Textures[TextureIndex];
				const FIntPoint& BlockXY = BlockCoords[TextureIndex];

				if (Texture)
				{
					check(Texture->Source.GetNumLayers() == 1 && Texture->Source.GetNumBlocks() == 1);

					if (Format == TSF_Invalid)
					{
						Format = Texture->Source.GetFormat();
					}

					if (Format != Texture->Source.GetFormat())
					{
						bMismatchedFormat = true;
					}

					const uint8* DataPtr = Texture->Source.LockMipReadOnly(0);
					if (DataPtr)
					{
						DataArray.Add(DataPtr);
						Blocks.AddDefaulted();

						FTextureSourceBlock& Block = Blocks.Last();
						Block.BlockX = BlockXY.X;
						Block.BlockY = BlockXY.Y;
						Block.SizeX = Texture->Source.GetSizeX();
						Block.SizeY = Texture->Source.GetSizeY();
						Block.NumSlices = 1;
						Block.NumMips = Texture->Source.GetNumMips();
					}
				}
			}

			if (bMismatchedFormat)
			{
				UE_LOG(LogMagicSectionMerge, Error, TEXT("Cannot create a UDIM texture from Texture2Ds with different formats."));
				DataArray.Empty();
				Blocks.Empty();
			}
		}

		~FScopedTextureSourceExtracts()
		{
			for (int32 TextureIndex = 0; TextureIndex < Textures.Num(); ++TextureIndex)
			{
				UTexture2D* Texture = Textures[TextureIndex];
				if (Texture)
				{
					Texture->Source.UnlockMip(0);
				}
			}
		}

		bool IsValid() const
		{
			return DataArray.Num() > 0 && Blocks.Num() > 0;
		}
	};

	static const TConsoleVariableData<int32>* CVarVirtualTexturesEnabled = IConsoleManager::Get().FindTConsoleVariableDataInt(TEXT("r.VirtualTextures"));
	check(CVarVirtualTexturesEnabled);

	if (!CVarVirtualTexturesEnabled || !CVarVirtualTexturesEnabled->GetValueOnAnyThread())
	{
		UE_LOG(LogMagicSectionMerge, Error, TEXT("Cannot create virtual textures when virtual texture support (r.VirtualTextures) is disabled."));
		return nullptr;
	}
	if (SourceTextures.Num() <= 1)
	{
		UE_LOG(LogMagicSectionMerge, Error, TEXT("Not enough source textures to create a UDIM texture."));
		return nullptr;
	}
	if (SourceTextures.Num() != BlockCoords.Num())
	{
		UE_LOG(LogMagicSectionMerge, Error, TEXT("The numbers of source textures and block coordinates don't match."));
		return nullptr;
	}
#if DO_CHECK
	for (int32 Index = 0; Index < SourceTextures.Num(); ++Index)
	{
		UTexture2D* Texture = SourceTextures[Index];
		const FIntPoint& Coords = BlockCoords[Index];
		if (Texture && (Coords.X < 0 || Coords.Y < 0))
		{
			UE_LOG(LogMagicSectionMerge, Error, TEXT("BlockCoords[%d] contains negative coordinate(s)."), Index);
			return nullptr;
		}
	}
#endif

	OutputPathName = UPackageTools::SanitizePackageName(OutputPathName);

	FName TextureName;
	{
		int32 SlashIndex;
		int32 BackSlashIndex;
		OutputPathName.FindLastChar(TEXT('/'), SlashIndex);
		OutputPathName.FindLastChar(TEXT('\\'), BackSlashIndex);
		const int32 TextureNameStart = FMath::Max(SlashIndex, BackSlashIndex) + 1;
		TextureName = *OutputPathName.RightChop(TextureNameStart);
	}

	UTexture2D* ExistingTexture = LoadObject<UTexture2D>(nullptr, *OutputPathName, nullptr, LOAD_Quiet | LOAD_NoWarn);
	UPackage* TexturePackage;

	if (!ExistingTexture)
	{
		TexturePackage = CreatePackage(*OutputPathName);
	}
	else
	{
		TexturePackage = ExistingTexture->GetOutermost();
	}

	FScopedTextureSourceExtracts SourceExtracts(SourceTextures, BlockCoords);
	UTextureFactory* TextureFactory = NewObject<UTextureFactory>();

	if (!SourceExtracts.IsValid() || !TextureFactory)
	{
		return nullptr;
	}

	TextureFactory->AddToRoot();
	TextureFactory->SuppressImportOverwriteDialog();

	UTexture2D* NewTexture = TextureFactory->CreateTexture2D(TexturePackage, TextureName, RF_Public | RF_Standalone);

	TextureFactory->RemoveFromRoot();

	if (!NewTexture)
	{
		return nullptr;
	}

	ETextureSourceFormat Format = SourceExtracts.Format;
	NewTexture->Source.InitBlocked(&Format, SourceExtracts.Blocks.GetData(), 1, SourceExtracts.Blocks.Num(), SourceExtracts.DataArray.GetData());

	UTexture2D* FirstSourceTexture = SourceTextures[0];
	UTexture2D* SettingsSource = ExistingTexture && bKeepExistingSettings ? ExistingTexture : FirstSourceTexture;

	NewTexture->AddressX = SettingsSource->AddressX;
	NewTexture->AddressY = SettingsSource->AddressY;
	NewTexture->Filter = SettingsSource->Filter;
	NewTexture->LODGroup = SettingsSource->LODGroup;
	NewTexture->CompressionSettings = SettingsSource->CompressionSettings;
	NewTexture->LODBias = SettingsSource->LODBias;
	NewTexture->NumCinematicMipLevels = SettingsSource->NumCinematicMipLevels;
	NewTexture->NeverStream = SettingsSource->NeverStream;
	NewTexture->SRGB = SettingsSource->SRGB;
	NewTexture->bPreserveBorder = SettingsSource->bPreserveBorder;
	NewTexture->CompressionNone = SettingsSource->CompressionNone;
	NewTexture->CompressionNoAlpha = SettingsSource->CompressionNoAlpha;
	NewTexture->DeferCompression = SettingsSource->DeferCompression;
	NewTexture->bFlipGreenChannel = SettingsSource->bFlipGreenChannel;
	NewTexture->bDoScaleMipsForAlphaCoverage = SettingsSource->bDoScaleMipsForAlphaCoverage;
	NewTexture->AlphaCoverageThresholds = SettingsSource->AlphaCoverageThresholds;
	NewTexture->bUseNewMipFilter = SettingsSource->bUseNewMipFilter;
	NewTexture->AdjustBrightness = SettingsSource->AdjustBrightness;
	NewTexture->AdjustBrightnessCurve = SettingsSource->AdjustBrightnessCurve;
	NewTexture->AdjustVibrance = SettingsSource->AdjustVibrance;
	NewTexture->AdjustSaturation = SettingsSource->AdjustSaturation;
	NewTexture->AdjustRGBCurve = SettingsSource->AdjustRGBCurve;
	NewTexture->AdjustHue = SettingsSource->AdjustHue;
	NewTexture->AdjustMinAlpha = SettingsSource->AdjustMinAlpha;
	NewTexture->AdjustMaxAlpha = SettingsSource->AdjustMaxAlpha;
	NewTexture->MipGenSettings = TextureMipGenSettings::TMGS_FromTextureGroup; // SettingsSource->MipGenSettings;
	NewTexture->VirtualTextureStreaming = true;

	if (ExistingTexture)
	{
		// Disable streaming
		ExistingTexture->UpdateResource();
		// Wait for InitRHI() to complete before the FTextureReferenceReplacer calls ReleaseRHI() to follow the workflow.
		// Static texture needs to avoid having pending InitRHI() before enqueuing ReleaseRHI() to safely track access of the PlatformData on the renderthread.
		ExistingTexture->WaitForPendingInitOrStreaming();
	}

	FTextureReferenceReplacer(ExistingTexture).Replace(NewTexture);

	// Invalidate any materials using the new texture. (occurs if overwriting an existing texture)
	NewTexture->PostEditChange();

	FAssetRegistryModule::AssetCreated(NewTexture);

	TexturePackage->MarkPackageDirty();

	if (bCheckOutAndSave)
	{
		TArray<UPackage*> PackagesToSave;
		PackagesToSave.Add(TexturePackage);
		UEditorLoadingAndSavingUtils::SavePackages(PackagesToSave, true);
	}

	return NewTexture;
}


FSkeletalMeshImportData FMagicMeshSectionMergerLibrary::LoadImportData(const USkeletalMesh* Mesh, const int32 LodIdx)
{
	FSkeletalMeshImportData Ret;
#if ENGINE_MINOR_VERSION < 4
	Mesh->LoadLODImportedData(0, Ret);
#else
	if (const FMeshDescription* MeshDescription = Mesh->GetMeshDescription(LodIdx))
	{
		Ret = FSkeletalMeshImportData::CreateFromMeshDescription(*MeshDescription);
	}
#endif
	return MoveTemp(Ret);
}

void FMagicMeshSectionMergerLibrary::SaveImportData(USkeletalMesh* Mesh, const int32 LODIndex, FSkeletalMeshImportData& InMesh)
{
#if ENGINE_MINOR_VERSION < 4
	Mesh->SaveLODImportedData(LODIndex, InMesh);
#else
	FMeshDescription MeshDescription;

	if (InMesh.GetMeshDescription(nullptr, &Mesh->GetLODInfo(LODIndex)->BuildSettings, MeshDescription))
	{
		Mesh->CreateMeshDescription(LODIndex, MoveTemp(MeshDescription));
		Mesh->CommitMeshDescription(LODIndex);
	}
#endif
}

bool FMagicMeshSectionMergerLibrary::CanMeshBeMerged(const USkeletalMesh* Mesh)
{
	const int32 NumLods = Mesh->GetLODNum();
	for (int32 LodIdx = 0; LodIdx < NumLods; LodIdx++)
	{
		if (Mesh->IsReductionActive(LodIdx) && LodIdx != 0) continue;

		FMeshDescription MeshDescription;
#if ENGINE_MINOR_VERSION < 4
		Mesh->GetMeshDescription(LodIdx, MeshDescription);
#else
		Mesh->CloneMeshDescription(LodIdx, MeshDescription);
#endif

		if (!MeshDescription.IsEmpty())
		{
			const TPolygonGroupAttributesConstRef<FName> PolygonGroupNames = MeshDescription.PolygonGroupAttributes().GetAttributesRef<FName>(MeshAttribute::PolygonGroup::ImportedMaterialSlotName);
			for (const FPolygonGroupID PolygonGroupID : MeshDescription.PolygonGroups().GetElementIDs())
			{
				int32 PolygonGroupMaterialIndex = PolygonGroupID.GetValue();
				const FName PolygonGroupName = PolygonGroupNames[PolygonGroupID];
				if (PolygonGroupName == NAME_None)
				{
					return false;
				}
			}
		}
		else
		{
			return false;
		}
	}
	return true;
}

bool FMagicMeshSectionMergerLibrary::CanMeshBeMerged(const UStaticMesh* Mesh)
{
	const int32 NumLods = Mesh->GetNumLODs();
	for (int32 LodIdx = 0; LodIdx < NumLods; LodIdx++)
	{
		if (Mesh->IsReductionActive(LodIdx) && LodIdx != 0) continue;

		if (const FMeshDescription* MeshDescription = Mesh->GetMeshDescription(LodIdx))
		{
			const TPolygonGroupAttributesConstRef<FName> PolygonGroupNames = MeshDescription->PolygonGroupAttributes().GetAttributesRef<FName>(MeshAttribute::PolygonGroup::ImportedMaterialSlotName);
			for (const FPolygonGroupID PolygonGroupID : MeshDescription->PolygonGroups().GetElementIDs())
			{
				int32 PolygonGroupMaterialIndex = PolygonGroupID.GetValue();
				const FName PolygonGroupName = PolygonGroupNames[PolygonGroupID];
				if (PolygonGroupName == NAME_None)
				{
					return false;
				}
			}
		}
		else
		{
			return false;
		}
	}
	return true;
}

void FMagicMeshSectionMergerLibrary::FixImportedSlotNames(USkeletalMesh* Mesh)
{
	Mesh->WaitForPendingInitOrStreaming();

	const int32 NumLods = Mesh->GetLODNum();
	for (int32 LodIdx = 0; LodIdx < NumLods; LodIdx++)
	{
		if (Mesh->IsReductionActive(LodIdx) && LodIdx != 0) continue;

		const FSkeletalMeshImportData LODBackupImportData = LoadImportData(Mesh, LodIdx);

		FMeshDescription MeshDescription;
#if ENGINE_MINOR_VERSION < 4
		Mesh->GetMeshDescription(LodIdx, MeshDescription);
#else
		Mesh->CloneMeshDescription(LodIdx, MeshDescription);
#endif
		TArray<FString> SectionNames = FMagicMeshSectionMergerLibrary::GetSectionNames(Mesh, LodIdx, true);
		TPolygonGroupAttributesRef<FName> PolygonGroupNames = MeshDescription.PolygonGroupAttributes().GetAttributesRef<FName>(MeshAttribute::PolygonGroup::ImportedMaterialSlotName);

		for (const FPolygonGroupID PolygonGroupID : MeshDescription.PolygonGroups().GetElementIDs())
		{
			const int32 PolygonGroupMaterialIndex = PolygonGroupID.GetValue();
			const FName PolygonGroupName = PolygonGroupNames[PolygonGroupID];
			if (PolygonGroupName == NAME_None)
			{
				PolygonGroupNames.Set(PolygonGroupID, FName(*SectionNames[PolygonGroupMaterialIndex]));
			}
		}

		FSkeletalMeshImportData SkeletalMeshImportData = FSkeletalMeshImportData::CreateFromMeshDescription(MeshDescription);
		// use backed up morph targets since MeshDescriptions in 5.3 currently just cant seem to handle morph targets correctly -.-
		SkeletalMeshImportData.MorphTargets = LODBackupImportData.MorphTargets;
		SkeletalMeshImportData.MorphTargetNames = LODBackupImportData.MorphTargetNames;
		SkeletalMeshImportData.MorphTargetModifiedPoints = LODBackupImportData.MorphTargetModifiedPoints;
		SaveImportData(Mesh, LodIdx, SkeletalMeshImportData);
	}
	Mesh->InvalidateDeriveDataCacheGUID();
	Mesh->MarkPackageDirty();
}

void FMagicMeshSectionMergerLibrary::FixImportedSlotNames(UStaticMesh* Mesh)
{
	Mesh->WaitForPendingInitOrStreaming();

	const int32 NumLods = Mesh->GetNumLODs();
	for (int32 LodIdx = 0; LodIdx < NumLods; LodIdx++)
	{
		if (Mesh->IsReductionActive(LodIdx) && LodIdx != 0) continue;

		FMeshDescription MeshDescription;
		Mesh->CloneMeshDescription(LodIdx, MeshDescription);
		TArray<FString> SectionNames = FMagicMeshSectionMergerLibrary::GetSectionNames(Mesh, LodIdx, true);
		TPolygonGroupAttributesRef<FName> PolygonGroupNames = MeshDescription.PolygonGroupAttributes().GetAttributesRef<FName>(MeshAttribute::PolygonGroup::ImportedMaterialSlotName);

		for (const FPolygonGroupID PolygonGroupID : MeshDescription.PolygonGroups().GetElementIDs())
		{
			const int32 PolygonGroupMaterialIndex = PolygonGroupID.GetValue();
			const FName PolygonGroupName = PolygonGroupNames[PolygonGroupID];
			if (PolygonGroupName == NAME_None)
			{
				PolygonGroupNames.Set(PolygonGroupID, FName(*SectionNames[PolygonGroupMaterialIndex]));
			}
		}

		FStaticMeshSourceModel& SrcModel = Mesh->GetSourceModel(LodIdx);
		FMeshDescription* NewMeshDescription = Mesh->CreateMeshDescription(LodIdx, MeshDescription);
		UStaticMesh::FCommitMeshDescriptionParams CommitParams;
		CommitParams.bUseHashAsGuid = false;
		Mesh->CommitMeshDescription(LodIdx, CommitParams);
	}

	Mesh->MarkPackageDirty();
}


TArray<FString> FMagicMeshSectionMergerLibrary::GetSectionNames(const UStreamableRenderAsset* Mesh, const int32 LodIdx, bool bAllowClothSections)
{
	TArray<FString> Slots;
	if (const USkeletalMesh* const SkMesh = Cast<USkeletalMesh>(Mesh))
	{
		const FSkeletalMeshRenderData* RenderData = SkMesh->GetResourceForRendering();
		if (RenderData && RenderData->LODRenderData.IsValidIndex(LodIdx))
		{
			const FSkeletalMeshLODRenderData& LodRenderData = SkMesh->GetResourceForRendering()->LODRenderData[LodIdx];
			const auto& Materials = SkMesh->GetMaterials();

			const FSkeletalMeshLODInfo* LODInfoPtr = SkMesh->GetLODInfo(LodIdx);

			int32 SectionIndex = 0;
			for (const FSkelMeshRenderSection& Sec : LodRenderData.RenderSections)
			{
				int32 MaterialIndex = Sec.MaterialIndex;
				if (LODInfoPtr->LODMaterialMap.IsValidIndex(SectionIndex) && LODInfoPtr->LODMaterialMap[SectionIndex] != INDEX_NONE)
				{
					MaterialIndex = LODInfoPtr->LODMaterialMap[SectionIndex];
				}

				if (Sec.ClothingData.IsValid() && !bAllowClothSections)
				{
					SectionIndex++;
					continue;
				}

				if (Materials.IsValidIndex(MaterialIndex))
				{
					Slots.Add(Materials[MaterialIndex].MaterialSlotName.ToString());
				}
				SectionIndex++;
			}
		}
	}
	else if (const UStaticMesh* StaticMesh = Cast<UStaticMesh>(Mesh))
	{
		const FStaticMeshRenderData* RenderData = StaticMesh->GetRenderData();
		if (RenderData && RenderData->LODResources.IsValidIndex(LodIdx))
		{
			const FStaticMeshLODResources& LodRenderData = StaticMesh->GetRenderData()->LODResources[LodIdx];
			const auto& Materials = StaticMesh->GetStaticMaterials();
			const auto& InfoMap = StaticMesh->GetSectionInfoMap();

			int32 SectionIndex = 0;
			for (const auto& Sec : LodRenderData.Sections)
			{
				int32 MaterialIndex = Sec.MaterialIndex;
				if (InfoMap.IsValidSection(LodIdx, SectionIndex))
				{
					MaterialIndex = InfoMap.Get(LodIdx, SectionIndex).MaterialIndex;
				}

				if (Materials.IsValidIndex(MaterialIndex))
				{
					Slots.Add(Materials[MaterialIndex].MaterialSlotName.ToString());
				}
				SectionIndex++;
			}
		}
	}
	return Slots;
}


UTextureRenderTarget2D* CreateRenderTargetHelper(const FIntPoint& InTargetSize, const FColor& BackgroundColor)
{
	constexpr EPixelFormat PixelFormat = PF_B8G8R8A8;

	const int32 MaxTextureSize = 1 << (MAX_TEXTURE_MIP_COUNT - 1); // Don't use GetMax2DTextureDimension() as this is for the RHI only.
	const FIntPoint ClampedTargetSize(FMath::Clamp(InTargetSize.X, 1, MaxTextureSize), FMath::Clamp(InTargetSize.Y, 1, MaxTextureSize));

	UTextureRenderTarget2D* RenderTarget = nullptr;

	if (!RenderTarget)
	{
		RenderTarget = NewObject<UTextureRenderTarget2D>();
		check(RenderTarget);

		RenderTarget->ClearColor = FLinearColor(BackgroundColor);
		RenderTarget->TargetGamma = 0.0f;
		RenderTarget->InitCustomFormat(ClampedTargetSize.X, ClampedTargetSize.Y, PixelFormat, false);
	}

	constexpr bool bClearRenderTarget = true;
	RenderTarget->UpdateResourceImmediate(bClearRenderTarget);

	checkf(RenderTarget != nullptr, TEXT("Unable to create or find valid render target"));
	return RenderTarget;
}

TArray<FColor> GetColorDataFromTexture2D(UTexture2D* SourceTexture)
{
	TArray<FColor> Ret;
	if (SourceTexture->Source.IsValid())
	{
		const FIntPoint& TexSize = FIntPoint(SourceTexture->Source.GetSizeX(), SourceTexture->Source.GetSizeY());
		const int64 Bbp = SourceTexture->Source.GetBytesPerPixel();
		ETextureSourceFormat SourceFormat = SourceTexture->Source.GetFormat();

		FImage Img;
		if (FImageUtils::GetTexture2DSourceImage(SourceTexture, Img))
		{
			Img.ChangeFormat(ERawImageFormat::BGRA8, SourceTexture->SRGB ? EGammaSpace::sRGB : EGammaSpace::Linear);
			Ret = Img.AsBGRA8();
		}
		else
		{
			goto DumbFallBack;
		}
	}
	else
	{
	DumbFallBack:
		const FIntPoint& TexSize = FIntPoint(SourceTexture->GetSizeX(), SourceTexture->GetSizeY());
		UTextureRenderTarget2D* TempTarget2D = CreateRenderTargetHelper(TexSize, FColor::Magenta);
		TexturePaintHelpers::SetupInitialRenderTargetData(SourceTexture, TempTarget2D);
		// // NOTE: world context object (first arg) isnt actually used, it just cant be nullptr
		UKismetRenderingLibrary::ReadRenderTarget(TempTarget2D, TempTarget2D, Ret);
		TempTarget2D->RemoveFromRoot();
	}

	return Ret;
}

static UTexture2D* GetBlackTexture()
{
	static TStrongObjectPtr<UTexture2D> BlackTexture;

	if (!BlackTexture.IsValid())
	{
		BlackTexture.Reset(FImageUtils::CreateCheckerboardTexture(FColor::Black, FColor::Black));
	}
	return BlackTexture.Get();
}

FConstSkeletalMeshAdapter::FConstSkeletalMeshAdapter(const USkeletalMesh* InSkeletalMesh)
	: SkeletalMesh(InSkeletalMesh)
{
	checkf(SkeletalMesh != nullptr, TEXT("Invalid skeletal mesh in adapter"));
	NumLODs = SkeletalMesh->GetLODNum();
}

int32 FConstSkeletalMeshAdapter::GetNumberOfLODs() const
{
	return NumLODs;
}

void FConstSkeletalMeshAdapter::RetrieveRawMeshData(int32 LODIndex, FMeshDescription& InOutRawMesh, bool bPropogateMeshData) const
{
#if ENGINE_MINOR_VERSION < 4
	SkeletalMesh->GetMeshDescription(LODIndex, InOutRawMesh);
#else
	SkeletalMesh->CloneMeshDescription(LODIndex, InOutRawMesh);
#endif
}

void FConstSkeletalMeshAdapter::RetrieveMeshSections(int32 LODIndex, TArray<FSectionInfo>& InOutSectionInfo) const
{
	// from FMeshMergeHelpers::ExtractSections
	static UMaterialInterface* DefaultMaterial = UMaterial::GetDefaultMaterial(EMaterialDomain::MD_Surface);
	FSkeletalMeshModel* Resource = SkeletalMesh->GetImportedModel();

	checkf(Resource->LODModels.IsValidIndex(LODIndex), TEXT("Invalid LOD Index"));

	TArray<FName> MaterialSlotNames;
	Algo::Transform(SkeletalMesh->GetMaterials(), MaterialSlotNames, [](const FSkeletalMaterial& M) { return M.MaterialSlotName; });

	const FSkeletalMeshLODInfo* LODInfoPtr = SkeletalMesh->GetLODInfo(LODIndex);
	check(LODInfoPtr);
	const FSkeletalMeshLODModel& Model = Resource->LODModels[LODIndex];
	for (int32 SectionIndex = 0; SectionIndex < Model.Sections.Num(); ++SectionIndex)
	{
		const FSkelMeshSection& MeshSection = Model.Sections[SectionIndex];

		// Retrieve material for this section
		int32 MaterialIndex = MeshSection.MaterialIndex;
		if (LODInfoPtr->LODMaterialMap.IsValidIndex(SectionIndex) && LODInfoPtr->LODMaterialMap[SectionIndex] != INDEX_NONE)
		{
			MaterialIndex = LODInfoPtr->LODMaterialMap[SectionIndex];
		}

		UMaterialInterface* StoredMaterial = SkeletalMesh->GetMaterials()[MaterialIndex].MaterialInterface;
		// Make sure the resource actual exists, otherwise use default material
#if ENGINE_MINOR_VERSION > 6
		StoredMaterial = (StoredMaterial != nullptr) && StoredMaterial->GetMaterialResource(GMaxRHIShaderPlatform) ? StoredMaterial : DefaultMaterial;
#else
		StoredMaterial = (StoredMaterial != nullptr) && StoredMaterial->GetMaterialResource(GMaxRHIFeatureLevel) ? StoredMaterial : DefaultMaterial;
#endif

		FSectionInfo SectionInfo;
		SectionInfo.Material = StoredMaterial;
		SectionInfo.MaterialSlotName = MaterialSlotNames.IsValidIndex(MaterialIndex) ? MaterialSlotNames[MaterialIndex] : NAME_None;

		if (MeshSection.bCastShadow)
		{
			SectionInfo.EnabledProperties.Add(GET_MEMBER_NAME_CHECKED(FSkelMeshSection, bCastShadow));
		}

		if (MeshSection.bVisibleInRayTracing)
		{
			SectionInfo.EnabledProperties.Add(GET_MEMBER_NAME_CHECKED(FSkelMeshSection, bVisibleInRayTracing));
		}

		if (MeshSection.bRecomputeTangent)
		{
			SectionInfo.EnabledProperties.Add(GET_MEMBER_NAME_CHECKED(FSkelMeshSection, bRecomputeTangent));
		}

		InOutSectionInfo.Add(SectionInfo);
	}
}

TArray<int32> FConstSkeletalMeshAdapter::GetSectionsToOmitFromLod(int32 LODIndex) const
{
	FSkeletalMeshModel* Resource = SkeletalMesh->GetImportedModel();

	checkf(Resource->LODModels.IsValidIndex(LODIndex), TEXT("Invalid LOD Index"));

	TArray<FName> MaterialSlotNames;
	Algo::Transform(SkeletalMesh->GetMaterials(), MaterialSlotNames, [](const FSkeletalMaterial& M) { return M.MaterialSlotName; });

	const FSkeletalMeshLODInfo* LODInfoPtr = SkeletalMesh->GetLODInfo(LODIndex);
	check(LODInfoPtr);
	const FSkeletalMeshLODModel& Model = Resource->LODModels[LODIndex];

	TArray<int32> SectionsToSkip;
	for (int32 SectionIndex = 0; SectionIndex < Model.Sections.Num(); ++SectionIndex)
	{
		const FSkelMeshSection& MeshSection = Model.Sections[SectionIndex];

		if (MeshSection.GenerateUpToLodIndex != INDEX_NONE && MeshSection.GenerateUpToLodIndex > LODIndex)
		{
			SectionsToSkip.Add(SectionIndex);
		}
	}
	return SectionsToSkip;
}

int32 FConstSkeletalMeshAdapter::GetMaterialIndex(int32 LODIndex, int32 SectionIndex) const
{
	const FSkeletalMeshLODInfo* LODInfoPtr = SkeletalMesh->GetLODInfo(LODIndex);
	if (LODInfoPtr && LODInfoPtr->LODMaterialMap.IsValidIndex(SectionIndex) && LODInfoPtr->LODMaterialMap[SectionIndex] != INDEX_NONE)
	{
		return LODInfoPtr->LODMaterialMap[SectionIndex];
	}
	return SkeletalMesh->GetImportedModel()->LODModels[LODIndex].Sections[SectionIndex].MaterialIndex;
}

UPackage* FConstSkeletalMeshAdapter::GetOuter() const
{
	return nullptr;
}

FString FConstSkeletalMeshAdapter::GetBaseName() const
{
	return SkeletalMesh->GetOutermost()->GetName();
}

FName FConstSkeletalMeshAdapter::GetMaterialSlotName(int32 MaterialIndex) const
{
	return SkeletalMesh->GetMaterials()[MaterialIndex].MaterialSlotName;
}

FName FConstSkeletalMeshAdapter::GetImportedMaterialSlotName(int32 MaterialIndex) const
{
	return SkeletalMesh->GetMaterials()[MaterialIndex].ImportedMaterialSlotName;
}

void FConstSkeletalMeshAdapter::SetMaterial(int32 MaterialIndex, UMaterialInterface* Material)
{
}

void FConstSkeletalMeshAdapter::RemapMaterialIndex(int32 LODIndex, int32 SectionIndex, int32 NewMaterialIndex)
{
}

int32 FConstSkeletalMeshAdapter::AddMaterial(UMaterialInterface* Material)
{
	return INDEX_NONE;
}

int32 FConstSkeletalMeshAdapter::AddMaterial(UMaterialInterface* Material, const FName& SlotName, const FName& ImportedSlotName)
{
	return INDEX_NONE;
}

void FConstSkeletalMeshAdapter::UpdateUVChannelData()
{
}

bool FConstSkeletalMeshAdapter::IsAsset() const
{
	return true;
}

int32 FConstSkeletalMeshAdapter::LightmapUVIndex() const
{
	return INDEX_NONE;
}

FBoxSphereBounds FConstSkeletalMeshAdapter::GetBounds() const
{
	return SkeletalMesh->GetBounds();
}


FConstStaticMeshAdapter::FConstStaticMeshAdapter(const UStaticMesh* InStaticMesh)
	: StaticMesh(InStaticMesh)
{
	checkf(StaticMesh != nullptr, TEXT("Invalid static mesh in adapter"));
	NumLODs = StaticMesh->GetNumLODs();
}

int32 FConstStaticMeshAdapter::GetNumberOfLODs() const
{
	return NumLODs;
}

void FConstStaticMeshAdapter::RetrieveRawMeshData(int32 LODIndex, FMeshDescription& InOutRawMesh, bool bPropogateMeshData) const
{
	FMeshMergeHelpers::RetrieveMesh(StaticMesh, LODIndex, InOutRawMesh);
}

void FConstStaticMeshAdapter::RetrieveMeshSections(int32 LODIndex, TArray<FSectionInfo>& InOutSectionInfo) const
{
	FMeshMergeHelpers::ExtractSections(StaticMesh, LODIndex, InOutSectionInfo);
}

int32 FConstStaticMeshAdapter::GetMaterialIndex(int32 LODIndex, int32 SectionIndex) const
{
	return StaticMesh->GetSectionInfoMap().Get(LODIndex, SectionIndex).MaterialIndex;
}

void FConstStaticMeshAdapter::ApplySettings(int32 LODIndex, FMeshData& InOutMeshData) const
{
	InOutMeshData.LightMapIndex = StaticMesh->GetLightMapCoordinateIndex();
}

UPackage* FConstStaticMeshAdapter::GetOuter() const
{
	return nullptr;
}

FString FConstStaticMeshAdapter::GetBaseName() const
{
	return StaticMesh->GetOutermost()->GetName();
}

FName FConstStaticMeshAdapter::GetMaterialSlotName(int32 MaterialIndex) const
{
	return StaticMesh->GetStaticMaterials()[MaterialIndex].MaterialSlotName;
}

FName FConstStaticMeshAdapter::GetImportedMaterialSlotName(int32 MaterialIndex) const
{
	return StaticMesh->GetStaticMaterials()[MaterialIndex].ImportedMaterialSlotName;
}

void FConstStaticMeshAdapter::SetMaterial(int32 MaterialIndex, UMaterialInterface* Material)
{
}

void FConstStaticMeshAdapter::RemapMaterialIndex(int32 LODIndex, int32 SectionIndex, int32 NewMaterialIndex)
{
}

int32 FConstStaticMeshAdapter::AddMaterial(UMaterialInterface* Material)
{
	return INDEX_NONE;
}

int32 FConstStaticMeshAdapter::AddMaterial(UMaterialInterface* Material, const FName& SlotName, const FName& ImportedSlotName)
{
	return INDEX_NONE;
}

void FConstStaticMeshAdapter::UpdateUVChannelData()
{
}

bool FConstStaticMeshAdapter::IsAsset() const
{
	return true;
}

int32 FConstStaticMeshAdapter::LightmapUVIndex() const
{
	return StaticMesh->GetLightMapCoordinateIndex();
}

FBoxSphereBounds FConstStaticMeshAdapter::GetBounds() const
{
	return StaticMesh->GetBounds();
}

TextureCompressionSettings FMagicMeshSectionMergerLibrary::GetCompressionSetting(const EMaterialProperty Prop)
{
	switch (Prop)
	{
		case MP_Opacity:
		case MP_OpacityMask:
		case MP_Metallic:
		case MP_PixelDepthOffset:
		case MP_Specular:
		case MP_Roughness:
			return TextureCompressionSettings::TC_Masks;
		case MP_Normal:
		case MP_Tangent:
			return TextureCompressionSettings::TC_Normalmap;
		default: return TC_Default;
	}
};

void FMagicMeshSectionMergerLibrary::TransferOutputToFlatMaterials(const TArray<FMaterialData>& InMaterialData, TArray<FBakeOutput>& InOutBakeOutputs, TArray<FFlattenMaterial>& OutFlattenedMaterials)
{
	OutFlattenedMaterials.SetNum(InOutBakeOutputs.Num());

	for (int32 OutputIndex = 0; OutputIndex < InOutBakeOutputs.Num(); ++OutputIndex)
	{
		FBakeOutput& Output = InOutBakeOutputs[OutputIndex];
		const FMaterialData& MaterialInfo = InMaterialData[OutputIndex];

		FFlattenMaterial& Material = OutFlattenedMaterials[OutputIndex];

		for (TPair<EMaterialProperty, FIntPoint> SizePair : Output.PropertySizes)
		{
			EFlattenMaterialProperties OldProperty = ToFlattenProperty(SizePair.Key);
			if (ensure(OldProperty != EFlattenMaterialProperties::NumFlattenMaterialProperties))
			{
				Material.SetPropertySize(OldProperty, SizePair.Value);
				Material.GetPropertySamples(OldProperty) = MoveTemp(Output.PropertyData[SizePair.Key]);
			}
		}

		Material.bDitheredLODTransition = MaterialInfo.Material->IsDitheredLODTransition();
		Material.BlendMode = BLEND_Opaque;
		Material.bTwoSided = MaterialInfo.Material->IsTwoSided();
		Material.EmissiveScale = Output.EmissiveScale;
	}
}

EMaterialProperty FMagicMeshSectionMergerLibrary::ToMaterialProperty(EFlattenMaterialProperties FlattenProperty)
{
	switch (FlattenProperty)
	{
		case EFlattenMaterialProperties::Diffuse: return EMaterialProperty::MP_BaseColor;
		case EFlattenMaterialProperties::Metallic: return EMaterialProperty::MP_Metallic;
		case EFlattenMaterialProperties::Specular: return EMaterialProperty::MP_Specular;
		case EFlattenMaterialProperties::Roughness: return EMaterialProperty::MP_Roughness;
		case EFlattenMaterialProperties::Anisotropy: return EMaterialProperty::MP_Anisotropy;
		case EFlattenMaterialProperties::Normal: return EMaterialProperty::MP_Normal;
		case EFlattenMaterialProperties::Tangent: return EMaterialProperty::MP_Tangent;
		case EFlattenMaterialProperties::Opacity: return EMaterialProperty::MP_Opacity;
		case EFlattenMaterialProperties::Emissive: return EMaterialProperty::MP_EmissiveColor;
		case EFlattenMaterialProperties::OpacityMask: return EMaterialProperty::MP_OpacityMask;
		case EFlattenMaterialProperties::AmbientOcclusion: return EMaterialProperty::MP_AmbientOcclusion;
		default: check(0);
			return MP_BaseColor;
	}
}

EFlattenMaterialProperties FMagicMeshSectionMergerLibrary::ToFlattenProperty(EMaterialProperty MaterialProperty)
{
	switch (MaterialProperty)
	{
		case EMaterialProperty::MP_BaseColor: return EFlattenMaterialProperties::Diffuse;
		case EMaterialProperty::MP_Metallic: return EFlattenMaterialProperties::Metallic;
		case EMaterialProperty::MP_Specular: return EFlattenMaterialProperties::Specular;
		case EMaterialProperty::MP_Roughness: return EFlattenMaterialProperties::Roughness;
		case EMaterialProperty::MP_Anisotropy: return EFlattenMaterialProperties::Anisotropy;
		case EMaterialProperty::MP_Normal: return EFlattenMaterialProperties::Normal;
		case EMaterialProperty::MP_Tangent: return EFlattenMaterialProperties::Tangent;
		case EMaterialProperty::MP_Opacity: return EFlattenMaterialProperties::Opacity;
		case EMaterialProperty::MP_EmissiveColor: return EFlattenMaterialProperties::Emissive;
		case EMaterialProperty::MP_OpacityMask: return EFlattenMaterialProperties::OpacityMask;
		case EMaterialProperty::MP_AmbientOcclusion: return EFlattenMaterialProperties::AmbientOcclusion;
		default: return EFlattenMaterialProperties::NumFlattenMaterialProperties;
	}
}

UMaterialOptions* FMagicMeshSectionMergerLibrary::PopulateMaterialOptions(const FMaterialProxySettings& MaterialSettings)
{
	UMaterialOptions* MaterialOptions = DuplicateObject(GetMutableDefault<UMaterialOptions>(), GetTransientPackage());
	MaterialOptions->Properties.Empty();
	MaterialOptions->TextureSize = MaterialSettings.TextureSize;

	FPropertyEntry Property;
	PopulatePropertyEntry(MaterialSettings, MP_BaseColor, Property);
	MaterialOptions->Properties.Add(Property);

	PopulatePropertyEntry(MaterialSettings, MP_Specular, Property);
	if (MaterialSettings.bSpecularMap)
		MaterialOptions->Properties.Add(Property);

	PopulatePropertyEntry(MaterialSettings, MP_Roughness, Property);
	if (MaterialSettings.bRoughnessMap)
		MaterialOptions->Properties.Add(Property);

	PopulatePropertyEntry(MaterialSettings, MP_Anisotropy, Property);
	if (MaterialSettings.bAnisotropyMap)
	{
		MaterialOptions->Properties.Add(Property);
	}

	PopulatePropertyEntry(MaterialSettings, MP_Metallic, Property);
	if (MaterialSettings.bMetallicMap)
		MaterialOptions->Properties.Add(Property);

	PopulatePropertyEntry(MaterialSettings, MP_Normal, Property);
	if (MaterialSettings.bNormalMap)
		MaterialOptions->Properties.Add(Property);

	PopulatePropertyEntry(MaterialSettings, MP_Tangent, Property);
	if (MaterialSettings.bTangentMap)
	{
		MaterialOptions->Properties.Add(Property);
	}

	PopulatePropertyEntry(MaterialSettings, MP_Opacity, Property);
	if (MaterialSettings.bOpacityMap)
		MaterialOptions->Properties.Add(Property);

	PopulatePropertyEntry(MaterialSettings, MP_OpacityMask, Property);
	if (MaterialSettings.bOpacityMaskMap)
		MaterialOptions->Properties.Add(Property);

	PopulatePropertyEntry(MaterialSettings, MP_EmissiveColor, Property);
	if (MaterialSettings.bEmissiveMap)
		MaterialOptions->Properties.Add(Property);

	PopulatePropertyEntry(MaterialSettings, MP_AmbientOcclusion, Property);
	if (MaterialSettings.bAmbientOcclusionMap)
		MaterialOptions->Properties.Add(Property);

	return MaterialOptions;
}

void FMagicMeshSectionMergerLibrary::PopulatePropertyEntry(const FMaterialProxySettings& MaterialSettings, EMaterialProperty MaterialProperty, FPropertyEntry& InOutPropertyEntry)
{
	InOutPropertyEntry.Property = MaterialProperty;
	switch (MaterialSettings.TextureSizingType)
	{
		/** Set property output size to unique per-property user set sizes */
		case TextureSizingType_UseManualOverrideTextureSize:
		{
			InOutPropertyEntry.bUseCustomSize = true;
			InOutPropertyEntry.CustomSize = [MaterialSettings, MaterialProperty]() -> FIntPoint
			{
				switch (MaterialProperty)
				{
					case MP_BaseColor: return MaterialSettings.DiffuseTextureSize;
					case MP_Specular: return MaterialSettings.SpecularTextureSize;
					case MP_Roughness: return MaterialSettings.RoughnessTextureSize;
					case MP_Anisotropy: return MaterialSettings.AnisotropyTextureSize;
					case MP_Metallic: return MaterialSettings.MetallicTextureSize;
					case MP_Normal: return MaterialSettings.NormalTextureSize;
					case MP_Tangent: return MaterialSettings.TangentTextureSize;
					case MP_Opacity: return MaterialSettings.OpacityTextureSize;
					case MP_OpacityMask: return MaterialSettings.OpacityMaskTextureSize;
					case MP_EmissiveColor: return MaterialSettings.EmissiveTextureSize;
					case MP_AmbientOcclusion: return MaterialSettings.AmbientOcclusionTextureSize;
					default:
					{
						checkf(false, TEXT("Invalid Material Property"));
						return FIntPoint();
					}
				}
			}();

			break;
		}
		/** Set property output size to biased values off the TextureSize value (Normal at fullres, Diffuse at halfres, and anything else at quarter res */
		case TextureSizingType_UseAutomaticBiasedSizes:
		{
			const FIntPoint FullRes = MaterialSettings.TextureSize;
			const FIntPoint HalfRes = FIntPoint(FMath::Max(8, FullRes.X >> 1), FMath::Max(8, FullRes.Y >> 1));
			const FIntPoint QuarterRes = FIntPoint(FMath::Max(4, FullRes.X >> 2), FMath::Max(4, FullRes.Y >> 2));

			InOutPropertyEntry.bUseCustomSize = true;
			InOutPropertyEntry.CustomSize = [FullRes, HalfRes, QuarterRes, MaterialProperty]() -> FIntPoint
			{
				switch (MaterialProperty)
				{
					case MP_Normal: return FullRes;
					case MP_Tangent: return HalfRes;
					case MP_BaseColor: return HalfRes;
					case MP_Specular: return QuarterRes;
					case MP_Roughness: return QuarterRes;
					case MP_Anisotropy: return QuarterRes;
					case MP_Metallic: return QuarterRes;
					case MP_Opacity: return QuarterRes;
					case MP_OpacityMask: return QuarterRes;
					case MP_EmissiveColor: return QuarterRes;
					case MP_AmbientOcclusion: return QuarterRes;
					default:
					{
						checkf(false, TEXT("Invalid Material Property"));
						return FIntPoint();
					}
				}
			}();

			break;
		}
		/** Set all sizes to TextureSize */
		case TextureSizingType_UseSingleTextureSize:
		case TextureSizingType_UseSimplygonAutomaticSizing:
		{
			InOutPropertyEntry.bUseCustomSize = false;
			InOutPropertyEntry.CustomSize = MaterialSettings.TextureSize;
			break;
		}

		default:
			UE_LOG(LogMagicSectionMerge, Error, TEXT("Unsupported TextureSizingType value. You should resolve the material texture size first with ResolveTextureSize()"));
	}
	/** Check whether or not a constant value should be used for this property */
	InOutPropertyEntry.bUseConstantValue = [MaterialSettings, MaterialProperty]() -> bool
	{
		switch (MaterialProperty)
		{
			case MP_BaseColor: return false;
			case MP_Normal: return !MaterialSettings.bNormalMap;
			case MP_Tangent: return !MaterialSettings.bTangentMap;
			case MP_Specular: return !MaterialSettings.bSpecularMap;
			case MP_Roughness: return !MaterialSettings.bRoughnessMap;
			case MP_Anisotropy: return !MaterialSettings.bAnisotropyMap;
			case MP_Metallic: return !MaterialSettings.bMetallicMap;
			case MP_Opacity: return !MaterialSettings.bOpacityMap;
			case MP_OpacityMask: return !MaterialSettings.bOpacityMaskMap;
			case MP_EmissiveColor: return !MaterialSettings.bEmissiveMap;
			case MP_AmbientOcclusion: return !MaterialSettings.bAmbientOcclusionMap;
			default:
			{
				checkf(false, TEXT("Invalid Material Property"));
				return false;
			}
		}
	}();
	/** Set the value if a constant value should be used for this property */
	InOutPropertyEntry.ConstantValue = [MaterialSettings, MaterialProperty]() -> float
	{
		switch (MaterialProperty)
		{
			case MP_BaseColor: return 1.0f;
			case MP_Normal: return 1.0f;
			case MP_Tangent: return 1.0f;
			case MP_Specular: return MaterialSettings.SpecularConstant;
			case MP_Roughness: return MaterialSettings.RoughnessConstant;
			case MP_Anisotropy: return MaterialSettings.AnisotropyConstant;
			case MP_Metallic: return MaterialSettings.MetallicConstant;
			case MP_Opacity: return MaterialSettings.OpacityConstant;
			case MP_OpacityMask: return MaterialSettings.OpacityMaskConstant;
			case MP_EmissiveColor: return 0.0f;
			case MP_AmbientOcclusion: return MaterialSettings.AmbientOcclusionConstant;
			default:
			{
				checkf(false, TEXT("Invalid Material Property"));
				return 1.0f;
			}
		}
	}();
}

void FMagicMeshSectionMergerLibrary::CopyTextureRect(const FColor* Src, const FIntPoint& SrcSize, FColor* Dst, const FIntPoint& DstSize, const FIntPoint& DstPos, bool bCopyOnlyMaskedPixels)
{
	const int32 RowLength = SrcSize.X * sizeof(FColor);
	FColor* RowDst = Dst + DstSize.X * DstPos.Y;
	const FColor* RowSrc = Src;
	if (bCopyOnlyMaskedPixels)
	{
		for (int32 RowIdx = 0; RowIdx < SrcSize.Y; ++RowIdx)
		{
			for (int32 ColIdx = 0; ColIdx < SrcSize.X; ++ColIdx)
			{
				if (RowSrc[ColIdx] != FColor::Magenta)
				{
					RowDst[DstPos.X + ColIdx] = RowSrc[ColIdx];
				}
			}

			RowDst += DstSize.X;
			RowSrc += SrcSize.X;
		}
	}
	else
	{
		for (int32 RowIdx = 0; RowIdx < SrcSize.Y; ++RowIdx)
		{
			FMemory::Memcpy(RowDst + DstPos.X, RowSrc, RowLength);
			RowDst += DstSize.X;
			RowSrc += SrcSize.X;
		}
	}
}

void FMagicMeshSectionMergerLibrary::SetTextureRect(const FColor& ColorValue, const FIntPoint& SrcSize, FColor* Dst, const FIntPoint& DstSize, const FIntPoint& DstPos)
{
	FColor* RowDst = Dst + DstSize.X * DstPos.Y;

	for (int32 RowIdx = 0; RowIdx < SrcSize.Y; ++RowIdx)
	{
		for (int32 ColIdx = 0; ColIdx < SrcSize.X; ++ColIdx)
		{
			RowDst[DstPos.X + ColIdx] = ColorValue;
		}

		RowDst += DstSize.X;
	}
}

FIntPoint FMagicMeshSectionMergerLibrary::ConditionalImageResize(const FIntPoint& SrcSize, const FIntPoint& DesiredSize, TArray<FColor>& InOutImage, bool bLinearSpace)
{
	const int32 NumDesiredSamples = DesiredSize.X * DesiredSize.Y;
	if (InOutImage.Num() && InOutImage.Num() != NumDesiredSamples)
	{
		check(InOutImage.Num() == SrcSize.X*SrcSize.Y);
		TArray<FColor> OutImage;
		if (NumDesiredSamples > 0)
		{
			FImageUtils::ImageResize(SrcSize.X, SrcSize.Y, InOutImage, DesiredSize.X, DesiredSize.Y, OutImage, bLinearSpace);
		}
		Exchange(InOutImage, OutImage);
		return DesiredSize;
	}

	return SrcSize;
}

void FMagicMeshSectionMergerLibrary::FlattenAndSaveTextures
(
	const TMap<int32, TArray<UTexture2D*>>& Textures
	, const TMap<int32, FBox2D>& InSectionBoxes
	, int32 InGutter
	, bool bCopyOnlyMaskedPixels
	, const FIntPoint& OutTextureSize
	, const FString& PathName
	, TMap<int32, FUVOffsetScalePair>& OutUVTransformsPerSection
)
{
	const FAssetToolsModule& AssetToolsModule = FModuleManager::LoadModuleChecked<FAssetToolsModule>("AssetTools");
	TArray<UObject*> CreatedTextures;

	int32 MaxTextures = 0;
	for (const TPair<int32, TArray<UTexture2D*>>& SecAndTextures : Textures)
	{
		MaxTextures = FMath::Max(MaxTextures, SecAndTextures.Value.Num());
	}

	for (int32 TextureIndex = 0; TextureIndex < MaxTextures; TextureIndex++)
	{
		TArray<FColor> OutSamplesForCombinedTexture;
		OutSamplesForCombinedTexture.Reserve(OutTextureSize.X * OutTextureSize.Y);
		OutSamplesForCombinedTexture.SetNumUninitialized(OutTextureSize.X * OutTextureSize.Y);
		// Fill with magenta (as we will be box blurring this later)
		for (FColor& SampleColor : OutSamplesForCombinedTexture)
		{
			SampleColor = FColor(255, 0, 255);
		}

		FVector2D Gutter2D((float)InGutter, (float)InGutter);

		TArray<TPair<int32, UTexture2D*>> SectionTexturesAtTextureIndex;
		TArray<int32> Sections;
		Textures.GenerateKeyArray(Sections);

		// now for each section grab the corresponding texture to this texture index
		for (int32 Sec : Sections)
		{
			if (Textures[Sec].IsValidIndex(TextureIndex) && Textures[Sec][TextureIndex] != nullptr)
			{
				SectionTexturesAtTextureIndex.Add({Sec, Textures[Sec][TextureIndex]});
			}
			else
			{
				//add blank black tex
				SectionTexturesAtTextureIndex.Add({Sec, GetBlackTexture()});
			}
		}

		for (const TPair<int32, UTexture2D*>& Tex : SectionTexturesAtTextureIndex)
		{
			int32 SecIdx = Tex.Key;
			const FBox2D MaterialBox = InSectionBoxes.FindChecked(SecIdx);
			const FIntPoint& InputSize = FIntPoint(Tex.Value->GetSizeX(), Tex.Value->GetSizeY());
			TArray<FColor> InputSamples = GetColorDataFromTexture2D(Tex.Value);
			// Resize material to match output (area) size
			FIntPoint OutputSize = FIntPoint((OutTextureSize.X * MaterialBox.GetSize().X) - (InGutter * 2), (OutTextureSize.Y * MaterialBox.GetSize().Y) - (InGutter * 2));
			ConditionalImageResize(InputSize, OutputSize, InputSamples, false);

			// Copy material data to the merged 'atlas' texture
			FIntPoint OutputPosition = FIntPoint((OutTextureSize.X * MaterialBox.Min.X) + InGutter, (OutTextureSize.Y * MaterialBox.Min.Y) + InGutter);
			CopyTextureRect(InputSamples.GetData(), OutputSize, OutSamplesForCombinedTexture.GetData(), OutTextureSize, OutputPosition, bCopyOnlyMaskedPixels);

			// Set the UV tranforms only once per section
			if (!OutUVTransformsPerSection.Contains(SecIdx))
			{
				FUVOffsetScalePair UVTransform;
				UVTransform.Key = MaterialBox.Min + (Gutter2D / FVector2D(OutTextureSize));
				UVTransform.Value = MaterialBox.GetSize() - ((Gutter2D * 2.0f) / FVector2D(OutTextureSize));
				OutUVTransformsPerSection.Add(SecIdx, UVTransform);
			}
		}

		FMaterialBakingHelpers::PerformUVBorderSmear(OutSamplesForCombinedTexture, OutTextureSize.X, OutTextureSize.Y);

		// now turn OutSamplesForCombinedTexture into a texture
		FCreateTexture2DParameters CreateParams;
		CreateParams.TextureGroup = TEXTUREGROUP_World;
		CreateParams.CompressionSettings = TextureCompressionSettings::TC_Default;
		CreateParams.bSRGB = true;
		CreateParams.bVirtualTexture = false;
		const FString PackagePath = FPaths::GetPath(PathName) + "/TX_" + FString::FromInt(TextureIndex);
		FString OutAssetName;
		FString OutPackageName;
		AssetToolsModule.Get().CreateUniqueAssetName(PackagePath, TEXT(""), OutPackageName, OutAssetName);
		UPackage* Package = CreatePackage(*OutPackageName);
		UTexture2D* Texture = FMaterialUtilities::CreateTexture(Package, OutPackageName, OutTextureSize, OutSamplesForCombinedTexture, CreateParams, RF_Public | RF_Standalone);
		Texture->MarkPackageDirty();
		CreatedTextures.Add(Texture);
	}
	const FContentBrowserModule& ContentBrowserModule = FModuleManager::LoadModuleChecked<FContentBrowserModule>("ContentBrowser");

	ContentBrowserModule.Get().SyncBrowserToAssets(CreatedTextures);
}

void FMagicMeshSectionMergerLibrary::FlattenBinnedMaterials
(
	TArray<struct FFlattenMaterial>& InMaterialList
	, const TArray<FBox2D>& InMaterialBoxes
	, int32 InGutter
	, bool bCopyOnlyMaskedPixels
	, FFlattenMaterial& OutMergedMaterial
	, TArray<FUVOffsetScalePair>& OutUVTransforms
)
{
	// Fill output UV transforms with invalid values
	OutUVTransforms.SetNumZeroed(InMaterialList.Num());

	// Flatten emissive scale across all incoming materials
	OutMergedMaterial.EmissiveScale = FlattenEmissivescale(InMaterialList);

	// Merge all material properties
	for (int32 Index = 0; Index < (int32)EFlattenMaterialProperties::NumFlattenMaterialProperties; ++Index)
	{
		const EFlattenMaterialProperties Property = (EFlattenMaterialProperties)Index;
		const FIntPoint& OutTextureSize = OutMergedMaterial.GetPropertySize(Property);
		if (OutTextureSize != FIntPoint::ZeroValue)
		{
			TArray<FColor>& OutSamples = OutMergedMaterial.GetPropertySamples(Property);
			OutSamples.Reserve(OutTextureSize.X * OutTextureSize.Y);
			OutSamples.SetNumUninitialized(OutTextureSize.X * OutTextureSize.Y);

			// Fill with magenta (as we will be box blurring this later)
			for (FColor& SampleColor : OutSamples)
			{
				SampleColor = FColor(255, 0, 255);
			}

			FVector2D Gutter2D((float)InGutter, (float)InGutter);
			bool bMaterialsWritten = false;
			for (int32 MaterialIndex = 0; MaterialIndex < InMaterialList.Num(); ++MaterialIndex)
			{
				// Determine output size and offset
				FFlattenMaterial& FlatMaterial = InMaterialList[MaterialIndex];
				OutMergedMaterial.bDitheredLODTransition |= FlatMaterial.bDitheredLODTransition;
				OutMergedMaterial.bTwoSided |= FlatMaterial.bTwoSided;

				if (FlatMaterial.DoesPropertyContainData(Property))
				{
					const FBox2D MaterialBox = InMaterialBoxes[MaterialIndex];
					const FIntPoint& InputSize = FlatMaterial.GetPropertySize(Property);
					TArray<FColor>& InputSamples = FlatMaterial.GetPropertySamples(Property);

					// Resize material to match output (area) size
					FIntPoint OutputSize = FIntPoint((OutTextureSize.X * MaterialBox.GetSize().X) - (InGutter * 2), (OutTextureSize.Y * MaterialBox.GetSize().Y) - (InGutter * 2));
					ConditionalImageResize(InputSize, OutputSize, InputSamples, false);

					// Copy material data to the merged 'atlas' texture
					FIntPoint OutputPosition = FIntPoint((OutTextureSize.X * MaterialBox.Min.X) + InGutter, (OutTextureSize.Y * MaterialBox.Min.Y) + InGutter);
					CopyTextureRect(InputSamples.GetData(), OutputSize, OutSamples.GetData(), OutTextureSize, OutputPosition, bCopyOnlyMaskedPixels);

					// Set the UV tranforms only once
					if (Index == 0)
					{
						FUVOffsetScalePair& UVTransform = OutUVTransforms[MaterialIndex];
						UVTransform.Key = MaterialBox.Min + (Gutter2D / FVector2D(OutTextureSize));
						UVTransform.Value = MaterialBox.GetSize() - ((Gutter2D * 2.0f) / FVector2D(OutTextureSize));
					}

					bMaterialsWritten = true;
				}
			}

			if (!bMaterialsWritten)
			{
				OutSamples.Empty();
				OutMergedMaterial.SetPropertySize(Property, FIntPoint(0, 0));
			}
			else
			{
				// Smear borders
				const FIntPoint PropertySize = OutMergedMaterial.GetPropertySize(Property);
				FMaterialBakingHelpers::PerformUVBorderSmear(OutSamples, PropertySize.X, PropertySize.Y);
			}
		}
	}
}


// modified version of FMaterialUtilities::GeneratedBinnedTextureSquares
void GeneratedBinnedTextureSquaresForSections(const FVector2D DestinationSize, TMap<int32, float>& InSectionWeights, TMap<int32, FBox2D>& OutBoxes)
{
	typedef FBox2D FTextureArea;
	struct FWeightedTexture
	{
		FTextureArea Area;
		int32 SectionIndex;
		float Weight;
	};

	TArray<FWeightedTexture> WeightedTextures;
	const float TotalArea = DestinationSize.X * DestinationSize.Y;
	// Generate textures with their size calculated according to their weight
	for (auto SecAndWeight : InSectionWeights)
	//for (int32 WeightIndex = 0; WeightIndex < InTexureWeights.Num(); ++WeightIndex)
	{
		const float Weight = SecAndWeight.Value;
		FWeightedTexture Texture;
		float TextureSize = FMath::Sqrt(TotalArea * Weight);
		Texture.Area = FTextureArea(FVector2D(0.0f, 0.0f), FVector2D(TextureSize, TextureSize));
		Texture.SectionIndex = SecAndWeight.Key;
		Texture.Weight = Weight;
		WeightedTextures.Add(Texture);
	}

	// Sort textures by their weight (high to low) which influences the insert order
	WeightedTextures.Sort([](const FWeightedTexture& One, const FWeightedTexture& Two) { return One.Weight > Two.Weight; });

	TArray<FWeightedTexture> InsertedTextures;
	typedef FBox2D FUnusedArea;
	TArray<FUnusedArea> UnusedAreas;

	bool bSuccess = true;
	do
	{
		// Reset state
		bSuccess = true;
		UnusedAreas.Empty();
		InsertedTextures.Empty();
		FUnusedArea StartArea(FVector2D(0, 0), DestinationSize);
		UnusedAreas.Add(StartArea);

		for (const FWeightedTexture& Texture : WeightedTextures)
		{
			int32 BestAreaIndex = -1;
			float RemainingArea = FLT_MAX;
			FVector2D TextureSize = Texture.Area.GetSize();
			float TextureSurface = TextureSize.X * TextureSize.Y;

			// Find best area to insert this texture in (determined by tightest fit)
			for (int32 AreaIndex = 0; AreaIndex < UnusedAreas.Num(); ++AreaIndex)
			{
				const FUnusedArea& UnusedArea = UnusedAreas[AreaIndex];
				if (UnusedArea.GetSize().ComponentwiseAllGreaterOrEqual(TextureSize))
				{
					const float Remainder = UnusedArea.GetArea() - TextureSurface;
					if (Remainder < RemainingArea && Remainder >= 0)
					{
						BestAreaIndex = AreaIndex;
						RemainingArea = Remainder;
					}
				}
			}

			// Insert the texture in case we found an appropriate area
			if (BestAreaIndex != -1)
			{
				FUnusedArea& UnusedArea = UnusedAreas[BestAreaIndex];
				FVector2D UnusedSize = UnusedArea.GetSize();

				// Push back texture
				FWeightedTexture WeightedTexture;
				WeightedTexture.Area = FTextureArea(UnusedArea.Min, UnusedArea.Min + TextureSize);
				WeightedTexture.SectionIndex = Texture.SectionIndex;
				InsertedTextures.Add(WeightedTexture);

				// Generate two new resulting unused areas from splitting up the result
				/*
					___________
					|	  |   |
					|	  | V |
					|_____|   |
					|  H  |   |
					|_____|___|
				*/
				FUnusedArea HorizontalArea, VerticalArea;
				HorizontalArea.Min.X = UnusedArea.Min.X;
				HorizontalArea.Min.Y = UnusedArea.Min.Y + TextureSize.Y;
				HorizontalArea.Max.X = HorizontalArea.Min.X + TextureSize.X;
				HorizontalArea.Max.Y = HorizontalArea.Min.Y + (UnusedSize.Y - TextureSize.Y);

				VerticalArea.Min.X = UnusedArea.Min.X + TextureSize.X;
				VerticalArea.Min.Y = UnusedArea.Min.Y;
				VerticalArea.Max.X = VerticalArea.Min.X + (UnusedSize.X - TextureSize.X);
				VerticalArea.Max.Y = UnusedSize.Y;

				// Append valid new areas to list (replace original one with either one of the new ones)
				const bool bValidHorizontal = HorizontalArea.GetArea() > 0.0f;
				const bool bValidVertical = VerticalArea.GetArea() > 0.0f;
				if (bValidVertical && bValidHorizontal)
				{
					UnusedAreas[BestAreaIndex] = HorizontalArea;
					UnusedAreas.Add(VerticalArea);
				}
				else if (bValidVertical)
				{
					UnusedAreas[BestAreaIndex] = VerticalArea;
				}
				else if (bValidHorizontal)
				{
					UnusedAreas[BestAreaIndex] = HorizontalArea;
				}
				else
				{
					// Make sure we remove the area entry
					UnusedAreas.RemoveAtSwap(BestAreaIndex);
				}
			}
			else
			{
				bSuccess = false;
				break;
			}
		}

		// This means we failed to find a fit, in this case we resize the textures and try again until we find one
		if (bSuccess == false)
		{
			for (FWeightedTexture& Texture : WeightedTextures)
			{
				Texture.Area.Max *= .99f;
			}
		}
	}
	while (!bSuccess);

	// Now generate boxes

	// Generate boxes according to the inserted textures
	for (const FWeightedTexture& Texture : InsertedTextures)
	{
		FBox2D& Box = OutBoxes.Add(Texture.SectionIndex);
		Box = Texture.Area;
	}
}

void FMagicMeshSectionMergerLibrary::MergeFlattenedMaterials(TArray<FFlattenMaterial>& InMaterialList, int32 InGutter, FFlattenMaterial& OutMergedMaterial, TArray<FUVOffsetScalePair>& OutUVTransforms)
{
	// Fill output UV transforms with invalid values
	OutUVTransforms.SetNumZeroed(InMaterialList.Num());

	const int32 AtlasGridSize = FMath::CeilToInt(FMath::Sqrt(static_cast<float>(InMaterialList.Num())));
	OutMergedMaterial.EmissiveScale = FlattenEmissivescale(InMaterialList);

	for (int32 PropertyIndex = 0; PropertyIndex < (int32)EFlattenMaterialProperties::NumFlattenMaterialProperties; ++PropertyIndex)
	{
		const EFlattenMaterialProperties Property = (EFlattenMaterialProperties)PropertyIndex;
		if (OutMergedMaterial.ShouldGenerateDataForProperty(Property))
		{
			const FIntPoint AtlasTextureSize = OutMergedMaterial.GetPropertySize(Property);
			const FIntPoint ExportTextureSize = AtlasTextureSize / AtlasGridSize;
			const int32 AtlasNumSamples = AtlasTextureSize.X * AtlasTextureSize.Y;
			check(OutMergedMaterial.GetPropertySize(Property) == AtlasTextureSize);
			TArray<FColor>& Samples = OutMergedMaterial.GetPropertySamples(Property);
			Samples.SetNumUninitialized(AtlasNumSamples);

			// Fill with magenta (as we will be box blurring this later)
			for (FColor& SampleColor : Samples)
			{
				SampleColor = FColor(255, 0, 255);
			}
		}
	}

	int32 AtlasRowIdx = 0;
	int32 AtlasColIdx = 0;
	FIntPoint Gutter(InGutter, InGutter);
	FIntPoint DoubleGutter(InGutter * 2, InGutter * 2);
	FIntPoint GlobalAtlasTargetPos = Gutter;

	bool bSamplesWritten[(uint32)EFlattenMaterialProperties::NumFlattenMaterialProperties];
	FMemory::Memset(bSamplesWritten, 0);

	// Used to calculate UV transforms
	const FIntPoint GlobalAtlasTextureSize = OutMergedMaterial.GetPropertySize(EFlattenMaterialProperties::Diffuse);
	const FIntPoint GlobalExportTextureSize = (GlobalAtlasTextureSize / AtlasGridSize) - DoubleGutter;
	const FIntPoint GlobalExportEntrySize = (GlobalAtlasTextureSize / AtlasGridSize);

	// Flatten all materials and merge them into one material using texture atlases
	for (int32 MatIdx = 0; MatIdx < InMaterialList.Num(); ++MatIdx)
	{
		FFlattenMaterial& FlatMaterial = InMaterialList[MatIdx];
		OutMergedMaterial.bTwoSided |= FlatMaterial.bTwoSided;
		OutMergedMaterial.bDitheredLODTransition = FlatMaterial.bDitheredLODTransition;

		for (int32 PropertyIndex = 0; PropertyIndex < (int32)EFlattenMaterialProperties::NumFlattenMaterialProperties; ++PropertyIndex)
		{
			const EFlattenMaterialProperties Property = (EFlattenMaterialProperties)PropertyIndex;
			const FIntPoint PropertyTextureSize = OutMergedMaterial.GetPropertySize(Property);
			const int32 NumPropertySamples = PropertyTextureSize.X * PropertyTextureSize.Y;

			const FIntPoint PropertyAtlasTextureSize = (PropertyTextureSize / AtlasGridSize) - DoubleGutter;
			const FIntPoint PropertyAtlasEntrySize = (PropertyTextureSize / AtlasGridSize);
			const FIntPoint AtlasTargetPos((AtlasColIdx * PropertyAtlasEntrySize.X) + InGutter, (AtlasRowIdx * PropertyAtlasEntrySize.Y) + InGutter);

			if (OutMergedMaterial.ShouldGenerateDataForProperty(Property) && FlatMaterial.DoesPropertyContainData(Property))
			{
				TArray<FColor>& SourceSamples = FlatMaterial.GetPropertySamples(Property);
				TArray<FColor>& TargetSamples = OutMergedMaterial.GetPropertySamples(Property);
				if (FlatMaterial.IsPropertyConstant(Property))
				{
					SetTextureRect(SourceSamples[0], PropertyAtlasTextureSize, TargetSamples.GetData(), PropertyTextureSize, AtlasTargetPos);
				}
				else
				{
					FIntPoint PropertySize = FlatMaterial.GetPropertySize(Property);
					PropertySize = ConditionalImageResize(PropertySize, PropertyAtlasTextureSize, SourceSamples, false);
					CopyTextureRect(SourceSamples.GetData(), PropertyAtlasTextureSize, TargetSamples.GetData(), PropertyTextureSize, AtlasTargetPos);
					FlatMaterial.SetPropertySize(Property, PropertySize);
				}

				bSamplesWritten[PropertyIndex] |= true;
			}
		}

		check(OutUVTransforms.IsValidIndex(MatIdx));

		// Offset
		OutUVTransforms[MatIdx].Key = FVector2D
		(
			(float)GlobalAtlasTargetPos.X / GlobalAtlasTextureSize.X
			, (float)GlobalAtlasTargetPos.Y / GlobalAtlasTextureSize.Y
		);

		// Scale
		OutUVTransforms[MatIdx].Value = FVector2D
		(
			(float)GlobalExportTextureSize.X / GlobalAtlasTextureSize.X
			, (float)GlobalExportTextureSize.Y / GlobalAtlasTextureSize.Y
		);

		AtlasColIdx++;
		if (AtlasColIdx >= AtlasGridSize)
		{
			AtlasColIdx = 0;
			AtlasRowIdx++;
		}

		GlobalAtlasTargetPos = FIntPoint((AtlasColIdx * GlobalExportEntrySize.X) + InGutter, (AtlasRowIdx * GlobalExportEntrySize.Y) + InGutter);
	}

	// Check if some properties weren't populated with data (which means we can empty them out)
	for (int32 PropertyIndex = 0; PropertyIndex < (int32)EFlattenMaterialProperties::NumFlattenMaterialProperties; ++PropertyIndex)
	{
		EFlattenMaterialProperties Property = (EFlattenMaterialProperties)PropertyIndex;
		if (!bSamplesWritten[PropertyIndex])
		{
			OutMergedMaterial.GetPropertySamples(Property).Empty();
			OutMergedMaterial.SetPropertySize(Property, FIntPoint(0, 0));
		}
		else
		{
			// Smear borders
			const FIntPoint PropertySize = OutMergedMaterial.GetPropertySize(Property);
			FMaterialBakingHelpers::PerformUVBorderSmear(OutMergedMaterial.GetPropertySamples(Property), PropertySize.X, PropertySize.Y);
		}
	}
}

void FMagicMeshSectionMergerLibrary::UpdateFinalMaterials
(
	UStreamableRenderAsset* Mesh
	, const TArray<UMaterialInterface*>& UniqueMaterials
	, const FCustomMeshMergeDataTracker& DataTracker
	, const TArray<UMaterialInterface*>& LodMaterialsToKeep
	, const TMap<int32, TMap<int32, UMaterialInterface*>>& SectionToMaterialBackupPerLOD
	, const int32 ForLodIdx
	, const int32 GeneratedFromLod
)
{
	USkeletalMesh* SkMesh = Cast<USkeletalMesh>(Mesh);
	UStaticMesh* StaticMesh = Cast<UStaticMesh>(Mesh);

	auto IsMaterialSlotNameUnique = [&SkMesh, &StaticMesh](const FName MaterialSlotName)
	{
		if (SkMesh)
		{
			for (const FSkeletalMaterial& SkeletalMaterial : SkMesh->GetMaterials())
			{
				if (SkeletalMaterial.MaterialSlotName == MaterialSlotName)
				{
					return false;
				}
			}
		}
		else
		{
			for (const FStaticMaterial& StaticMaterial : StaticMesh->GetStaticMaterials())
			{
				if (StaticMaterial.ImportedMaterialSlotName == MaterialSlotName)
				{
					return false;
				}
			}
		}
		return true;
	};

	if (SkMesh)
	{
		SkMesh->GetMaterials() = SkMesh->GetMaterials().FilterByPredicate([LodMaterialsToKeep](const FSkeletalMaterial& Mat) { return LodMaterialsToKeep.Contains(Mat.MaterialInterface); });
		for (auto& M : SkMesh->GetMaterials())
		{
			// set them to none so that the build process uses the SlotName instead of imported slotName
			M.ImportedMaterialSlotName = NAME_None;
		}
	}
	else if (StaticMesh)
	{
		StaticMesh->GetStaticMaterials() = StaticMesh->GetStaticMaterials().FilterByPredicate([LodMaterialsToKeep](const FStaticMaterial& Mat) { return LodMaterialsToKeep.Contains(Mat.MaterialInterface); });
		for (auto& M : StaticMesh->GetStaticMaterials())
		{
			// set them to none so that the build process uses the SlotName instead of imported slotName
			M.ImportedMaterialSlotName = NAME_None;
		}
	}


	for (UMaterialInterface* Material : UniqueMaterials)
	{
		if (Material && !Material->IsAsset())
		{
			Material = nullptr; // do not save non-asset materials
		}

		const int32 NumOfThisMaterialToAdd = UniqueMaterials.FilterByPredicate([&Material](const UMaterialInterface* M) { return Material == M; }).Num();

		if (SkMesh)
		{
			const int32 NumOfThisMaterialInMeshAlready = SkMesh->GetMaterials().FilterByPredicate([&Material](const FSkeletalMaterial& M) { return Material == M.MaterialInterface; }).Num();
			const bool bAlreadyExists = NumOfThisMaterialInMeshAlready >= NumOfThisMaterialToAdd;
			if (bAlreadyExists) continue;
		}
		else if (StaticMesh)
		{
			const int32 NumOfThisMaterialInMeshAlready = StaticMesh->GetStaticMaterials().FilterByPredicate([&Material](const FStaticMaterial& M) { return Material == M.MaterialInterface; }).Num();
			const bool bAlreadyExists = NumOfThisMaterialInMeshAlready >= NumOfThisMaterialToAdd;
			if (bAlreadyExists) continue;
		}

		//Make sure we have unique slot name here	
		TArray<FName> PossibleSlotNames = DataTracker.GetPossibleSlotNamesForMaterial(Material);
		FName MaterialSlotName = PossibleSlotNames[0];
		int32 Counter = 0;

		while (!IsMaterialSlotNameUnique(MaterialSlotName))
		{
			Counter++;
			if (PossibleSlotNames.IsValidIndex(Counter))
			{
				MaterialSlotName = PossibleSlotNames[Counter];
			}
			else
			{
				MaterialSlotName = *(DataTracker.GetMaterialSlotName(Material).ToString() + TEXT("_") + FString::FromInt(Counter));
			}
		}

		if (SkMesh)
		{
			SkMesh->GetMaterials().Add(FSkeletalMaterial(Material, MaterialSlotName, NAME_None));
		}
		else
		{
			StaticMesh->GetStaticMaterials().Add(FStaticMaterial(Material, MaterialSlotName, NAME_None));
		}
	}

	// now remap the other sections since the material order has almost certainly changed...
	for (const TPair<int32, TMap<int32, UMaterialInterface*>>& LodBackup : SectionToMaterialBackupPerLOD)
	{
		const int32 LodIdx = LodBackup.Key;
		if (LodIdx == ForLodIdx)
		{
			continue;
		}
		RemapLODSectionsIfNeeded(Mesh, LodBackup.Value, LodIdx, false, GeneratedFromLod);
	}
}

void FMagicMeshSectionMergerLibrary::CommitStaticMeshLOD
(
	UStaticMesh* TargetMesh
	, const FCustomMeshMergeDataTracker& DataTracker
	, const FMeshDescription& MergedRawMesh
	, const FMeshMergingSettings& InSettings
	, const TArray<UMaterialInterface*>& UniqueMaterials
	, const int32 LodIdx
	, FMeshSectionInfoMap& OutStaticMeshSectionInfoMapForLod
)
{
	for (TConstLODIndexIterator Iterator = DataTracker.GetLODIndexIterator(); Iterator; ++Iterator)
	{
		const int32 LODIndex = *Iterator;
		check(LodIdx == LODIndex);

		TArray<uint32> UniqueMaterialIndices;
		const FMeshDescription& TargetRawMesh = MergedRawMesh;
		uint32 MaterialIndex = 0;
		for (FPolygonGroupID PolygonGroupID : TargetRawMesh.PolygonGroups().GetElementIDs())
		{
			//Skip empty group
			if (TargetRawMesh.GetPolygonGroupPolygonIDs(PolygonGroupID).Num() > 0)
			{
				if (PolygonGroupID.GetValue() < DataTracker.NumberOfUniqueSections())
				{
					UniqueMaterialIndices.AddUnique(PolygonGroupID.GetValue());
				}
				else
				{
					UniqueMaterialIndices.AddUnique(MaterialIndex);
				}
				MaterialIndex++;
			}
		}
		UniqueMaterialIndices.Sort();
		for (int32 Index = 0; Index < UniqueMaterialIndices.Num(); ++Index)
		{
			const int32 SectionIndex = UniqueMaterialIndices[Index];
			// unclear when this would not be the case, but it seems to be able to occur
			if (SectionIndex < DataTracker.NumberOfUniqueSections())
			{
				const FSectionInfo& StoredSectionInfo = DataTracker.GetSection(SectionIndex);
				FMeshSectionInfo SectionInfo;
				SectionInfo.bCastShadow = StoredSectionInfo.EnabledProperties.Contains(GET_MEMBER_NAME_CHECKED(FMeshSectionInfo, bCastShadow));
				SectionInfo.bEnableCollision = StoredSectionInfo.EnabledProperties.Contains(GET_MEMBER_NAME_CHECKED(FMeshSectionInfo, bEnableCollision));
				SectionInfo.MaterialIndex = UniqueMaterials.IndexOfByKey(StoredSectionInfo.Material);
				OutStaticMeshSectionInfoMapForLod.Set(LODIndex, Index, SectionInfo);
			}
		}
	}

	// Compute target lightmap channel for each LOD, by looking at the first empty UV channel
	const int32 LightMapUVChannel = [&]()
	{
		if (InSettings.bGenerateLightMapUV)
		{
			const int32 TempChannel = DataTracker.GetAvailableLightMapUVChannel();
			if (TempChannel == INDEX_NONE)
			{
				// Output warning message
				UE_LOG(LogMagicSectionMerge, Warning, TEXT("Failed to find an available channel for Lightmap UVs. Lightmap UVs will not be generated."));
			}
			return TempChannel;
		}

		return (int32)INDEX_NONE;
	}();

	{
		const FMeshDescription& MergedMeshLOD = MergedRawMesh;
		if (MergedMeshLOD.Vertices().Num() > 0)
		{
			FStaticMeshSourceModel& SrcModel = TargetMesh->GetSourceModel(LodIdx);
			SrcModel.BuildSettings.DstLightmapIndex = LightMapUVChannel != INDEX_NONE ? LightMapUVChannel : 0;
			FMeshDescription* MeshDescription = TargetMesh->CreateMeshDescription(LodIdx, MergedMeshLOD);
			UStaticMesh::FCommitMeshDescriptionParams CommitParams;
			CommitParams.bUseHashAsGuid = false;
			TargetMesh->CommitMeshDescription(LodIdx, CommitParams);
		}
	}
}

void FMagicMeshSectionMergerLibrary::CommitSkeletalMeshLOD
(
	USkeletalMesh* TargetMesh
	, const FCustomMeshMergeDataTracker& DataTracker
	, const FMeshDescription& MergedRawMesh
	, const FMeshMergingSettings& InSettings
	, const TArray<UMaterialInterface*>& UniqueMaterials
	, const int32 LodIdx
	, const FSkeletalMeshImportData& LODBackupImportData
	, FMeshSectionInfoMap& OutStaticMeshSectionInfoMapForLod
)
{
	for (TConstLODIndexIterator Iterator = DataTracker.GetLODIndexIterator(); Iterator; ++Iterator)
	{
		const int32 LODIndex = *Iterator;
		check(LodIdx == LODIndex);

		TArray<uint32> UniqueMaterialIndices;
		const FMeshDescription& TargetRawMesh = MergedRawMesh;
		uint32 MaterialIndex = 0;
		for (FPolygonGroupID PolygonGroupID : TargetRawMesh.PolygonGroups().GetElementIDs())
		{
			//Skip empty group
			if (TargetRawMesh.GetPolygonGroupPolygonIDs(PolygonGroupID).Num() > 0)
			{
				if (PolygonGroupID.GetValue() < DataTracker.NumberOfUniqueSections())
				{
					UniqueMaterialIndices.AddUnique(PolygonGroupID.GetValue());
				}
				else
				{
					UniqueMaterialIndices.AddUnique(MaterialIndex);
				}
				MaterialIndex++;
			}
		}
		UniqueMaterialIndices.Sort();
		for (int32 Index = 0; Index < UniqueMaterialIndices.Num(); ++Index)
		{
			const int32 SectionIndex = UniqueMaterialIndices[Index];
			// unclear when this would not be the case, but it seems to be able to occur
			if (SectionIndex < DataTracker.NumberOfUniqueSections())
			{
				const FSectionInfo& StoredSectionInfo = DataTracker.GetSection(SectionIndex);
				FMeshSectionInfo SectionInfo;
				SectionInfo.bCastShadow = StoredSectionInfo.EnabledProperties.Contains(GET_MEMBER_NAME_CHECKED(FMeshSectionInfo, bCastShadow));
				SectionInfo.bEnableCollision = StoredSectionInfo.EnabledProperties.Contains(GET_MEMBER_NAME_CHECKED(FMeshSectionInfo, bEnableCollision));
				SectionInfo.MaterialIndex = UniqueMaterials.IndexOfByKey(StoredSectionInfo.Material);
				OutStaticMeshSectionInfoMapForLod.Set(LODIndex, Index, SectionInfo);
			}
		}
	}

	{
		const FMeshDescription& MergedMeshLOD = MergedRawMesh;
		if (MergedMeshLOD.Vertices().Num() > 0)
		{
			FSkeletalMeshImportData SkeletalMeshImportData = FSkeletalMeshImportData::CreateFromMeshDescription(MergedRawMesh);
			// use backed up morph targets since MeshDescriptions currently just cant seem to handle morph targets correctly -.-
			SkeletalMeshImportData.MorphTargets = LODBackupImportData.MorphTargets;
			SkeletalMeshImportData.MorphTargetNames = LODBackupImportData.MorphTargetNames;
			SkeletalMeshImportData.MorphTargetModifiedPoints = LODBackupImportData.MorphTargetModifiedPoints;
			SaveImportData(TargetMesh, LodIdx, SkeletalMeshImportData);
#if ENGINE_MINOR_VERSION < 4
			TargetMesh->SetLODImportedDataVersions(LodIdx, ESkeletalMeshGeoImportVersions::LatestVersion, ESkeletalMeshSkinningImportVersions::LatestVersion);
			TargetMesh->SetUseLegacyMeshDerivedDataKey(false);
#endif
			TargetMesh->InvalidateDeriveDataCacheGUID();
		}
	}
}

float FMagicMeshSectionMergerLibrary::FlattenEmissivescale(TArray<struct FFlattenMaterial>& InMaterialList)
{
	// Find maximum emissive scaling value across materials
	float MaxScale = 0.0f;
	for (const FFlattenMaterial& Material : InMaterialList)
	{
		MaxScale = FMath::Max(MaxScale, Material.EmissiveScale);
	}

	// Renormalize samples 
	const float Multiplier = 1.0f / MaxScale;
	const int32 NumThreads = [&]()
	{
		return FPlatformProcess::SupportsMultithreading() ? FPlatformMisc::NumberOfCores() : 1;
	}();

	const int32 MaterialsPerThread = FMath::CeilToInt((float)InMaterialList.Num() / (float)NumThreads);
	ParallelFor
	(
		NumThreads
		, [&InMaterialList, MaterialsPerThread, Multiplier, MaxScale](int32 Index)
		{
			int32 StartIndex = FMath::CeilToInt((float)Index * (float)MaterialsPerThread);
			const int32 EndIndex = FMath::Min(FMath::CeilToInt((float)(Index + 1) * (float)MaterialsPerThread), InMaterialList.Num());

			for (; StartIndex < EndIndex; ++StartIndex)
			{
				FFlattenMaterial& Material = InMaterialList[StartIndex];
				if (Material.EmissiveScale != MaxScale)
				{
					for (FColor& Sample : Material.GetPropertySamples(EFlattenMaterialProperties::Emissive))
					{
						if (Sample != FColor::Magenta)
						{
							Sample.R = Sample.R * Multiplier;
							Sample.G = Sample.G * Multiplier;
							Sample.B = Sample.B * Multiplier;
							Sample.A = Sample.A * Multiplier;
						}
					}
				}
			}
		}
		, NumThreads == 1
	);

	return MaxScale;
}

static void ScaleTextureCoordinatesToBox(const FBox2D& Box, TArray<FVector2D>& InOutTextureCoordinates)
{
	const FBox2D CoordinateBox(InOutTextureCoordinates);
	const FVector2D CoordinateRange = CoordinateBox.GetSize();
	const FVector2D Offset = CoordinateBox.Min + Box.Min;
	const FVector2D Scale = Box.GetSize() / CoordinateRange;
	for (FVector2D& Coordinate : InOutTextureCoordinates)
	{
		Coordinate = (Coordinate - Offset) * Scale;
	}
}

template <typename TMeshType>
bool RetrieveRawMeshData
(
	FCustomMeshMergeDataTracker& DataTracker
	, const int32 ComponentIndex
	, const int32 LODIndex
	, const TMeshType* Mesh
	, const bool bPropagateMeshData
	, const IMaterialBakingAdapter* Adapter
)
{
	auto GetRawMesh = [&]()-> FMeshDescription&
	{
		if (const USkeletalMesh* SkeletalMesh = Cast<USkeletalMesh>(Mesh))
		{
			return DataTracker.AddAndRetrieveRawMesh_Skeletal(ComponentIndex, LODIndex, SkeletalMesh);
		}
		else
		{
			const UStaticMesh* StaticMesh = Cast<UStaticMesh>(Mesh);
			return DataTracker.AddAndRetrieveRawMesh(ComponentIndex, LODIndex, StaticMesh);
		}
	};
	FMeshDescription& RawMesh = GetRawMesh();

	Adapter->RetrieveRawMeshData(LODIndex, RawMesh, bPropagateMeshData);

	// Reset section for reuse
	TArray<FSectionInfo> Sections;
	Sections.SetNum(0, EAllowShrinking::Yes);

	// Extract sections for given LOD index from the mesh 
	Adapter->RetrieveMeshSections(LODIndex, Sections);

	for (int32 SectionIndex = 0; SectionIndex < Sections.Num(); ++SectionIndex)
	{
		const FSectionInfo& Section = Sections[SectionIndex];
		// Unique section index for remapping
		const int32 UniqueIndex = DataTracker.AddSection(Section);

		// Store of original to unique section index entry for this component + LOD index
		DataTracker.AddSectionRemapping(ComponentIndex, LODIndex, SectionIndex, UniqueIndex);
		DataTracker.AddMaterialSlotName(Section.Material, Section.MaterialSlotName);
	}

	//Compact the PolygonGroupID to make sure it follow the section index
	FElementIDRemappings RemapInformation;
	RawMesh.Compact(RemapInformation);

	const bool bValidMesh = RawMesh.VertexInstances().Num() > 0;
	if (!bValidMesh)
	{
		DataTracker.RemoveRawMesh(ComponentIndex, LODIndex);
	}
	else if (const UStaticMesh* StaticMesh = Cast<UStaticMesh>(Mesh))
	{
		// If the mesh is valid at this point, record the lightmap UV so we have a record for use later
		DataTracker.AddLightmapChannelRecord(ComponentIndex, LODIndex, StaticMesh->GetLightMapCoordinateIndex());
	}

	return bValidMesh;
}

void DetermineMaterialImportance(const TArray<UMaterialInterface*>& InMaterials, const TSet<int32>& SectionsToMerge, TArray<float>& OutImportance)
{
	TArray<int32> MaterialImportance;
	int32 SummedSize = 0;

	int32 Idx = 0;
	for (UMaterialInterface* Material : InMaterials)
	{
		int32 MaxSize = 64 * 64;
		if (SectionsToMerge.Contains(Idx))
		{
			TArray<UObject*> UsedTextures(Material->GetReferencedTextures());
			if (UMaterialInstance* MaterialInstance = Cast<UMaterialInstance>(Material))
			{
				for (const FTextureParameterValue& TextureParameter : MaterialInstance->TextureParameterValues)
				{
					if (TextureParameter.ParameterValue != nullptr)
					{
						UsedTextures.Add(TextureParameter.ParameterValue);
					}
				}
			}

			for (UObject* Texture : UsedTextures)
			{
				if (UTexture2D* Texture2D = Cast<UTexture2D>(Texture))
				{
					const int32 MaxResMipBias = Texture2D->GetNumMips() - Texture2D->GetNumMipsAllowed(true);
					const int32 MaxResSize = FMath::Max<int32>(Texture2D->GetSizeX() >> MaxResMipBias, 1) * FMath::Max<int32>(Texture2D->GetSizeY() >> MaxResMipBias, 1);
					MaxSize = FMath::Max<int32>(MaxSize, MaxResSize);
				}
			}
		}
		else
		{
			MaxSize = 0;
		}

		MaterialImportance.Add(MaxSize);
		SummedSize += MaxSize;
		Idx++;
	}
	float WeightPerPixel = 1.0f / SummedSize;
	for (int32 MaterialIndex = 0; MaterialIndex < InMaterials.Num(); ++MaterialIndex)
	{
		OutImportance.Add((float)MaterialImportance[MaterialIndex] * WeightPerPixel);
	}
}

UMaterialInterface* MakeDefaultMaterial(const FString& MeshPathName)
{
	const FAssetToolsModule& AssetToolsModule = FModuleManager::LoadModuleChecked<FAssetToolsModule>("AssetTools");
	const FString Base = FPaths::GetPath(MeshPathName) + "/DefaultMaterial";
	FString PackageName;
	FString AssetName;
	AssetToolsModule.Get().CreateUniqueAssetName(Base, "", PackageName, AssetName);
	return CastChecked<UMaterialInterface>(AssetToolsModule.Get().DuplicateAsset(AssetName, FPaths::GetPath(MeshPathName), UMaterial::GetDefaultMaterial(EMaterialDomain::MD_Surface)));
};

// modified version of FMaterialUtilities::DetermineMaterialImportance
void DetermineSectionImportance(const TMap<int32, TArray<UTexture2D*>>& SectionsAndTexture, TMap<int32, float>& OutImportancePerSection)
{
	OutImportancePerSection.Reset();
	TMap<int32, int32> SectionImportance;
	int32 SummedSize = 0;
	for (const TPair<int32, TArray<UTexture2D*>>& SecAndTextures : SectionsAndTexture)
	{
		int32 MaxSize = 64 * 64;
		for (const UTexture2D* Texture2D : SecAndTextures.Value)
		{
			if (!Texture2D) continue;
			const int32 MaxResMipBias = Texture2D->GetNumMips() - Texture2D->GetNumMipsAllowed(true);
			const int32 MaxResSize = FMath::Max<int32>(Texture2D->GetSizeX() >> MaxResMipBias, 1) * FMath::Max<int32>(Texture2D->GetSizeY() >> MaxResMipBias, 1);
			MaxSize = FMath::Max<int32>(MaxSize, MaxResSize);
		}
		SectionImportance.Add(SecAndTextures.Key, MaxSize);
		SummedSize += MaxSize;
	}
	float WeightPerPixel = 1.0f / SummedSize;

	for (const TPair<int32, TArray<UTexture2D*>>& SecAndTextures : SectionsAndTexture)
	{
		OutImportancePerSection.Add(SecAndTextures.Key, (float)SectionImportance[SecAndTextures.Key] * WeightPerPixel);
	}
}

void FMagicMeshSectionMergerLibrary::MergeSections_TextureBins
(
	UStreamableRenderAsset* Mesh
	, FMeshMergingSettings& InSettings
	, const TMap<FString, TObjectPtr<UMagicMergeTextureBinsLodMergeConfig>>& LodMergeConfigs
	, const EMagicMergeResolution DefaultTextureResolution
	, const bool bRemoveAllUnusedMaterials
)
{
	TArray<UObject*> AssetsToSync;
	const FAssetToolsModule& AssetToolsModule = FModuleManager::LoadModuleChecked<FAssetToolsModule>("AssetTools");
	const FIntPoint DefaultResolution = MagicMergeResolutionMap.FindChecked(DefaultTextureResolution);
	const bool bSkeletal = Mesh->IsA(USkeletalMesh::StaticClass());

	// if reduction is active for a lod, it will be auto-regenerated when we modify lod 0,
	// otherwise its an imported lod and we need to process it separately ourselves
	// also pre calculate some info needed for merging into InitialSectionInfos
	TMap<int32, bool> LodsThatNeedCustomProjection;
	TMap<int32, FSectionToMergeInfo> InitialSectionMergeInfos;


	int32 NumLodsInMesh;

	FScopedSlowTask OverallProgress = FScopedSlowTask(5, LOCTEXT("GatheringData", "Gathering Mesh Data"));
	OverallProgress.MakeDialog();

	if (bSkeletal)
	{
		for (auto& Mat : CastChecked<USkeletalMesh>(Mesh)->GetMaterials())
		{
			if (Mat.MaterialInterface == nullptr || Mat.MaterialInterface == UMaterial::GetDefaultMaterial(EMaterialDomain::MD_Surface))
			{
				Mat.MaterialInterface = MakeDefaultMaterial(Mesh->GetPathName());
				AssetsToSync.Add(Mat.MaterialInterface);
			}
		}
		NumLodsInMesh = CastChecked<USkeletalMesh>(Mesh)->GetLODNum();
		OverallProgress.TotalAmountOfWork += NumLodsInMesh * 2;

		for (int32 I = 0; I < NumLodsInMesh; I++)
		{
			OverallProgress.EnterProgressFrame(1, FText::Format(LOCTEXT("GatheringData", "Gathering Mesh Data for LOD {0}..."), FText::FromString(FString::FromInt(I))));

			const bool bIsReduced = CastChecked<USkeletalMesh>(Mesh)->IsReductionActive(I);
			LodsThatNeedCustomProjection.Add(I, !bIsReduced);
			FSectionToMergeInfo& Info = InitialSectionMergeInfos.Add(I);
			Info.GeneratedFromIndex = bIsReduced ? CastChecked<USkeletalMesh>(Mesh)->GetLODInfo(I)->ReductionSettings.BaseLOD : INDEX_NONE;
			Info.AllSectionNamesInLod = GetSectionNames(Mesh, I, true);
			bool bLodHasCloth = CastChecked<USkeletalMesh>(Mesh)->HasActiveClothingAssetsForLOD(I);
			if (bLodHasCloth)
			{
				for (int32 SectionIndex = 0; SectionIndex < Info.AllSectionNamesInLod.Num(); SectionIndex++)
				{
					if (auto Cloth = CastChecked<USkeletalMesh>(Mesh)->GetSectionClothingAsset(I, SectionIndex))
					{
						Info.OldSectionToClothAsset.Add(SectionIndex, Cloth);
					}
				}
			}
			Info.LodIdx = I;
			Info.Adapter = new FConstSkeletalMeshAdapter(CastChecked<USkeletalMesh>(Mesh));
			Info.DataTracker.AddLODIndex(I);
			RetrieveRawMeshData
			(
				Info.DataTracker
				, 0
				, I
				, Mesh
				, true
				, Info.Adapter
			);
			Info.DataTracker.ProcessRawMeshes();

			TArray<FString> SectionNamesToMerge;
			if (LodMergeConfigs.Contains(FString::FromInt(I)))
			{
				Algo::Transform(LodMergeConfigs.FindChecked(FString::FromInt(I))->Sections, SectionNamesToMerge, [](const FMagicMergeTextureArray& Arr) { return Arr.SectionName; });
			}
			for (int32 SectionIndex = 0; SectionIndex < Info.AllSectionNamesInLod.Num(); SectionIndex++)
			{
				FString SecName = Info.AllSectionNamesInLod[SectionIndex];
				if (SectionNamesToMerge.Contains(SecName))
				{
					Info.SectionsToMerge.Add(SectionIndex);
				}
				UMaterialInterface* MaterialInterface = Info.DataTracker.GetMaterialForSectionIndex(SectionIndex);
				if (Info.SectionsToMerge.Contains(SectionIndex))
				{
					Info.MaterialsBeingMerged.Add(MaterialInterface);
					UMagicMergeTextureBinsLodMergeConfig* MergeConfig = LodMergeConfigs.FindChecked(FString::FromInt(I));
					FMagicMergeTextureArray* TexturesForSection = MergeConfig->Sections.FindByPredicate([SecName](const FMagicMergeTextureArray& Arr) { return Arr.SectionName == SecName; });
					check(TexturesForSection);
					Info.SectionsAndTextures.Add(SectionIndex, TexturesForSection->Textures);
				}
			}
		}
	}
	else
	{
		for (auto& Mat : CastChecked<UStaticMesh>(Mesh)->GetStaticMaterials())
		{
			if (Mat.MaterialInterface == nullptr || Mat.MaterialInterface == UMaterial::GetDefaultMaterial(EMaterialDomain::MD_Surface))
			{
				Mat.MaterialInterface = MakeDefaultMaterial(Mesh->GetPathName());
				AssetsToSync.Add(Mat.MaterialInterface);
			}
		}
		NumLodsInMesh = CastChecked<UStaticMesh>(Mesh)->GetNumLODs();
		OverallProgress.TotalAmountOfWork += NumLodsInMesh * 2;

		for (int32 I = 0; I < NumLodsInMesh; I++)
		{
			OverallProgress.EnterProgressFrame(1, FText::Format(LOCTEXT("GatheringData", "Gathering Mesh Data for LOD {0}..."), FText::FromString(FString::FromInt(I))));

			const bool bIsReduced = CastChecked<UStaticMesh>(Mesh)->IsReductionActive(I);
			LodsThatNeedCustomProjection.Add(I, !bIsReduced);
			FSectionToMergeInfo& Info = InitialSectionMergeInfos.Add(I);
			Info.GeneratedFromIndex = bIsReduced ? CastChecked<UStaticMesh>(Mesh)->GetReductionSettings(I).BaseLODModel : INDEX_NONE;
			Info.AllSectionNamesInLod = GetSectionNames(Mesh, I, true);
			Info.LodIdx = I;
			Info.Adapter = new FConstStaticMeshAdapter(CastChecked<UStaticMesh>(Mesh));
			Info.DataTracker.AddLODIndex(I);
			RetrieveRawMeshData
			(
				Info.DataTracker
				, 0
				, I
				, Mesh
				, true
				, Info.Adapter
			);
			Info.DataTracker.ProcessRawMeshes();

			TArray<FString> SectionNamesToMerge;
			if (LodMergeConfigs.Contains(FString::FromInt(I)))
			{
				Algo::Transform(LodMergeConfigs.FindChecked(FString::FromInt(I))->Sections, SectionNamesToMerge, [](const FMagicMergeTextureArray& Arr) { return Arr.SectionName; });
			}

			for (int32 SectionIndex = 0; SectionIndex < Info.AllSectionNamesInLod.Num(); SectionIndex++)
			{
				FString SecName = Info.AllSectionNamesInLod[SectionIndex];
				if (SectionNamesToMerge.Contains(SecName))
				{
					Info.SectionsToMerge.Add(SectionIndex);
				}
				UMaterialInterface* MaterialInterface = Info.DataTracker.GetMaterialForSectionIndex(SectionIndex);
				if (Info.SectionsToMerge.Contains(SectionIndex))
				{
					Info.MaterialsBeingMerged.Add(MaterialInterface);
					UMagicMergeTextureBinsLodMergeConfig* MergeConfig = LodMergeConfigs.FindChecked(FString::FromInt(I));
					FMagicMergeTextureArray* TexturesForSection = MergeConfig->Sections.FindByPredicate([SecName](const FMagicMergeTextureArray& Arr) { return Arr.SectionName == SecName; });
					check(TexturesForSection);
					Info.SectionsAndTextures.Add(SectionIndex, TexturesForSection->Textures);
				}
			}
		}
	}

	TArray<TArray<UMaterialInterface*>> AllMaterialPerLOD;
	const TMap<int32, TMap<int32, UMaterialInterface*>> All = GetSectionToMaterialPerLOD(Mesh);
	for (int32 LodIdx = 0; LodIdx < NumLodsInMesh; LodIdx++)
	{
		const TMap<int32, UMaterialInterface*>& MatsForLod = All.FindChecked(LodIdx);
		TArray<UMaterialInterface*> Materials;
		MatsForLod.GenerateValueArray(Materials);
		AllMaterialPerLOD.Add(Materials);
		InitialSectionMergeInfos[LodIdx].SectionToMaterialBackupPerLOD = All;
	}
	TMap<int32, FLodMergeResult> FinalLodSectionMaterialMap;

	auto GetSectionToMergeInfoForLod = [&](const int32 LodIdx) -> FSectionToMergeInfo
	{
		FSectionToMergeInfo& Info = InitialSectionMergeInfos.FindChecked(LodIdx);

		for (int32 SectionIndex = 0; SectionIndex < Info.AllSectionNamesInLod.Num(); SectionIndex++)
		{
			UMaterialInterface* MaterialInterface = Info.DataTracker.GetMaterialForSectionIndex(SectionIndex);
			// i dont actually care about uniqueness since we only merge stuff that is explicitly selected.
			const int32 UniqueIndex = Info.UniqueMaterials.Add(MaterialInterface);
			// Update map to 'collapsed' materials
			Info.CollapsedMaterialMap.Add(MaterialInterface, Info.UniqueMaterials[UniqueIndex]);
		}

		for (int32 OtherLodIdx = 0; OtherLodIdx < AllMaterialPerLOD.Num(); OtherLodIdx++)
		{
			// if the material is still being used by another lod, we need to keep it and not remove it after this lod
			if (OtherLodIdx != LodIdx)
			{
				TArray<UMaterialInterface*>& LodMaterials = AllMaterialPerLOD[OtherLodIdx];
				const FSectionToMergeInfo& SectionInfoForLod = InitialSectionMergeInfos.FindChecked(OtherLodIdx);

				if (const FLodMergeResult* LodMergeResult = FinalLodSectionMaterialMap.Find(OtherLodIdx))
				{
					// always keep the baked material from the run of a previous lod
					Info.LODMaterialsToKeep.Add(LodMergeResult->BakedMaterialForLOD);
					InitialSectionMergeInfos[OtherLodIdx].SectionToMaterialBackupPerLOD[LodIdx] = LodMergeResult->FinalSectionIdxToMaterialForLod;
				}

				for (UMaterialInterface* Mat : LodMaterials)
				{
					const int32 NumDupesOfThisMaterialInOtherLod = LodMaterials.FilterByPredicate([&Mat](const UMaterialInterface* M) { return M == Mat; }).Num();
					const int32 NumDupesOfThisMaterialInThisLod = Info.UniqueMaterials.FilterByPredicate([&Mat](const UMaterialInterface* M) { return M == Mat; }).Num();
					if (Mat != nullptr && NumDupesOfThisMaterialInOtherLod > NumDupesOfThisMaterialInThisLod)
					{
						const int32 UniqueIndex = Info.UniqueMaterials.Add(Mat);
						Info.CollapsedMaterialMap.Add(Mat, Info.UniqueMaterials[UniqueIndex]);
						Info.LODMaterialsToKeep.AddUnique(Mat);
					}
					// TODO, dont think i need this middle case here...
					else if (Mat != nullptr && Info.MaterialsBeingMerged.Contains(Mat) || SectionInfoForLod.MaterialsBeingMerged.Contains(Mat))
					{
						Info.LODMaterialsToKeep.AddUnique(Mat);
					}
				}
			}
		}
		return Info;
	};

	TArray<FString> LodIndexesToProcess;
	LodMergeConfigs.GenerateKeyArray(LodIndexesToProcess);
	// make sure we go over lods in ascending orders
	Algo::SortBy(LodIndexesToProcess, [](const FString& StrLod) { return FCString::Atoi(*StrLod); });

	for (const FString& StrLod : LodIndexesToProcess)
	{
		const int32 LodIdx = FCString::Atoi(*StrLod);

		if (!LodsThatNeedCustomProjection[LodIdx] && LodIdx != 0)
		{
			// no need, lod will be auto generated by built in mesh simplification tools
			continue;
		}
		OverallProgress.EnterProgressFrame(1, FText::Format(LOCTEXT("ProcessingLOD", "Processing LOD {0}..."), FText::FromString(FString::FromInt(LodIdx))));

		FSectionToMergeInfo Info = GetSectionToMergeInfoForLod(LodIdx);
		FLodMergeResult SectionToMaterialForLOD = MergeSections_TextureBins_Impl
		(
			Mesh
			, InSettings
			, Info
			, LodIdx
			, AssetsToSync
		);
		FinalLodSectionMaterialMap.Add(LodIdx, SectionToMaterialForLOD);
	}

	OverallProgress.EnterProgressFrame(1, LOCTEXT("FinishingMeshBuild", "Building new mesh..."));

	// finish the async build so sections are all up to date in the render data and lod models
	if (bSkeletal)
	{
		USkeletalMesh* SkelMesh = CastChecked<USkeletalMesh>(Mesh);
		SkelMesh->Build();
		FSkinnedAssetCompilingManager& Manager = FSkinnedAssetCompilingManager::Get();
		if (Manager.IsAsyncCompilationAllowed(SkelMesh))
		{
			Manager.FinishCompilation({SkelMesh});
		}
	}
	else
	{
		UStaticMesh* StaticMesh = CastChecked<UStaticMesh>(Mesh);
		StaticMesh->Build();
		FStaticMeshCompilingManager& Manager = FStaticMeshCompilingManager::Get();
		if (Manager.IsAsyncCompilationAllowed(StaticMesh))
		{
			Manager.FinishCompilation({StaticMesh});
		}
	}
	// now update final sections using the final section map
	auto UpdateFinalMaterialSectionMappings = [&]()
	{
		for (int32 LodIdx = 0; LodIdx < NumLodsInMesh; LodIdx++)
		{
			if (FinalLodSectionMaterialMap.Contains(LodIdx))
			{
				RemapLODSectionsIfNeeded(Mesh, FinalLodSectionMaterialMap.FindChecked(LodIdx).FinalSectionIdxToMaterialForLod, LodIdx, false, LodIdx);
				RemapClothSectionsIfNeeded(Mesh, FinalLodSectionMaterialMap.FindChecked(LodIdx).NewSectionIndexToOldSectionIndex, InitialSectionMergeInfos[LodIdx].OldSectionToClothAsset, LodIdx, LodIdx);
			}
			else
			{
				// if its auto generated, we still need to remap the sections, based on the lod its generated from
				if (!LodsThatNeedCustomProjection.FindChecked(LodIdx))
				{
					const FSectionToMergeInfo InfoForLod = GetSectionToMergeInfoForLod(LodIdx);
					const int32 BaseLodForThisLOD = InfoForLod.GeneratedFromIndex != INDEX_NONE ? InfoForLod.GeneratedFromIndex : 0;
					if (FinalLodSectionMaterialMap.Contains(BaseLodForThisLOD))
					{
						RemapLODSectionsIfNeeded(Mesh, FinalLodSectionMaterialMap.FindChecked(BaseLodForThisLOD).FinalSectionIdxToMaterialForLod, LodIdx, true, BaseLodForThisLOD);
						RemapClothSectionsIfNeeded(Mesh, FinalLodSectionMaterialMap.FindChecked(BaseLodForThisLOD).NewSectionIndexToOldSectionIndex, InitialSectionMergeInfos[LodIdx].OldSectionToClothAsset, LodIdx, BaseLodForThisLOD);
					}
					else
					{
						// user will have to remap the section themselves, but im not sure this case is even possible to hit TBH...?
					}
				}
			}
		}
	};

	OverallProgress.EnterProgressFrame(1, LOCTEXT("UpdatingFinal", "Updating final material mappings..."));

	UpdateFinalMaterialSectionMappings();

	if (bRemoveAllUnusedMaterials)
	{
		// if we removed materials, make sure the sections are still mapped correctly...
		bool bRemovedAnyMaterials = RemoveUnusedMaterials(Mesh);
		if (bRemovedAnyMaterials)
		{
			UpdateFinalMaterialSectionMappings();
		}
	}

	Mesh->PostEditChange();
	AssetsToSync.Add(Mesh);
	FContentBrowserModule& ContentBrowserModule = FModuleManager::LoadModuleChecked<FContentBrowserModule>("ContentBrowser");
	ContentBrowserModule.Get().SyncBrowserToAssets(AssetsToSync, true, true);
	AssetToolsModule.Get().OpenEditorForAssets({Mesh});
}

FMagicMeshSectionMergerLibrary::FLodMergeResult FMagicMeshSectionMergerLibrary::MergeSections_TextureBins_Impl(UStreamableRenderAsset* Mesh, const FMeshMergingSettings& InSettings, FSectionToMergeInfo& Info, const int32 LodIdx, TArray<UObject*>& AssetsToSync)
{
	FLodMergeResult Ret;
	Ret.LodIdx = LodIdx;

	check(Info.LodIdx == LodIdx);
	const bool bSkeletal = Mesh->IsA(USkeletalMesh::StaticClass());

	FSkeletalMeshImportData LodImportDataBackup;
	const FSkeletalMeshModel* ImportedModel = nullptr;
	if (bSkeletal)
	{
		LodImportDataBackup = LoadImportData(CastChecked<USkeletalMesh>(Mesh), LodIdx);
		ImportedModel = CastChecked<USkeletalMesh>(Mesh)->GetImportedModel();
	}

	TMap<int32, float> SectionImportanceValues;
	DetermineSectionImportance(Info.SectionsAndTextures, SectionImportanceValues);

	TMap<int32, FBox2D> SectionBoxes;
	GeneratedBinnedTextureSquaresForSections(FVector2D(1.0f, 1.0f), SectionImportanceValues, SectionBoxes);

	TMap<int32, FUVOffsetScalePair> UVTransformsPerSection;
	FMagicMeshSectionMergerLibrary::FlattenAndSaveTextures(Info.SectionsAndTextures, SectionBoxes, InSettings.GutterSize, false, InSettings.MaterialSettings.TextureSize, Mesh->GetPathName(), UVTransformsPerSection);

	// Adjust UVs for merged sections
	{
		TArray<int32> ProcessedSections;
		for (auto& MappingPair : Info.SectionsAndTextures)
		{
			if (!ProcessedSections.Contains(MappingPair.Key))
			{
				// Retrieve raw mesh data for this component and lod pair
				FMeshLODKey Key(0, LodIdx, !bSkeletal ? CastChecked<UStaticMesh>(Mesh) : nullptr);
				FMeshDescription* RawMesh = Info.DataTracker.GetRawMeshPtr(Key);

				const FUVOffsetScalePair& UVTransform = UVTransformsPerSection[MappingPair.Key];
				const uint32 MaterialIndex = MappingPair.Key;
				ProcessedSections.Add(MaterialIndex);

				if (RawMesh->Vertices().Num())
				{
					TVertexInstanceAttributesRef<FVector2f> VertexInstanceUVs = FStaticMeshAttributes(*RawMesh).GetVertexInstanceUVs();
					int32 NumUVChannel = FMath::Min(VertexInstanceUVs.GetNumChannels(), (int32)MAX_MESH_TEXTURE_COORDS);
					for (int32 UVChannelIdx = 0; UVChannelIdx < NumUVChannel; ++UVChannelIdx)
					{
						int32 VertexIndex = 0;
						for (FVertexInstanceID VertexInstanceID : RawMesh->VertexInstances().GetElementIDs())
						{
							FVector2D UV = FVector2D(VertexInstanceUVs.Get(VertexInstanceID, UVChannelIdx));
							const TArray<FPolygonID>& Polygons = RawMesh->GetVertexInstanceConnectedPolygons(VertexInstanceID);
							for (FPolygonID PolygonID : Polygons)
							{
								FPolygonGroupID PolygonGroupID = RawMesh->GetPolygonPolygonGroup(PolygonID);
								if (!Info.SectionsAndTextures.Contains(PolygonGroupID.GetValue()))
								{
									// dont modify uvs of sections we arent merging
									continue;
								}

								if (PolygonGroupID.GetValue() == MaterialIndex)
								{
									if (UVTransform.Value != FVector2D::ZeroVector)
									{
										VertexInstanceUVs.Set(VertexInstanceID, UVChannelIdx, FVector2f(UV * UVTransform.Value + UVTransform.Key));
										break;
									}
								}
							}
							VertexIndex++;
						}
					}
				}
			}
		}
	}

	// handle polygon remapping now...
	UMaterialInterface* MergedMaterial = MakeDefaultMaterial(Mesh->GetPathName());
	Ret.BakedMaterialForLOD = MergedMaterial;

	bool bAnySectionUsedForCollision = false;
	bool bAnySectionCastShadow = false;
	bool bAynSectionVisibleInRayTracing = false;
	bool bAnySectionForceOpaque = false;

	TArray<FSectionInfo> UniqueSectionBackup;
	for (int32 UniqueSectionIdx = 0; UniqueSectionIdx < Info.DataTracker.NumberOfUniqueSections(); UniqueSectionIdx++)
	{
		auto Idx = UniqueSectionBackup.Add(Info.DataTracker.GetSection(UniqueSectionIdx));
		bAnySectionUsedForCollision |= UniqueSectionBackup[Idx].EnabledProperties.Contains(GET_MEMBER_NAME_CHECKED(FStaticMeshSection, bEnableCollision));
		bAnySectionCastShadow |= UniqueSectionBackup[Idx].EnabledProperties.Contains(GET_MEMBER_NAME_CHECKED(FStaticMeshSection, bCastShadow));
		bAynSectionVisibleInRayTracing |= UniqueSectionBackup[Idx].EnabledProperties.Contains(GET_MEMBER_NAME_CHECKED(FStaticMeshSection, bVisibleInRayTracing));
		bAnySectionForceOpaque |= UniqueSectionBackup[Idx].EnabledProperties.Contains(GET_MEMBER_NAME_CHECKED(FStaticMeshSection, bForceOpaque));
	}

	TArray<UMaterialInterface*> UniqueMaterialBackup = Info.UniqueMaterials;
	Info.UniqueMaterials.Empty(1);
	//we need to point all "SectionsToMerge" add index 0
	Info.UniqueMaterials.Add(MergedMaterial);
	FSectionInfo NewSection;
	NewSection.Material = MergedMaterial;
	if (bAnySectionCastShadow)
	{
		NewSection.EnabledProperties.Add(GET_MEMBER_NAME_CHECKED(FStaticMeshSection, bCastShadow));
	}
	if (bAnySectionUsedForCollision)
	{
		NewSection.EnabledProperties.Add(GET_MEMBER_NAME_CHECKED(FStaticMeshSection, bEnableCollision));
	}
	if (bAynSectionVisibleInRayTracing)
	{
		NewSection.EnabledProperties.Add(GET_MEMBER_NAME_CHECKED(FStaticMeshSection, bVisibleInRayTracing));
	}
	if (bAnySectionForceOpaque)
	{
		NewSection.EnabledProperties.Add(GET_MEMBER_NAME_CHECKED(FStaticMeshSection, bForceOpaque));
	}


	NewSection.MaterialSlotName = MergedMaterial->GetFName();
	Info.DataTracker.AddBakedMaterialSection(NewSection);
	Info.DataTracker.ResetSectionRemappings();

	for (int32 SectionIdx = 0; SectionIdx < Info.AllSectionNamesInLod.Num(); SectionIdx++)
	{
		if (Info.SectionsAndTextures.Contains(SectionIdx))
		{
			// point it at 0
			Info.DataTracker.AddSectionRemapping(0, 0, SectionIdx, 0);
			Ret.FinalSectionIdxToMaterialForLod.Add(0, MergedMaterial);
			Ret.OldSectionIndexToNewSectionIndex.Add(SectionIdx, 0);
			Ret.NewSectionIndexToOldSectionIndex.Add(0, SectionIdx);
		}
		else
		{
			//add back the original material and point it to that index
			if (UniqueSectionBackup.IsValidIndex(SectionIdx))
			{
				int32 UniqueIdx = Info.DataTracker.AddSection(UniqueSectionBackup[SectionIdx]);
				Info.DataTracker.AddSectionRemapping(0, 0, SectionIdx, UniqueIdx);
				Info.UniqueMaterials.Add(UniqueSectionBackup[SectionIdx].Material);
				Ret.FinalSectionIdxToMaterialForLod.Add(UniqueIdx, UniqueSectionBackup[SectionIdx].Material);
				Ret.OldSectionIndexToNewSectionIndex.Add(SectionIdx, UniqueIdx);
				Ret.NewSectionIndexToOldSectionIndex.Add(UniqueIdx, SectionIdx);
			}
			else
			{
				// this really shouldnt happen but this prevents a crash						
				Info.DataTracker.AddSectionRemapping(0, 0, SectionIdx, 0);
				Ret.FinalSectionIdxToMaterialForLod.Add(0, MergedMaterial);
				Ret.OldSectionIndexToNewSectionIndex.Add(SectionIdx, 0);
				Ret.NewSectionIndexToOldSectionIndex.Add(0, SectionIdx);
			}
		}
	}
	PolygonGroupMap RemapPolygonGroups = GetPolygonRemapMap(!bSkeletal ? CastChecked<UStaticMesh>(Mesh) : nullptr, Info.DataTracker, 0);
	FMeshDescription MergedRawMesh;
	if (bSkeletal)
	{
		FSkeletalMeshAttributes(MergedRawMesh).Register();
		RemapPolygonGroupsImpl<true>(Info.DataTracker, Info.SectionsToMerge, RemapPolygonGroups, 0, MergedRawMesh);
	}
	else
	{
		RemapPolygonGroupsImpl<false>(Info.DataTracker, Info.SectionsToMerge, RemapPolygonGroups, 0, MergedRawMesh);
	}

	FMeshSectionInfoMap StaticMeshSectionInfoMapForLOD;

	if (bSkeletal)
	{
		CommitSkeletalMeshLOD(CastChecked<USkeletalMesh>(Mesh), Info.DataTracker, MergedRawMesh, InSettings, Info.UniqueMaterials, Info.LodIdx, LodImportDataBackup, StaticMeshSectionInfoMapForLOD);
	}
	else
	{
		CommitStaticMeshLOD(CastChecked<UStaticMesh>(Mesh), Info.DataTracker, MergedRawMesh, InSettings, Info.UniqueMaterials, Info.LodIdx, StaticMeshSectionInfoMapForLOD);
	}

	UpdateFinalMaterials(Mesh, Info.UniqueMaterials, Info.DataTracker, Info.LODMaterialsToKeep, Info.SectionToMaterialBackupPerLOD, Info.LodIdx, Info.GeneratedFromIndex);

	if (UStaticMesh* Static = Cast<UStaticMesh>(Mesh))
	{
		int32 NumberOfSectionsInOldLod = Static->GetSectionInfoMap().GetSectionNumber(Info.LodIdx);
		for (int32 Sec = 0; Sec < NumberOfSectionsInOldLod; Sec++)
		{
			if (Static->GetSectionInfoMap().IsValidSection(Info.LodIdx, Sec))
			{
				Static->GetSectionInfoMap().Remove(LodIdx, Sec);
			}
		}

		int32 NumberOfSectionsInNewLod = StaticMeshSectionInfoMapForLOD.GetSectionNumber(Info.LodIdx);
		for (int32 Sec = 0; Sec < NumberOfSectionsInNewLod; Sec++)
		{
			Static->GetSectionInfoMap().Set(Info.LodIdx, Sec, StaticMeshSectionInfoMapForLOD.Get(Info.LodIdx, Sec));
		}

		//Set the Imported version before calling the build
#if ENGINE_MINOR_VERSION > 6
		Static->SetImportVersion(EImportStaticMeshVersion::LastVersion);
#else
		Static->ImportVersion = EImportStaticMeshVersion::LastVersion;
#endif
		// Ensure the new mesh is not referencing non standalone materials
		FMeshMergeHelpers::FixupNonStandaloneMaterialReferences(Static);
	}

	return Ret;
}

void FMagicMeshSectionMergerLibrary::MergeSections_BakedMaterials
(
	UStreamableRenderAsset* Mesh
	, FMeshMergingSettings& InSettings
	, const TMap<FString, TObjectPtr<UMagicMergeBakedMaterialsLodMergeConfig>>& LodMergeConfigs
	, const bool bMaintainOriginalUVLayouts
	, const TMap<EMagicMergeTextureType, bool>& TexturesToExport
	, const bool bRemoveAllUnusedMaterials
	, const EMagicMergeResolution DefaultTextureResolution
	, const bool bReplaceContantTextures
)
{
	TArray<UObject*> AssetsToSync;
	const FAssetToolsModule& AssetToolsModule = FModuleManager::LoadModuleChecked<FAssetToolsModule>("AssetTools");

	const FIntPoint DefaultResolution = MagicMergeResolutionMap.FindChecked(DefaultTextureResolution);

	const bool bSkeletal = Mesh->IsA(USkeletalMesh::StaticClass());
	if (bSkeletal && !CanMeshBeMerged(CastChecked<USkeletalMesh>(Mesh)))
	{
		FixImportedSlotNames(CastChecked<USkeletalMesh>(Mesh));
	}
	else if (!bSkeletal && !CanMeshBeMerged(CastChecked<UStaticMesh>(Mesh)))
	{
		FixImportedSlotNames(CastChecked<UStaticMesh>(Mesh));
	}

	// if reduction is active for a lod, it will be auto-regenerated when we modify lod 0,
	// otherwise its an imported lod and we need to process it separately ourselves
	// also pre calculate some info needed for merging into InitialSectionInfos
	TMap<int32, bool> LodsThatNeedCustomProjection;
	TMap<int32, FSectionToMergeInfo> InitialSectionMergeInfos;

	int32 NumLodsInMesh;

	FScopedSlowTask OverallProgress = FScopedSlowTask(5, LOCTEXT("GatheringData", "Gathering Mesh Data"));
	OverallProgress.MakeDialog();

	if (bSkeletal)
	{
		for (auto& Mat : CastChecked<USkeletalMesh>(Mesh)->GetMaterials())
		{
			if (Mat.MaterialInterface == nullptr || Mat.MaterialInterface == UMaterial::GetDefaultMaterial(EMaterialDomain::MD_Surface))
			{
				Mat.MaterialInterface = MakeDefaultMaterial(Mesh->GetPathName());
				AssetsToSync.Add(Mat.MaterialInterface);
			}
		}

		NumLodsInMesh = CastChecked<USkeletalMesh>(Mesh)->GetLODNum();
		OverallProgress.TotalAmountOfWork += NumLodsInMesh * 2;

		for (int32 I = 0; I < NumLodsInMesh; I++)
		{
			OverallProgress.EnterProgressFrame(1, FText::Format(LOCTEXT("GatheringData", "Gathering Mesh Data for LOD {0}..."), FText::FromString(FString::FromInt(I))));

			FSectionToMergeInfo& Info = InitialSectionMergeInfos.Add(I);
			const bool bIsReduced = CastChecked<USkeletalMesh>(Mesh)->IsReductionActive(I);
			LodsThatNeedCustomProjection.Add(I, !bIsReduced);
			Info.GeneratedFromIndex = bIsReduced ? CastChecked<USkeletalMesh>(Mesh)->GetReductionSettings(I).BaseLOD : INDEX_NONE;
			Info.AllSectionNamesInLod = GetSectionNames(Mesh, I, true);

			bool bLodHasCloth = CastChecked<USkeletalMesh>(Mesh)->HasActiveClothingAssetsForLOD(I);
			if (bLodHasCloth)
			{
				for (int32 SectionIndex = 0; SectionIndex < Info.AllSectionNamesInLod.Num(); SectionIndex++)
				{
					if (auto Cloth = CastChecked<USkeletalMesh>(Mesh)->GetSectionClothingAsset(I, SectionIndex))
					{
						Info.OldSectionToClothAsset.Add(SectionIndex, Cloth);
					}
				}
			}
			Info.LodIdx = I;
			Info.Adapter = new FConstSkeletalMeshAdapter(CastChecked<USkeletalMesh>(Mesh));
			Info.DataTracker.AddLODIndex(I);
			RetrieveRawMeshData
			(
				Info.DataTracker
				, 0
				, I
				, Mesh
				, true
				, Info.Adapter
			);
			Info.DataTracker.ProcessRawMeshes();

			TArray<FString> SectionNamesToMerge;
			if (LodMergeConfigs.Contains(FString::FromInt(I)))
			{
				SectionNamesToMerge = LodMergeConfigs.FindChecked(FString::FromInt(I))->Sections;
			}
			for (int32 SectionIndex = 0; SectionIndex < Info.AllSectionNamesInLod.Num(); SectionIndex++)
			{
				if (SectionNamesToMerge.Contains(Info.AllSectionNamesInLod[SectionIndex]))
				{
					Info.SectionsToMerge.Add(SectionIndex);
				}
				UMaterialInterface* MaterialInterface = Info.DataTracker.GetMaterialForSectionIndex(SectionIndex);
				if (Info.SectionsToMerge.Contains(SectionIndex))
				{
					Info.MaterialsBeingMerged.Add(MaterialInterface);
				}
			}
		}
	}
	else
	{
		NumLodsInMesh = CastChecked<UStaticMesh>(Mesh)->GetNumLODs();
		OverallProgress.TotalAmountOfWork += NumLodsInMesh * 2;

		for (auto& Mat : CastChecked<UStaticMesh>(Mesh)->GetStaticMaterials())
		{
			if (Mat.MaterialInterface == nullptr || Mat.MaterialInterface == UMaterial::GetDefaultMaterial(EMaterialDomain::MD_Surface))
			{
				Mat.MaterialInterface = MakeDefaultMaterial(Mesh->GetPathName());
				AssetsToSync.Add(Mat.MaterialInterface);
			}
		}
		for (int32 I = 0; I < NumLodsInMesh; I++)
		{
			OverallProgress.EnterProgressFrame(1, FText::Format(LOCTEXT("GatheringData", "Gathering Mesh Data for LOD {0}..."), FText::FromString(FString::FromInt(I))));
			FSectionToMergeInfo& Info = InitialSectionMergeInfos.Add(I);
			const bool bIsReduced = CastChecked<UStaticMesh>(Mesh)->IsReductionActive(I);
			LodsThatNeedCustomProjection.Add(I, !bIsReduced);
			Info.GeneratedFromIndex = bIsReduced ? CastChecked<UStaticMesh>(Mesh)->GetReductionSettings(I).BaseLODModel : INDEX_NONE;
			Info.AllSectionNamesInLod = GetSectionNames(Mesh, I, true);
			Info.LodIdx = I;
			Info.Adapter = new FConstStaticMeshAdapter(CastChecked<UStaticMesh>(Mesh));
			Info.DataTracker.AddLODIndex(I);
			RetrieveRawMeshData
			(
				Info.DataTracker
				, 0
				, I
				, Mesh
				, true
				, Info.Adapter
			);

			Info.DataTracker.ProcessRawMeshes();

			TArray<FString> SectionNamesToMerge;
			if (LodMergeConfigs.Contains(FString::FromInt(I)))
			{
				SectionNamesToMerge = LodMergeConfigs.FindChecked(FString::FromInt(I))->Sections;
			}
			for (int32 SectionIndex = 0; SectionIndex < Info.AllSectionNamesInLod.Num(); SectionIndex++)
			{
				if (SectionNamesToMerge.Contains(Info.AllSectionNamesInLod[SectionIndex]))
				{
					Info.SectionsToMerge.Add(SectionIndex);
				}
				UMaterialInterface* MaterialInterface = Info.DataTracker.GetMaterialForSectionIndex(SectionIndex);
				if (Info.SectionsToMerge.Contains(SectionIndex))
				{
					Info.MaterialsBeingMerged.Add(MaterialInterface);
				}
			}
		}
	}

	TArray<TArray<UMaterialInterface*>> AllMaterialPerLOD;
	const TMap<int32, TMap<int32, UMaterialInterface*>> All = GetSectionToMaterialPerLOD(Mesh);
	for (int32 LodIdx = 0; LodIdx < NumLodsInMesh; LodIdx++)
	{
		const TMap<int32, UMaterialInterface*>& MatsForLod = All.FindChecked(LodIdx);
		TArray<UMaterialInterface*> Materials;
		MatsForLod.GenerateValueArray(Materials);
		AllMaterialPerLOD.Add(Materials);
		InitialSectionMergeInfos[LodIdx].SectionToMaterialBackupPerLOD = All;
	}

	TMap<int32, FLodMergeResult> FinalLodSectionMaterialMap;

	auto GetSectionToMergeInfoForLod = [&](const int32 LodIdx) -> FSectionToMergeInfo
	{
		FSectionToMergeInfo& Info = InitialSectionMergeInfos.FindChecked(LodIdx);

		if (bSkeletal)
		{
			TArray<int32> SectionsToOmitForLod = static_cast<FConstSkeletalMeshAdapter*>(Info.Adapter)->GetSectionsToOmitFromLod(LodIdx);
			// TODO, actually use this somewhere...
			// somehow...but how
			Info.SectionsToOmitForLod = SectionsToOmitForLod;
		}

		for (int32 SectionIndex = 0; SectionIndex < Info.AllSectionNamesInLod.Num(); SectionIndex++)
		{
			UMaterialInterface* MaterialInterface = Info.DataTracker.GetMaterialForSectionIndex(SectionIndex);

			// i dont actually care about uniqueness since we only merge stuff that is explicitly selected.
			const int32 UniqueIndex = Info.UniqueMaterials.Add(MaterialInterface);
			// Update map to 'collapsed' materials
			Info.CollapsedMaterialMap.Add(MaterialInterface, Info.UniqueMaterials[UniqueIndex]);
		}

		for (int32 OtherLodIdx = 0; OtherLodIdx < AllMaterialPerLOD.Num(); OtherLodIdx++)
		{
			// if the material is still being used by another lod, we need to keep it and not remove it after this lod
			if (OtherLodIdx != LodIdx)
			{
				TArray<UMaterialInterface*>& LodMaterials = AllMaterialPerLOD[OtherLodIdx];
				const FSectionToMergeInfo& SectionInfoForLod = InitialSectionMergeInfos.FindChecked(OtherLodIdx);

				if (const FLodMergeResult* LodMergeResult = FinalLodSectionMaterialMap.Find(OtherLodIdx))
				{
					// always keep the baked material from the run of a previous lod
					Info.LODMaterialsToKeep.Add(LodMergeResult->BakedMaterialForLOD);
					InitialSectionMergeInfos[OtherLodIdx].SectionToMaterialBackupPerLOD[LodIdx] = LodMergeResult->FinalSectionIdxToMaterialForLod;
				}

				for (UMaterialInterface* Mat : LodMaterials)
				{
					const int32 NumDupesOfThisMaterialInOtherLod = LodMaterials.FilterByPredicate([&Mat](const UMaterialInterface* M) { return M == Mat; }).Num();
					const int32 NumDupesOfThisMaterialInThisLod = Info.UniqueMaterials.FilterByPredicate([&Mat](const UMaterialInterface* M) { return M == Mat; }).Num();
					if (Mat != nullptr && NumDupesOfThisMaterialInOtherLod > NumDupesOfThisMaterialInThisLod)
					{
						const int32 UniqueIndex = Info.UniqueMaterials.Add(Mat);
						Info.CollapsedMaterialMap.Add(Mat, Info.UniqueMaterials[UniqueIndex]);
						Info.LODMaterialsToKeep.AddUnique(Mat);
						Info.LODMaterialsToKeep.AddUnique(Mat);
					}
					// TODO, dont think i need this middle case here...
					else if (Mat != nullptr && Info.MaterialsBeingMerged.Contains(Mat) || SectionInfoForLod.MaterialsBeingMerged.Contains(Mat))
					{
						Info.LODMaterialsToKeep.AddUnique(Mat);
					}
				}
			}
		}
		return Info;
	};


	TArray<FString> LodIndexesToProcess;
	LodMergeConfigs.GenerateKeyArray(LodIndexesToProcess);
	// make sure we go over lods in ascending orders
	Algo::SortBy(LodIndexesToProcess, [](const FString& StrLod) { return FCString::Atoi(*StrLod); });

	// now we need to handle any lods that are not auto generated in (e.g imported lods like metahumans)
	for (const FString& StrLod : LodIndexesToProcess)
	{
		const int32 LodIdx = FCString::Atoi(*StrLod);

		FSectionToMergeInfo Info = GetSectionToMergeInfoForLod(LodIdx);

		if (!LodsThatNeedCustomProjection[LodIdx])
		{
			// no need, lod will be auto generated by built in mesh simplification tools
			continue;
		}

		OverallProgress.EnterProgressFrame(1, FText::Format(LOCTEXT("ProcessingLOD", "Processing LOD {0}..."), FText::FromString(FString::FromInt(LodIdx))));
		if (LodMergeConfigs.FindChecked(StrLod)->bUseCustomResolution)
		{
			InSettings.MaterialSettings.TextureSize = MagicMergeResolutionMap.FindChecked(LodMergeConfigs.FindChecked(StrLod)->CustomResolutionOverride);
		}
		else
		{
			InSettings.MaterialSettings.TextureSize = DefaultResolution;
		}

		FLodMergeResult SectionToMaterialForLOD = MergeSections_BakedMaterials_Impl
		(
			Mesh
			, InSettings
			, Info
			, bMaintainOriginalUVLayouts
			, TexturesToExport
			, LodIdx
			, bReplaceContantTextures
			, AssetsToSync
		);
		FinalLodSectionMaterialMap.Add(LodIdx, SectionToMaterialForLOD);
	}

	OverallProgress.EnterProgressFrame(1, LOCTEXT("FinishingMeshBuild", "Building new mesh..."));

	// finish the async build so sections are all up to date in the render data and lod models
	if (bSkeletal)
	{
		USkeletalMesh* SkelMesh = CastChecked<USkeletalMesh>(Mesh);
		SkelMesh->Build();
		FSkinnedAssetCompilingManager& Manager = FSkinnedAssetCompilingManager::Get();
		if (Manager.IsAsyncCompilationAllowed(SkelMesh))
		{
			Manager.FinishCompilation({SkelMesh});
		}
	}
	else
	{
		UStaticMesh* StaticMesh = CastChecked<UStaticMesh>(Mesh);
		StaticMesh->Build();
		FStaticMeshCompilingManager& Manager = FStaticMeshCompilingManager::Get();
		if (Manager.IsAsyncCompilationAllowed(StaticMesh))
		{
			Manager.FinishCompilation({StaticMesh});
		}
	}

	// now update final sections using the final section map
	auto UpdateFinalMaterialSectionMappings = [&]()
	{
		for (int32 LodIdx = 0; LodIdx < NumLodsInMesh; LodIdx++)
		{
			if (FinalLodSectionMaterialMap.Contains(LodIdx))
			{
				RemapLODSectionsIfNeeded(Mesh, FinalLodSectionMaterialMap.FindChecked(LodIdx).FinalSectionIdxToMaterialForLod, LodIdx, false, LodIdx);
				RemapClothSectionsIfNeeded(Mesh, FinalLodSectionMaterialMap.FindChecked(LodIdx).NewSectionIndexToOldSectionIndex, InitialSectionMergeInfos[LodIdx].OldSectionToClothAsset, LodIdx, LodIdx);
			}
			else
			{
				// if its auto generated, we still need to remap the sections, based on the lod its generated from
				if (!LodsThatNeedCustomProjection.FindChecked(LodIdx))
				{
					FSectionToMergeInfo InfoForLod = GetSectionToMergeInfoForLod(LodIdx);
					const int32 BaseLodForThisLOD = InfoForLod.GeneratedFromIndex != INDEX_NONE ? InfoForLod.GeneratedFromIndex : 0;
					if (FinalLodSectionMaterialMap.Contains(BaseLodForThisLOD))
					{
						RemapLODSectionsIfNeeded(Mesh, FinalLodSectionMaterialMap.FindChecked(BaseLodForThisLOD).FinalSectionIdxToMaterialForLod, LodIdx, true, BaseLodForThisLOD);
						RemapClothSectionsIfNeeded(Mesh, FinalLodSectionMaterialMap.FindChecked(BaseLodForThisLOD).NewSectionIndexToOldSectionIndex, InitialSectionMergeInfos[LodIdx].OldSectionToClothAsset, LodIdx, BaseLodForThisLOD);
					}
					else
					{
						// user will have to remap the section themselves, but im not sure this case is even possible to hit TBH...?
					}
				}
			}
		}
	};

	OverallProgress.EnterProgressFrame(1, LOCTEXT("UpdatingFinal", "Updating final material mappings..."));

	UpdateFinalMaterialSectionMappings();

	if (bRemoveAllUnusedMaterials)
	{
		// if we removed materials, make sure the sections are still mapped correctly...
		bool bRemovedAnyMaterials = RemoveUnusedMaterials(Mesh);
		if (bRemovedAnyMaterials)
		{
			UpdateFinalMaterialSectionMappings();
		}
	}

	Mesh->PostEditChange();
	AssetsToSync.Add(Mesh);
	FContentBrowserModule& ContentBrowserModule = FModuleManager::LoadModuleChecked<FContentBrowserModule>("ContentBrowser");
	ContentBrowserModule.Get().SyncBrowserToAssets(AssetsToSync, true, true);
	AssetToolsModule.Get().OpenEditorForAssets({Mesh});
}

FMagicMeshSectionMergerLibrary::FLodMergeResult FMagicMeshSectionMergerLibrary::MergeSections_BakedMaterials_Impl
(
	UStreamableRenderAsset* Mesh
	, const FMeshMergingSettings& InSettings
	, FSectionToMergeInfo& Info
	, const bool bMaintainOriginalUVLayouts
	, const TMap<EMagicMergeTextureType, bool>& TexturesToExport
	, const int32 LodIdx
	, const bool bReplaceContantTextures
	, TArray<UObject*>& AssetsToSync
)
{
	FLodMergeResult Ret;
	Ret.LodIdx = LodIdx;

	check(Info.LodIdx == LodIdx);
	const bool bSkeletal = Mesh->IsA(USkeletalMesh::StaticClass());

	// base package name for created textures and materials
	FString BasePackageNameForAssets = Mesh->GetOutermost()->GetName() + "_LOD" + FString::FromInt(LodIdx);

	FSkeletalMeshImportData LodImportDataBackup;
	const FSkeletalMeshModel* ImportedModel = nullptr;
	if (bSkeletal)
	{
		LodImportDataBackup = LoadImportData(CastChecked<USkeletalMesh>(Mesh), LodIdx);
		ImportedModel = CastChecked<USkeletalMesh>(Mesh)->GetImportedModel();
	}

	constexpr bool bMergeMaterialData = true;
	const bool bPropagateMeshData = InSettings.bBakeVertexDataToMesh || (bMergeMaterialData && InSettings.bUseVertexDataForBakingMaterial);

	// Find all unique materials and remap section to unique materials

	TMultiMap<FMeshLODKey, MaterialRemapPair> OutputMaterialsMap;

	// If the user wants to merge materials into a single one
	if (bMergeMaterialData && Info.UniqueMaterials.Num() != 0)
	{
		// Create the merged material
		FFlattenMaterial FlattenMaterial;
		if (bSkeletal)
		{
			FMagicMeshSectionMergerLibrary::CreateMergedMaterial<true>(Info.DataTracker, Info.SectionsToMerge, InSettings, Mesh->GetPathName(), Info.Adapter, Info.UniqueMaterials, Info.CollapsedMaterialMap, OutputMaterialsMap, bMaintainOriginalUVLayouts, TexturesToExport, FlattenMaterial);
		}
		else
		{
			FMagicMeshSectionMergerLibrary::CreateMergedMaterial<false>(Info.DataTracker, Info.SectionsToMerge, InSettings, Mesh->GetPathName(), Info.Adapter, Info.UniqueMaterials, Info.CollapsedMaterialMap, OutputMaterialsMap, bMaintainOriginalUVLayouts, TexturesToExport, FlattenMaterial);
		}

		if (FlattenMaterial.HasData())
		{
			if (bReplaceContantTextures)
			{
				FMaterialUtilities::OptimizeFlattenMaterial(FlattenMaterial);
			}
			// Don't recreate render states with the material update context as we will manually do it through
			// the FStaticMeshComponentRecreateRenderStateContext used below at the creation of the static mesh.
			FMaterialUpdateContext MaterialUpdateContext(FMaterialUpdateContext::EOptions::Default & ~FMaterialUpdateContext::EOptions::RecreateRenderStates);

			UMaterialInstanceConstant* MergedMaterial = CreateProxyMaterial(BasePackageNameForAssets, InSettings, FlattenMaterial, AssetsToSync, &MaterialUpdateContext, Mesh->GetPathName(), Info.LodIdx);
			MergedMaterial->BasePropertyOverrides.bOverride_ShadingModel = true;
			MergedMaterial->BasePropertyOverrides.bOverride_BlendMode = true;
			MergedMaterial->BasePropertyOverrides.ShadingModel = TryDetermineBestShadingModel(Info);
			if (MergedMaterial->BasePropertyOverrides.ShadingModel == MSM_SubsurfaceProfile)
			{
				// try to find a profile for it
				for (const UMaterialInterface* Mat : Info.MaterialsBeingMerged)
				{
					FMaterialShadingModelField ShadingModel = Mat->GetShadingModels();
					if (ShadingModel.CountShadingModels() == 1 && ShadingModel.HasShadingModel(MSM_SubsurfaceProfile))
					{
						if (USubsurfaceProfile* Profile = Mat->GetSubsurfaceProfile_Internal())
						{
							MergedMaterial->bOverrideSubsurfaceProfile = true;
							MergedMaterial->SubsurfaceProfile = Profile;
						}
					}
				}
			}
			MergedMaterial->BasePropertyOverrides.BlendMode = TryDetermineBestBlendMode(Info);

			Ret.BakedMaterialForLOD = MergedMaterial;

			TArray<FSectionInfo> UniqueSectionBackup;

			bool bAnySectionUsedForCollision = false;
			bool bAnySectionCastShadow = false;
			bool bAynSectionVisibleInRayTracing = false;
			bool bAnySectionForceOpaque = false;
			for (int32 UniqueSectionIdx = 0; UniqueSectionIdx < Info.DataTracker.NumberOfUniqueSections(); UniqueSectionIdx++)
			{
				auto Idx = UniqueSectionBackup.Add(Info.DataTracker.GetSection(UniqueSectionIdx));
				bAnySectionUsedForCollision |= UniqueSectionBackup[Idx].EnabledProperties.Contains(GET_MEMBER_NAME_CHECKED(FStaticMeshSection, bEnableCollision));
				bAnySectionCastShadow |= UniqueSectionBackup[Idx].EnabledProperties.Contains(GET_MEMBER_NAME_CHECKED(FStaticMeshSection, bCastShadow));
				bAynSectionVisibleInRayTracing |= UniqueSectionBackup[Idx].EnabledProperties.Contains(GET_MEMBER_NAME_CHECKED(FStaticMeshSection, bVisibleInRayTracing));
				bAnySectionForceOpaque |= UniqueSectionBackup[Idx].EnabledProperties.Contains(GET_MEMBER_NAME_CHECKED(FStaticMeshSection, bForceOpaque));
			}
			TArray<UMaterialInterface*> UniqueMaterialBackup = Info.UniqueMaterials;
			Info.UniqueMaterials.Empty(1);

			//we need to point all "SectionsToMerge" add index 0
			Info.UniqueMaterials.Add(MergedMaterial);
			FSectionInfo NewSection;
			NewSection.Material = MergedMaterial;
			NewSection.MaterialSlotName = MergedMaterial->GetFName();

			if (bAnySectionCastShadow)
			{
				NewSection.EnabledProperties.Add(GET_MEMBER_NAME_CHECKED(FStaticMeshSection, bCastShadow));
			}
			if (bAnySectionUsedForCollision)
			{
				NewSection.EnabledProperties.Add(GET_MEMBER_NAME_CHECKED(FStaticMeshSection, bEnableCollision));
			}
			if (bAynSectionVisibleInRayTracing)
			{
				NewSection.EnabledProperties.Add(GET_MEMBER_NAME_CHECKED(FStaticMeshSection, bVisibleInRayTracing));
			}
			if (bAnySectionForceOpaque)
			{
				NewSection.EnabledProperties.Add(GET_MEMBER_NAME_CHECKED(FStaticMeshSection, bForceOpaque));
			}

			Info.DataTracker.AddBakedMaterialSection(NewSection);

			Info.DataTracker.ResetSectionRemappings();
			for (int32 SectionIdx = 0; SectionIdx < Info.AllSectionNamesInLod.Num(); SectionIdx++)
			{
				if (Info.SectionsToMerge.Contains(SectionIdx))
				{
					// point it at 0
					Info.DataTracker.AddSectionRemapping(0, LodIdx, SectionIdx, 0);
					Ret.FinalSectionIdxToMaterialForLod.Add(0, MergedMaterial);
					Ret.OldSectionIndexToNewSectionIndex.Add(SectionIdx, 0);
					Ret.NewSectionIndexToOldSectionIndex.Add(0, SectionIdx);
				}
				else
				{
					//add back the original material and point it to that index
					if (UniqueSectionBackup.IsValidIndex(SectionIdx))
					{
						int32 UniqueIdx = Info.DataTracker.AddSection(UniqueSectionBackup[SectionIdx]);
						Info.DataTracker.AddSectionRemapping(0, LodIdx, SectionIdx, UniqueIdx);
						Info.UniqueMaterials.Add(UniqueSectionBackup[SectionIdx].Material);
						Ret.FinalSectionIdxToMaterialForLod.Add(UniqueIdx, UniqueSectionBackup[SectionIdx].Material);
						Ret.OldSectionIndexToNewSectionIndex.Add(SectionIdx, UniqueIdx);
						Ret.NewSectionIndexToOldSectionIndex.Add(UniqueIdx, SectionIdx);
					}
					else
					{
						// this really shouldnt happen but this prevents a crash						
						Info.DataTracker.AddSectionRemapping(0, LodIdx, SectionIdx, 0);
						Ret.FinalSectionIdxToMaterialForLod.Add(0, MergedMaterial);
						Ret.OldSectionIndexToNewSectionIndex.Add(SectionIdx, 0);
						Ret.NewSectionIndexToOldSectionIndex.Add(0, SectionIdx);
					}
				}
			}
		}
	}

	PolygonGroupMap RemapPolygonGroups = GetPolygonRemapMap(!bSkeletal ? CastChecked<UStaticMesh>(Mesh) : nullptr, Info.DataTracker, LodIdx);
	// Create the merged mesh
	FMeshDescription MergedRawMesh;
	if (bSkeletal)
	{
		FSkeletalMeshAttributes(MergedRawMesh).Register();
		RemapPolygonGroupsImpl<true>(Info.DataTracker, Info.SectionsToMerge, RemapPolygonGroups, LodIdx, MergedRawMesh);
	}
	else
	{
		RemapPolygonGroupsImpl<false>(Info.DataTracker, Info.SectionsToMerge, RemapPolygonGroups, LodIdx, MergedRawMesh);
	}

	FMeshSectionInfoMap StaticMeshSectionInfoMapForLOD;

	if (bSkeletal)
	{
		CommitSkeletalMeshLOD(CastChecked<USkeletalMesh>(Mesh), Info.DataTracker, MergedRawMesh, InSettings, Info.UniqueMaterials, Info.LodIdx, LodImportDataBackup, StaticMeshSectionInfoMapForLOD);
	}
	else
	{
		CommitStaticMeshLOD(CastChecked<UStaticMesh>(Mesh), Info.DataTracker, MergedRawMesh, InSettings, Info.UniqueMaterials, Info.LodIdx, StaticMeshSectionInfoMapForLOD);
	}

	UpdateFinalMaterials(Mesh, Info.UniqueMaterials, Info.DataTracker, Info.LODMaterialsToKeep, Info.SectionToMaterialBackupPerLOD, Info.LodIdx, Info.GeneratedFromIndex);

	if (UStaticMesh* Static = Cast<UStaticMesh>(Mesh))
	{
		int32 NumberOfSectionsInOldLod = Static->GetSectionInfoMap().GetSectionNumber(Info.LodIdx);
		for (int32 Sec = 0; Sec < NumberOfSectionsInOldLod; Sec++)
		{
			if (Static->GetSectionInfoMap().IsValidSection(Info.LodIdx, Sec))
			{
				Static->GetSectionInfoMap().Remove(LodIdx, Sec);
			}
		}

		int32 NumberOfSectionsInNewLod = StaticMeshSectionInfoMapForLOD.GetSectionNumber(Info.LodIdx);
		for (int32 Sec = 0; Sec < NumberOfSectionsInNewLod; Sec++)
		{
			Static->GetSectionInfoMap().Set(Info.LodIdx, Sec, StaticMeshSectionInfoMapForLOD.Get(Info.LodIdx, Sec));
		}

		//Set the Imported version before calling the build
#if ENGINE_MINOR_VERSION > 6
		Static->SetImportVersion(EImportStaticMeshVersion::LastVersion);
#else
		Static->ImportVersion = EImportStaticMeshVersion::LastVersion;
#endif
		// Ensure the new mesh is not referencing non standalone materials
		FMeshMergeHelpers::FixupNonStandaloneMaterialReferences(Static);
	}
	return Ret;
}

bool GetTexelDensity(const FBoxSphereBounds& MeshBounds, const FMaterialProxySettings& Settings, float& OutTexelDensity)
{
	if (Settings.TextureSizingType == ETextureSizingType::TextureSizingType_AutomaticFromMeshScreenSize)
	{
		OutTexelDensity = FMaterialUtilities::ComputeRequiredTexelDensityFromScreenSize(Settings.MeshMaxScreenSizePercent, MeshBounds.SphereRadius);
		return true;
	}
	else if (Settings.TextureSizingType == ETextureSizingType::TextureSizingType_AutomaticFromMeshDrawDistance)
	{
		OutTexelDensity = FMaterialUtilities::ComputeRequiredTexelDensityFromDrawDistance(Settings.MeshMinDrawDistance, MeshBounds.SphereRadius);
		return true;
	}
	else if (Settings.TextureSizingType == ETextureSizingType::TextureSizingType_AutomaticFromTexelDensity)
	{
		OutTexelDensity = Settings.TargetTexelDensityPerMeter;
		return true;
	}

	return false;
}


bool ResolveTexelDensity(const FBoxSphereBounds& MeshBounds, FMaterialProxySettings& Settings)
{
	if (GetTexelDensity(MeshBounds, Settings, Settings.TargetTexelDensityPerMeter))
	{
		Settings.TextureSizingType = ETextureSizingType::TextureSizingType_AutomaticFromTexelDensity;
		return true;
	}

	return false;
}

FElementIDRemappings RemovePolygonsFromSectionsWeArentMerging(const TSet<int32>& SectionsToMerge, FMeshDescription* Desc)
{
	TArray<FPolygonID> RemoveMe;
	for (FPolygonGroupID SourcePolygonGroupID : Desc->PolygonGroups().GetElementIDs())
	{
		if (!SectionsToMerge.Contains(SourcePolygonGroupID.GetValue()))
		{
			RemoveMe.Append(Desc->GetPolygonGroupPolygonIDs(SourcePolygonGroupID));
		}
	}
	Desc->DeletePolygons(RemoveMe);
	FElementIDRemappings Remappings;
	Desc->Compact(Remappings);
	return Remappings;
}

template <bool bSkeletal>
void FMagicMeshSectionMergerLibrary::CreateMergedMaterial
(
	FCustomMeshMergeDataTracker& InDataTracker
	, const TSet<int32>& SectionsToMerge
	, const FMeshMergingSettings& InSettings
	, const FString& MeshPathName
	, IMaterialBakingAdapter* InAdapter
	, const TArray<UMaterialInterface*>& InUniqueMaterials
	, const TMap<UMaterialInterface*, UMaterialInterface*>& InCollapsedMaterialMap
	, TMultiMap<FMeshLODKey, MaterialRemapPair>& InOutputMaterialsMap
	, const bool bMaintainOriginalUVLayouts
	, const TMap<EMagicMergeTextureType, bool>& TexturesToExport
	, FFlattenMaterial& OutFlattenMaterial
)
{
	OutFlattenMaterial.ReleaseData();

	FMaterialProxySettings MaterialProxySettings = InSettings.MaterialSettings;
	if (ResolveTexelDensity(InAdapter->GetBounds(), MaterialProxySettings))
	{
		MaterialProxySettings.TextureSize = InDataTracker.GetTextureSizeFromTargetTexelDensity(MaterialProxySettings.TargetTexelDensityPerMeter);
		MaterialProxySettings.TextureSizingType = ETextureSizingType::TextureSizingType_UseSingleTextureSize;
	}

	UMaterialOptions* MaterialOptions = FMagicMeshSectionMergerLibrary::PopulateMaterialOptions(MaterialProxySettings);

	// For each unique material calculate how 'important' they are
	TArray<float> MaterialImportanceValues;
	DetermineMaterialImportance(InUniqueMaterials, SectionsToMerge, MaterialImportanceValues);

	TArray<FMeshData> GlobalMeshSettings;
	TArray<FMaterialData> GlobalMaterialSettings;
	TArray<float> SectionMaterialImportanceValues;

	TMap<EMaterialProperty, FIntPoint> PropertySizes;
	for (const FPropertyEntry& Entry : MaterialOptions->Properties)
	{
		if (!Entry.bUseConstantValue && Entry.Property != MP_MAX)
		{
			PropertySizes.Add(Entry.Property, Entry.bUseCustomSize ? Entry.CustomSize : MaterialOptions->TextureSize);
		}
	}
	// If we are generating a single LOD and want to merge materials we can utilize texture space better by generating unique UVs
	// for the merged mesh and baking out materials using those UVs
	typedef TTuple<UStaticMesh*, int32> FMeshLODTuple;
	typedef TFuture<TArray<FVector2D>> FUVComputeFuture;
	TMap<FMeshLODTuple, FUVComputeFuture> MeshLODsTextureCoordinates;
	TMap<int32, FMeshLODTuple> MeshDataAwaitingResults;

	FMeshDescription* MeshDescriptionCopy = new FMeshDescription();
	FElementIDRemappings Remappings;

	for (TConstRawMeshIterator RawMeshIterator = InDataTracker.GetConstRawMeshIterator(); RawMeshIterator; ++RawMeshIterator)
	{
		const FMeshLODKey& Key = RawMeshIterator.Key();
		const FMeshDescription& RawMesh = RawMeshIterator.Value();
		const bool bRequiresUniqueUVs = InDataTracker.DoesMeshLODRequireUniqueUVs(Key);

		const FMeshDescription* MeshDescription = InDataTracker.GetRawMeshPtr(Key);

		// remove polygons assigned to sections we arent merging so that it makes a more optimized uv layout,
		// but dont modify the original mesh description, make a copy and then we will map the UV's back later to the original via Remappings
		if (!bMaintainOriginalUVLayouts)
		{
			*MeshDescriptionCopy = *MeshDescription;
			Remappings = RemovePolygonsFromSectionsWeArentMerging(SectionsToMerge, MeshDescriptionCopy);
		}
		else
		{
			MeshDescriptionCopy = nullptr;
		}

		// Retrieve all sections and materials for key
		TArray<SectionRemapPair> SectionRemapPairs;
		InDataTracker.GetMappingsForMeshLOD(Key, SectionRemapPairs);

		// Contains unique materials used for this key, and the accompanying section index which point to the material
		TMap<UMaterialInterface*, TArray<int32>> MaterialAndSectionIndices;

		for (const SectionRemapPair& RemapPair : SectionRemapPairs)
		{
			const int32 UniqueIndex = RemapPair.Value;
			const int32 SectionIndex = RemapPair.Key;
			TArray<int32>& SectionIndices = MaterialAndSectionIndices.FindOrAdd(InCollapsedMaterialMap.FindChecked(InDataTracker.GetMaterialForSectionIndex(UniqueIndex)));
			SectionIndices.Add(SectionIndex);
		}

		for (TPair<UMaterialInterface*, TArray<int32>>& MaterialSectionIndexPair : MaterialAndSectionIndices)
		{
			UMaterialInterface* Material = MaterialSectionIndexPair.Key;
			const int32 MaterialIndex = InUniqueMaterials.IndexOfByKey(Material);
			const TArray<int32>& SectionIndices = MaterialSectionIndexPair.Value;

			bool bMaterialNeedsBake = false;
			for (const int32 SecIdx : SectionIndices)
			{
				if (SectionsToMerge.Contains(SecIdx))
				{
					bMaterialNeedsBake = true;
				}
			}

			if (!bMaterialNeedsBake)
			{
				continue;
			}

			FMaterialData MaterialData;
			MaterialData.Material = InCollapsedMaterialMap.FindChecked(Material);
			MaterialData.PropertySizes = PropertySizes;

			FMeshData NewMeshData;
			const bool bUseMeshData = !bMaintainOriginalUVLayouts;
			if (bUseMeshData)
			{
				NewMeshData.Mesh = Key.GetMesh();
				NewMeshData.MeshDescription = MeshDescriptionCopy;
				NewMeshData.VertexColorHash = Key.GetVertexColorHash();
				NewMeshData.bMirrored = false;
				NewMeshData.MaterialIndices = SectionIndices;
			}

			auto CompareMaterialData = [&InSettings](const FMaterialData& LHS, const FMaterialData& RHS)
			{
				return InSettings.bMergeEquivalentMaterials ? FMaterialKey(LHS.Material) == FMaterialKey(RHS.Material) : LHS.Material == RHS.Material;
			};

			auto CompareMeshData = [](const FMeshData& LHS, const FMeshData& RHS)
			{
				return (LHS.Mesh == RHS.Mesh) && (LHS.MaterialIndices == RHS.MaterialIndices) && (LHS.bMirrored == RHS.bMirrored) && (LHS.VertexColorHash == RHS.VertexColorHash);
			};

			// Find material & mesh pair
			int32 MeshDataIndex = INDEX_NONE;
			for (int32 GlobalMaterialSettingsIndex = 0; GlobalMaterialSettingsIndex < GlobalMaterialSettings.Num(); ++GlobalMaterialSettingsIndex)
			{
				if (CompareMaterialData(GlobalMaterialSettings[GlobalMaterialSettingsIndex], MaterialData) &&
					CompareMeshData(GlobalMeshSettings[GlobalMaterialSettingsIndex], NewMeshData))
				{
					MeshDataIndex = GlobalMaterialSettingsIndex;
					break;
				}
			}

			// We've found a match, no need to process this mesh/material pair
			if (MeshDataIndex == INDEX_NONE)
			{
				// We're processing a new pair
				MeshDataIndex = GlobalMeshSettings.Num();

				FMeshData& MeshData = GlobalMeshSettings.Emplace_GetRef(NewMeshData);
				GlobalMaterialSettings.Add(MaterialData);
				SectionMaterialImportanceValues.Add(MaterialImportanceValues[MaterialIndex]);

				if (bUseMeshData)
				{
					// if it has vertex color/*WedgetColors.Num()*/, it should also use light map UV index
					// we can't do this for all meshes, but only for the mesh that has vertex color.
					if (bRequiresUniqueUVs || MeshData.MeshDescription->VertexInstances().Num() > 0)
					{
						const int32 LightMapUVIndex = InAdapter->LightmapUVIndex();

						TVertexInstanceAttributesConstRef<FVector2f> VertexInstanceUVs = FStaticMeshConstAttributes(*MeshData.MeshDescription).GetVertexInstanceUVs();
						if (!bSkeletal && InSettings.bReuseMeshLightmapUVs && VertexInstanceUVs.GetNumElements() > 0 && VertexInstanceUVs.GetNumChannels() > LightMapUVIndex)
						{
							MeshData.TextureCoordinateIndex = LightMapUVIndex;
						}
						else
						{
							check(MeshDescriptionCopy);

							// Verify if we started an async task to generate UVs for this static mesh & LOD
							FMeshLODTuple Tuple(Key.GetMesh(), Key.GetLODIndex());
							if (!MeshLODsTextureCoordinates.Find(Tuple))
							{
								// No job found yet, fire an async task
								MeshLODsTextureCoordinates.Add
								(
									Tuple
									, Async
									(
										EAsyncExecution::Thread
										, [&MeshDescriptionCopy, MaterialOptions]()
										{
											TArray<FVector2D> UniqueTextureCoordinates;
											GenerateNewUVs(*MeshDescriptionCopy, MaterialOptions->TextureSize.GetMax(), false, UniqueTextureCoordinates);
											ScaleTextureCoordinatesToBox(FBox2D(FVector2D::ZeroVector, FVector2D(1, 1)), UniqueTextureCoordinates);
											return UniqueTextureCoordinates;
										}
									)
								);
							}
							// Keep track of the fact that this mesh is waiting for the UV computation to finish
							MeshDataAwaitingResults.Add(MeshDataIndex, Tuple);
						}
					}

					InAdapter->ApplySettings(Key.GetLODIndex(), MeshData);
				}
			}

			for (const auto& OriginalSectionIndex : SectionIndices)
			{
				InOutputMaterialsMap.Add(Key, MaterialRemapPair(OriginalSectionIndex, MeshDataIndex));
			}
		}
	}

	// Fetch results from the async UV computation tasks
	for (auto MeshData : MeshDataAwaitingResults)
	{
		GlobalMeshSettings[MeshData.Key].CustomTextureCoordinates = MeshLODsTextureCoordinates[MeshData.Value].Get();
	}

	TArray<FMeshData*> MeshSettingPtrs;
	for (int32 SettingsIndex = 0; SettingsIndex < GlobalMeshSettings.Num(); ++SettingsIndex)
	{
		MeshSettingPtrs.Add(&GlobalMeshSettings[SettingsIndex]);
	}

	TArray<FMaterialData*> MaterialSettingPtrs;
	for (int32 SettingsIndex = 0; SettingsIndex < GlobalMaterialSettings.Num(); ++SettingsIndex)
	{
		MaterialSettingPtrs.Add(&GlobalMaterialSettings[SettingsIndex]);
	}

	if (!bMaintainOriginalUVLayouts)
	{
		check(MeshDescriptionCopy);
		// We must keep vertex data in order to properly generate unique UVs
		FMeshMergingSettings RemapUVMergeSettings = InSettings;
		RemapUVMergeSettings.bBakeVertexDataToMesh = true;

		FMeshDescription MergedRawMesh;
		if (bSkeletal)
		{
			FSkeletalMeshAttributes(MergedRawMesh).Register();
		}
		else
		{
			FStaticMeshAttributes(MergedRawMesh).Register();
		}
		int32 LodIndex = 0;
		MergedRawMesh = *InDataTracker.FindRawMeshAndLODIndex(0, LodIndex);

		// Create texture coords for the merged mesh
		TArray<FVector2D> GlobalTextureCoordinates;
		const bool bSuccess = GenerateNewUVs(*MeshDescriptionCopy, MaterialOptions->TextureSize.GetMax(), true, GlobalTextureCoordinates);
		if (bSuccess)
		{
			ScaleTextureCoordinatesToBox(FBox2D(FVector2D::ZeroVector, FVector2D(1, 1)), GlobalTextureCoordinates);

			// copy UVs back to the un-merged mesh's custom texture coords
			// iterate the raw meshes in the same way as when we combined the mesh above in RemapPolygonGroupsImpl()
			int32 GlobalUVIndex = 0;
			for (TConstRawMeshIterator RawMeshIterator = InDataTracker.GetConstRawMeshIterator(); RawMeshIterator; ++RawMeshIterator)
			{
				const FMeshDescription& RawMesh = RawMeshIterator.Value();

				// Build a local array for this raw mesh
				TArray<FVector2D> UniqueTextureCoordinates;
				UniqueTextureCoordinates.SetNumUninitialized(MeshDescriptionCopy->VertexInstances().Num());
				for (FVector2D& UniqueTextureCoordinate : UniqueTextureCoordinates)
				{
					UniqueTextureCoordinate = GlobalTextureCoordinates[GlobalUVIndex++];
				}

				// copy to mesh data
				for (FMeshData& MeshData : GlobalMeshSettings)
				{
					MeshData.CustomTextureCoordinates = UniqueTextureCoordinates;
					MeshData.MeshDescription = MeshDescriptionCopy;
				}
			}

			// Dont smear borders as we will copy back non-pink pixels
			for (FMaterialData& MaterialData : GlobalMaterialSettings)
			{
				MaterialData.bPerformBorderSmear = false;
			}
		}
		else
		{
			UE_LOG(LogMagicSectionMerge, Warning, TEXT("GenerateUniqueUVsForStaticMesh: Failed to pack UVs for static mesh"));
		}
	}

	TArray<FFlattenMaterial> FlattenedMaterials;

	// This scope ensures BakeOutputs is never used after TransferOutputToFlatMaterials
	{
		TArray<FBakeOutput> BakeOutputs;
		IMaterialBakingModule& MaterialBakingModule = FModuleManager::Get().LoadModuleChecked<IMaterialBakingModule>("MaterialBaking");

		// If we're working with a new set of UVs, we can bake all materials directly to the same bake output
		// as our remapped UVs for each mesh don't overlap.
		if (!bMaintainOriginalUVLayouts)
		{
			check(MeshDescriptionCopy);
			FBakeOutput& BakeOutput = BakeOutputs.Emplace_GetRef();
			Remappings.NewPolygonGroupIndexLookup;

			// remap the material indices from the copy description, it has less polygroups now
			for (FMeshData* MeshPtr : MeshSettingPtrs)
			{
				TArray<int32> NewIndices;
				for (int32 SecIdx : MeshPtr->MaterialIndices)
				{
					NewIndices.Add(Remappings.GetRemappedPolygonGroupID(SecIdx));
				}
				MeshPtr->MaterialIndices = NewIndices;
			}
			MaterialBakingModule.BakeMaterials(MaterialSettingPtrs, MeshSettingPtrs, BakeOutput);
		}
		else
		{
			MaterialBakingModule.BakeMaterials(MaterialSettingPtrs, MeshSettingPtrs, BakeOutputs);
		}

		FMagicMeshSectionMergerLibrary::TransferOutputToFlatMaterials(GlobalMaterialSettings, BakeOutputs, FlattenedMaterials);
	}

	for (const FPropertyEntry& Entry : MaterialOptions->Properties)
	{
		if (Entry.Property != MP_MAX)
		{
			EFlattenMaterialProperties OldProperty = FMagicMeshSectionMergerLibrary::ToFlattenProperty(Entry.Property);
			if (ensure(OldProperty != EFlattenMaterialProperties::NumFlattenMaterialProperties))
			{
				OutFlattenMaterial.SetPropertySize(OldProperty, Entry.bUseCustomSize ? Entry.CustomSize : MaterialOptions->TextureSize);
			}
		}
	}

	TArray<FUVOffsetScalePair> UVTransforms;
	if (!bMaintainOriginalUVLayouts)
	{
		// copy non-pink pixels over the dest texture rather than 
		// copying sub-charts
		TArray<FBox2D> MaterialBoxes;
		MaterialBoxes.SetNumUninitialized(GlobalMaterialSettings.Num());
		for (FBox2D& Box2D : MaterialBoxes)
		{
			Box2D = FBox2D(FVector2D(0.0f, 0.0f), FVector2D(1.0f, 1.0f));
		}

		FMagicMeshSectionMergerLibrary::FlattenBinnedMaterials(FlattenedMaterials, MaterialBoxes, 0, true, OutFlattenMaterial, UVTransforms);

		static const FUVOffsetScalePair NoUVTransform = {FVector2D::Zero(), FVector2D::One()};
		UVTransforms.Init(NoUVTransform, GlobalMaterialSettings.Num());
	}
	else
	{
		/** Reweighting */
		float TotalValue = 0.0f;
		for (const float& Value : SectionMaterialImportanceValues)
		{
			TotalValue += Value;
		}

		float Multiplier = 1.0f / TotalValue;

		for (float& Value : SectionMaterialImportanceValues)
		{
			Value *= Multiplier;
		}
		/** End reweighting */

		TArray<FBox2D> MaterialBoxes;
		FMaterialUtilities::GeneratedBinnedTextureSquares(FVector2D(1.0f, 1.0f), SectionMaterialImportanceValues, MaterialBoxes);
		FMagicMeshSectionMergerLibrary::FlattenBinnedMaterials(FlattenedMaterials, MaterialBoxes, InSettings.GutterSize, false, OutFlattenMaterial, UVTransforms);
	}

	// Adjust UVs for merged sections
	{
		TArray<uint32> ProcessedMaterials;
		for (TPair<FMeshLODKey, MaterialRemapPair>& MappingPair : InOutputMaterialsMap)
		{
			if (MappingPair.Key.GetMeshIndex() == 0 && !ProcessedMaterials.Contains(MappingPair.Value.Key))
			{
				// Retrieve raw mesh data for this component and lod pair
				FMeshDescription* RawMesh = InDataTracker.GetRawMeshPtr(MappingPair.Key);
				if (MeshDescriptionCopy)
				{
					check(MeshDescriptionCopy != RawMesh);
				}

				FMeshData& MeshData = GlobalMeshSettings[MappingPair.Value.Value];
				const FUVOffsetScalePair& UVTransform = UVTransforms[MappingPair.Value.Value];

				const uint32 MaterialIndex = MappingPair.Value.Key;
				ProcessedMaterials.Add(MaterialIndex);

				if (RawMesh->Vertices().Num())
				{
					TVertexInstanceAttributesRef<FVector2f> TargetVertexInstanceUVs = FStaticMeshAttributes(*RawMesh).GetVertexInstanceUVs();
					int32 NumUVChannel = FMath::Min(TargetVertexInstanceUVs.GetNumChannels(), (int32)MAX_MESH_TEXTURE_COORDS);
					for (int32 UVChannelIdx = 0; UVChannelIdx < NumUVChannel; ++UVChannelIdx)
					{
						for (FVertexInstanceID TargetVertexInstanceID : RawMesh->VertexInstances().GetElementIDs())
						{
							FVertexInstanceID SourceVertexInstanceID = TargetVertexInstanceID;
							if (UVChannelIdx == 0 && MeshDescriptionCopy)
							{
								SourceVertexInstanceID = Remappings.GetRemappedVertexInstanceID(TargetVertexInstanceID);
								if (!Remappings.NewVertexInstanceIndexLookup.IsValidIndex(TargetVertexInstanceID))
								{
									continue;
								}
							}

							if (SourceVertexInstanceID.GetValue() < 0)
							{
								continue;
							}

							FVector2D UV = FVector2D(TargetVertexInstanceUVs.Get(SourceVertexInstanceID, UVChannelIdx));
							if (UVChannelIdx == 0)
							{
								if (MeshData.CustomTextureCoordinates.Num())
								{
									if (MeshData.CustomTextureCoordinates.IsValidIndex(SourceVertexInstanceID.GetValue()))
									{
										UV = MeshData.CustomTextureCoordinates[SourceVertexInstanceID.GetValue()];
									}
								}
								else if (MeshData.TextureCoordinateIndex != 0)
								{
									check(MeshData.TextureCoordinateIndex < NumUVChannel);
									UV = FVector2D(TargetVertexInstanceUVs.Get(SourceVertexInstanceID, MeshData.TextureCoordinateIndex));
								}
							}

							const TArray<FPolygonID>& Polygons = RawMesh->GetVertexInstanceConnectedPolygons(TargetVertexInstanceID);
							for (FPolygonID PolygonID : Polygons)
							{
								FPolygonGroupID PolygonGroupID = RawMesh->GetPolygonPolygonGroup(PolygonID);
								if (!SectionsToMerge.Contains(PolygonGroupID.GetValue()))
								{
									// dont modify uvs of sections we arent merging
									continue;
								}

								if (PolygonGroupID.GetValue() == MaterialIndex)
								{
									if (UVTransform.Value != FVector2D::ZeroVector)
									{
										TargetVertexInstanceUVs.Set(TargetVertexInstanceID, UVChannelIdx, FVector2f(UV * UVTransform.Value + UVTransform.Key));
										break;
									}
								}
							}
						}
					}
				}
			}
		}
	}
	OutFlattenMaterial.UVChannel = INDEX_NONE;
}

template <bool bSkeletal>
void FMagicMeshSectionMergerLibrary::RemapPolygonGroupsImpl
(
	FCustomMeshMergeDataTracker& InDataTracker
	, const TSet<int32>& SectionsToMerge
	, const PolygonGroupMap& InRemapPolygonGroups
	, const int32 LodIdx
	, FMeshDescription& OutMergedRawMesh
)
{
	{
		if (bSkeletal)
		{
			FSkeletalMeshAttributes(OutMergedRawMesh).Register();
		}
		else
		{
			FStaticMeshAttributes(OutMergedRawMesh).Register();
		}

		int32 LODIndex = LodIdx;
		const FMeshDescription* RawMeshPtr = InDataTracker.FindRawMeshAndLODIndex(0, LODIndex);

		if (RawMeshPtr != nullptr)
		{
			InDataTracker.AddComponentToWedgeMapping(0, LodIdx, OutMergedRawMesh.VertexInstances().Num());
			FMeshDescription TargetMesh = *RawMeshPtr;
			const TPolygonGroupAttributesConstRef<FName> SourceImportedMaterialSlotNames = RawMeshPtr->PolygonGroupAttributes().GetAttributesRef<FName>(MeshAttribute::PolygonGroup::ImportedMaterialSlotName);
			const TPolygonGroupAttributesRef<FName> TargetImportedMaterialSlotNames = TargetMesh.PolygonGroupAttributes().GetAttributesRef<FName>(MeshAttribute::PolygonGroup::ImportedMaterialSlotName);

			PolygonGroupMap RemapPolygonGroups;
			// remap the polygon groups
			{
				// merged section will always be zero
				const FPolygonGroupID ZeroPolygonGroupID(0);
				if (!TargetMesh.PolygonGroups().IsValid(ZeroPolygonGroupID))
				{
					TargetMesh.CreatePolygonGroupWithID(ZeroPolygonGroupID);
					TargetImportedMaterialSlotNames[ZeroPolygonGroupID] = RawMeshPtr->PolygonGroups().IsValid(ZeroPolygonGroupID) ? SourceImportedMaterialSlotNames[ZeroPolygonGroupID] : FName(TEXT("DefaultMaterialName"));
				}

				for (FPolygonGroupID SourcePolygonGroupID : RawMeshPtr->PolygonGroups().GetElementIDs())
				{
					const bool bMergingThisSection = SectionsToMerge.Contains(SourcePolygonGroupID);
					if (bMergingThisSection)
					{
						RemapPolygonGroups.Add(SourcePolygonGroupID, ZeroPolygonGroupID);
					}
					else
					{
						const FPolygonGroupID Id = InRemapPolygonGroups.FindChecked(SourcePolygonGroupID);
						if (!TargetMesh.PolygonGroups().IsValid(Id))
						{
							TargetMesh.CreatePolygonGroupWithID(Id);
							TargetImportedMaterialSlotNames[Id] = RawMeshPtr->PolygonGroups().IsValid(SourcePolygonGroupID) ? SourceImportedMaterialSlotNames[SourcePolygonGroupID] : FName(TEXT("DefaultMaterialName"));
						}
						RemapPolygonGroups.Add(SourcePolygonGroupID, Id);
					}
				}
			}

			TargetMesh.RemapPolygonGroups(RemapPolygonGroups);
			OutMergedRawMesh = TargetMesh;
		}
	}
}

void FMagicMeshSectionMergerLibrary::MergeIdenticalMaterialSlots(USkeletalMesh* Mesh)
{
	Mesh->WaitForPendingInitOrStreaming();
	const int32 NumLods = Mesh->GetLODNum();

	FScopedSlowTask OverallProgress = FScopedSlowTask(NumLods + 2, LOCTEXT("MergingIdentical", "Merging Identical Material Slots"));
	OverallProgress.MakeDialog();

	const TMap<int32, TMap<int32, UMaterialInterface*>> SectionToMaterialPerLOD = GetSectionToMaterialPerLOD(Mesh);

	for (int32 LodIdx = 0; LodIdx < NumLods; LodIdx++)
	{
		if (!Mesh->IsReductionActive(LodIdx) || LodIdx == 0)
		{
			OverallProgress.EnterProgressFrame(1, FText::Format(LOCTEXT("ProcessingLOD", "Processing LOD {0}"), FText::FromString(FString::FromInt(LodIdx))));

			const FSkeletalMeshImportData LodImportDataBackup = LoadImportData(Mesh, LodIdx);
			auto& LodRenderData = Mesh->GetResourceForRendering()->LODRenderData[LodIdx];

			FMeshDescription Description;
#if ENGINE_MINOR_VERSION < 4
			Mesh->GetMeshDescription(LodIdx, Description);
#else
			Mesh->CloneMeshDescription(LodIdx, Description);
#endif
			FElementIDRemappings RemapInformation;
			Description.Compact(RemapInformation);

			const TMap<int32, UMaterialInterface*>& SectionToMaterial = SectionToMaterialPerLOD.FindChecked(LodIdx);
			TMap<UMaterialInterface*, TArray<int32>> MaterialToSections;
			for (const TPair<int32, UMaterialInterface*>& SectionAndMat : SectionToMaterial)
			{
				MaterialToSections.FindOrAdd(SectionAndMat.Value).AddUnique(SectionAndMat.Key);
			}

			for (const TPair<UMaterialInterface*, TArray<int32>> MatAndSections : MaterialToSections)
			{
				// dont merge clothing slots
				TArray<int32> SectionsForMat = MatAndSections.Value.FilterByPredicate
				(
					[&](const int32 SecIdx)
					{
						return !LodRenderData.RenderSections[SecIdx].HasClothingData();
					}
				);

				if (SectionsForMat.Num() > 1)
				{
					for (int32 I = 1; I < SectionsForMat.Num(); I++)
					{
						Description.TransferPolygonGroup(SectionsForMat[I], SectionsForMat[0]);
					}
				}
			}
			Description.Compact(RemapInformation);
			FSkeletalMeshImportData NewLodImportData = FSkeletalMeshImportData::CreateFromMeshDescription(Description);
			NewLodImportData.MorphTargets = LodImportDataBackup.MorphTargets;
			NewLodImportData.MorphTargetNames = LodImportDataBackup.MorphTargetNames;
			NewLodImportData.MorphTargetModifiedPoints = LodImportDataBackup.MorphTargetModifiedPoints;
			SaveImportData(Mesh, LodIdx, NewLodImportData);
#if ENGINE_MINOR_VERSION < 4
			Mesh->SetLODImportedDataVersions(LodIdx, ESkeletalMeshGeoImportVersions::LatestVersion, ESkeletalMeshSkinningImportVersions::LatestVersion);
			Mesh->SetUseLegacyMeshDerivedDataKey(false);
#endif
			Mesh->InvalidateDeriveDataCacheGUID();
		}
	}

	OverallProgress.EnterProgressFrame(1, LOCTEXT("BuildingMesh", "Building Mesh and removing old materials..."));

	Mesh->Build();
	FSkinnedAssetCompilingManager& Manager = FSkinnedAssetCompilingManager::Get();
	if (Manager.IsAsyncCompilationAllowed(Mesh))
	{
		Manager.FinishCompilation({Mesh});
	}

	RemoveUnusedMaterials(Mesh);

	Mesh->PostEditChange();
	Mesh->MarkPackageDirty();
}

void FMagicMeshSectionMergerLibrary::MergeIdenticalMaterialSlots(UStaticMesh* Mesh)
{
	Mesh->WaitForPendingInitOrStreaming();

	const int32 NumLods = Mesh->GetNumLODs();

	FScopedSlowTask OverallProgress = FScopedSlowTask(NumLods + 2, LOCTEXT("MergingIdentical", "Merging Identical Material Slots"));
	OverallProgress.MakeDialog();

	const TMap<int32, TMap<int32, UMaterialInterface*>> SectionToMaterialPerLOD = GetSectionToMaterialPerLOD(Mesh);

	for (int32 LodIdx = 0; LodIdx < NumLods; LodIdx++)
	{
		if (!Mesh->IsReductionActive(LodIdx) || LodIdx == 0)
		{
			OverallProgress.EnterProgressFrame(1, FText::Format(LOCTEXT("ProcessingLOD", "Processing LOD {0}"), FText::FromString(FString::FromInt(LodIdx))));

			FMeshDescription Description;
			if (!Mesh->CloneMeshDescription(LodIdx, Description))
			{
				const FText Message = FText::Format(LOCTEXT("MeshDescription_NoSourceModel", "LOD {0} has no source model, operation failed. Reimporting should fix it."), FText::FromString(FString::FromInt(LodIdx)));
				FMessageDialog::Open(EAppMsgCategory::Error, EAppMsgType::Ok, Message);
				return;
			}

			if (Description.IsEmpty())
			{
				const FText Message = FText::Format(LOCTEXT("MeshDescription_NoSourceModel", "LOD {0} has an empty mesh description, operation failed. Reimporting should fix it."), FText::FromString(FString::FromInt(LodIdx)));
				FMessageDialog::Open(EAppMsgCategory::Error, EAppMsgType::Ok, Message);
				return;
			}

			FElementIDRemappings RemapInformation;
			Description.Compact(RemapInformation);

			const TMap<int32, UMaterialInterface*>& SectionToMaterial = SectionToMaterialPerLOD.FindChecked(LodIdx);
			TMap<UMaterialInterface*, TArray<int32>> MaterialToSections;
			for (const TPair<int32, UMaterialInterface*>& SectionAndMat : SectionToMaterial)
			{
				MaterialToSections.FindOrAdd(SectionAndMat.Value).AddUnique(SectionAndMat.Key);
			}

			for (const TPair<UMaterialInterface*, TArray<int32>> MatAndSections : MaterialToSections)
			{
				const TArray<int32>& SectionsForMat = MatAndSections.Value;
				if (SectionsForMat.Num() > 1)
				{
					for (int32 I = 1; I < SectionsForMat.Num(); I++)
					{
						Description.TransferPolygonGroup(SectionsForMat[I], SectionsForMat[0]);
					}
				}
			}
			Description.Compact(RemapInformation);

			FMeshDescription* MeshDescription = Mesh->CreateMeshDescription(LodIdx, MoveTemp(Description));
			UStaticMesh::FCommitMeshDescriptionParams CommitParams;
			CommitParams.bUseHashAsGuid = false;
			Mesh->CommitMeshDescription(LodIdx, CommitParams);
		}
	}

	OverallProgress.EnterProgressFrame(1, LOCTEXT("BuildingMesh", "Building Mesh and removing old materials..."));

	Mesh->Build();
	FStaticMeshCompilingManager& Manager = FStaticMeshCompilingManager::Get();
	if (Manager.IsAsyncCompilationAllowed(Mesh))
	{
		Manager.FinishCompilation({Mesh});
	}

	RemoveUnusedMaterials(Mesh);

	Mesh->PostEditChange();
	Mesh->MarkPackageDirty();
}

TMap<EMagicMergeTextureType, UTexture2D*> FMagicMeshSectionMergerLibrary::BakeUDIMSection_Impl
(
	UMaterialInterface* MaterialToBake
	, int32 SectionIndex
	, const int32 NumUDIMTiles
	, const FMeshMergingSettings& MergingSettings
	, const FString& MeshPathName
	, const FString& MeshName
	, const FMeshDescription& MeshDesc
	, const FIntPoint OutputSize
	, const TMap<EMagicMergeTextureType, bool>& OutputProperties
	, bool bSaveIntermediateTextures
)
{
	FScopedSlowTask OverallProgress = FScopedSlowTask(NumUDIMTiles + 2, LOCTEXT("BakingUDIMTiles", "Baking UDIM Tiles..."));

	TMap<EMagicMergeTextureType, UTexture2D*> Ret;
	const FAssetToolsModule& AssetToolsModule = FModuleManager::LoadModuleChecked<FAssetToolsModule>("AssetTools");
	TArray<FBakeOutput> BakeOutputs;
	IMaterialBakingModule& MaterialBakingModule = FModuleManager::Get().LoadModuleChecked<IMaterialBakingModule>("MaterialBaking");

	TArray<FMeshData> GlobalMeshSettings;
	TArray<FMaterialData> GlobalMaterialSettings;

	FMaterialProxySettings MaterialProxySettings = MergingSettings.MaterialSettings;
	UMaterialOptions* MaterialOptions = FMagicMeshSectionMergerLibrary::PopulateMaterialOptions(MaterialProxySettings);
	TMap<EMaterialProperty, FIntPoint> PropertySizes;
	for (const FPropertyEntry& Entry : MaterialOptions->Properties)
	{
		if (!Entry.bUseConstantValue && Entry.Property != MP_MAX)
		{
			PropertySizes.Add(Entry.Property, Entry.bUseCustomSize ? Entry.CustomSize : MaterialOptions->TextureSize);
		}
	}

	OverallProgress.MakeDialog();

	const FBox2D ZeroBox = {{0.0, 0.0}, {1.0, 1.0}};
	// baking each slot one at a time
	for (int32 SlotIndex = 0; SlotIndex < NumUDIMTiles; SlotIndex++)
	{
		OverallProgress.EnterProgressFrame(1.f, FText::Format(LOCTEXT("BakingUDIMTile", "Baking UDIM Tile {0}..."), FText::FromString(FString::FromInt(SlotIndex + 1))));
		// move on to the next udim by sliding the x values of the texture box
		FBox2D TextureCoordinateBox = ZeroBox;
		TextureCoordinateBox.Max.X += SlotIndex;
		TextureCoordinateBox.Min.X += SlotIndex;

		FMeshData NewMeshData;
		NewMeshData.Mesh = nullptr;
		NewMeshData.MeshDescription = &MeshDesc;
		NewMeshData.bMirrored = false;
		NewMeshData.MaterialIndices = {SectionIndex};
		NewMeshData.TextureCoordinateBox = TextureCoordinateBox;

		FMaterialData MaterialData;
		MaterialData.Material = MaterialToBake;
		MaterialData.PropertySizes = PropertySizes;
		MaterialData.bPerformShrinking = false;
		MaterialData.bPerformBorderSmear = true;

		FBakeOutput& BakeOutput = BakeOutputs.Emplace_GetRef();
		MaterialBakingModule.BakeMaterials({&MaterialData}, {&NewMeshData}, BakeOutput);
	}


	TArray<UTexture2D*> AllCreatedTextures;

	int32 NumOutputPropertiesToProcess = 0;
	for (const TPair<EMagicMergeTextureType, bool>& PropType : OutputProperties)
	{
		if (PropType.Value) { NumOutputPropertiesToProcess++; }
	}
	OverallProgress.TotalAmountOfWork += NumOutputPropertiesToProcess;

	for (const TPair<EMagicMergeTextureType, bool>& PropType : OutputProperties)
	{
		if (PropType.Value)
		{
			EMaterialProperty MaterialProperty = static_cast<EMaterialProperty>(PropType.Key);
			int32 OutPutIndex = 0;
			TArray<UTexture2D*> TexturesForUDIM;

			TArray<FIntPoint> UDIMBlockCoords;
			OverallProgress.EnterProgressFrame(1.f, FText::Format(LOCTEXT("ProcessingProperty", "Processing Output Property: {0}..."), FText::FromString(MaterialPropToString(MaterialProperty))));
			for (FBakeOutput& Output : BakeOutputs)
			{
				TArray<FColor>& ColorData = Output.PropertyData.FindChecked(MaterialProperty);
				if (ColorData.Num() != (OutputSize.X * OutputSize.Y))
				{
					FIntPoint SrcSize = FIntPoint(FMath::CeilToInt(static_cast<float>(ColorData.Num()) / 2.f), FMath::CeilToInt(static_cast<float>(ColorData.Num()) / 2.f));
					ConditionalImageResize(SrcSize, OutputSize, ColorData, false);
				}

				FCreateTexture2DParameters CreateParams;
				CreateParams.TextureGroup = TEXTUREGROUP_World;
				CreateParams.CompressionSettings = GetCompressionSetting(MaterialProperty);
				CreateParams.bSRGB = MaterialProperty == MP_BaseColor;
				CreateParams.bVirtualTexture = false;
				CreateParams.MipGenSettings = TMGS_NoMipmaps;
				UPackage* Package = GetTransientPackage();
				const FString PackagePath = FPaths::GetPath(MeshPathName) + "/TX_" + MeshName + "_" + MaterialPropToString(MaterialProperty) + "_" + FString::FromInt(OutPutIndex);
				FString OutAssetName;
				FString OutPackageName;
				AssetToolsModule.Get().CreateUniqueAssetName(PackagePath, TEXT(""), OutPackageName, OutAssetName);

				if (bSaveIntermediateTextures)
				{
					Package = CreatePackage(*OutPackageName);
				}

				UTexture2D* Texture = FMaterialUtilities::CreateTexture(Package, OutPackageName, OutputSize, ColorData, CreateParams, bSaveIntermediateTextures ? RF_Public | RF_Standalone : RF_Transient);

				if (bSaveIntermediateTextures)
				{
					Texture->MarkPackageDirty();
				}
				TexturesForUDIM.Add(Texture);
				FIntPoint BlockCoord;
				int32 UdimIndex = 1000 + (OutPutIndex + 1);
				UE::TextureUtilitiesCommon::ExtractUDIMCoordinates(UdimIndex, BlockCoord.X, BlockCoord.Y);
				UDIMBlockCoords.Add(BlockCoord);
				OutPutIndex++;
			}

			FString OutputPath = FPaths::GetPath(MeshPathName) + "/TX_" + MeshName + "_" + MaterialPropToString(MaterialProperty);
			FString OutAssetName;
			FString OutPackageName;
			AssetToolsModule.Get().CreateUniqueAssetName(OutputPath, "", OutPackageName, OutAssetName);
			UTexture2D* NewTex = MakeUDIMVirtualTextureFromTexture2Ds
			(
				OutPackageName
				, TexturesForUDIM
				, UDIMBlockCoords
				, false
				, false
			);
			AllCreatedTextures.Add(NewTex);
			if (bSaveIntermediateTextures)
			{
				AllCreatedTextures.Append(TexturesForUDIM);
			}
			Ret.Add(PropType.Key, NewTex);
		}
	}

	const FContentBrowserModule& ContentBrowserModule = FModuleManager::LoadModuleChecked<FContentBrowserModule>("ContentBrowser");
	ContentBrowserModule.Get().SyncBrowserToAssets(TArray<UObject*>(AllCreatedTextures));
	return Ret;
}

EMaterialShadingModel FMagicMeshSectionMergerLibrary::TryDetermineBestShadingModel(const FSectionToMergeInfo& Info)
{
	TArray<EMaterialShadingModel> ShadingModelsForAllMats;
	for (const UMaterialInterface* M : Info.MaterialsBeingMerged)
	{
		TArray<EMaterialShadingModel> ShadingModelsForMat;
		FMaterialShadingModelField ShadingModel = M->GetShadingModels();

		for (int32 ShadingModelNum = 0; ShadingModelNum < static_cast<int32>(EMaterialShadingModel::MSM_NUM); ShadingModelNum++)
		{
			EMaterialShadingModel CheckModel = static_cast<EMaterialShadingModel>(ShadingModelNum);
			if (ShadingModel.HasShadingModel(CheckModel))
			{
				ShadingModelsForMat.AddUnique(CheckModel);
				ShadingModelsForAllMats.AddUnique(CheckModel);
			}
		}
	}

	EMaterialShadingModel TargetShadingModel = MSM_DefaultLit;
	if (ShadingModelsForAllMats.Num() == 1)
	{
		TargetShadingModel = ShadingModelsForAllMats[0];
	}
	return TargetShadingModel;
}

EBlendMode FMagicMeshSectionMergerLibrary::TryDetermineBestBlendMode(const FSectionToMergeInfo& Info)
{
	TArray<EBlendMode> BlendModeForAllMats;
	for (const UMaterialInterface* M : Info.MaterialsBeingMerged)
	{
		BlendModeForAllMats.AddUnique(M->GetBlendMode());
	}

	EBlendMode TargetBlendMode = BLEND_Opaque;
	if (BlendModeForAllMats.Num() == 1)
	{
		TargetBlendMode = BlendModeForAllMats[0];
	}
	return TargetBlendMode;
}

UMaterialInstanceConstant* FMagicMeshSectionMergerLibrary::CreateProxyMaterial
(
	const FString& MergedAssetPackageName
	, const FMeshMergingSettings& InSettings
	, const FFlattenMaterial& OutMaterial
	, TArray<UObject*>& OutAssetsToSync
	, FMaterialUpdateContext* InMaterialUpdateContext
	, const FString& MeshPathName
	, const int32 LodIdx
)
{
	const FAssetToolsModule& AssetToolsModule = FModuleManager::LoadModuleChecked<FAssetToolsModule>("AssetTools");
	// Create merged material asset
	FString MaterialAssetName;
	FString MaterialPackageName;
	{
		MaterialAssetName = FPackageName::GetShortName(MergedAssetPackageName);
		MaterialPackageName = FPackageName::GetLongPackagePath(MergedAssetPackageName) + TEXT("/");
	}


	UPackage* MaterialPackage = CreatePackage(*(MaterialPackageName + MaterialAssetName));
	check(MaterialPackage);
	MaterialPackage->FullyLoad();
	MaterialPackage->Modify();

	UMaterialInterface* BaseFlattenMaterial = GetDefault<UMagicMergeSettings>()->GetFlattenMaterial();

	UMaterialInstanceConstant* MergedMaterial = FMaterialUtilities::CreateFlattenMaterialInstance(MaterialPackage, InSettings.MaterialSettings, BaseFlattenMaterial, OutMaterial, MaterialPackageName, MaterialAssetName, OutAssetsToSync, InMaterialUpdateContext);
	// Set material static lighting usage flag if project has static lighting enabled
	static const auto AllowStaticLightingVar = IConsoleManager::Get().FindTConsoleVariableDataInt(TEXT("r.AllowStaticLighting"));
	const bool bAllowStaticLighting = (!AllowStaticLightingVar || AllowStaticLightingVar->GetValueOnGameThread() != 0);
	if (bAllowStaticLighting)
	{
		MergedMaterial->CheckMaterialUsage(MATUSAGE_StaticLighting);
	}

	for (UObject* Assset : OutAssetsToSync)
	{
		if (Assset->IsA(UTexture2D::StaticClass()))
		{
			// rename each texture package so they have their own package as outer instead of being invisible with the baked material as a parent
			// otherwise they wont be visible in the content browser
			const FString PackagePath = FPaths::GetPath(MeshPathName) + "/" + Assset->GetName();
			FString OutAssetName;
			FString OutPackageName;
			AssetToolsModule.Get().CreateUniqueAssetName(PackagePath, "", OutPackageName, OutAssetName);
			UPackage* Package = CreatePackage(*OutPackageName);
			Assset->Rename(*OutAssetName, Package, REN_DontCreateRedirectors);
		}
	}

	// rename the material so it shows up the content browser
	{
		const FString PackagePath = FPaths::GetPath(MeshPathName) + "/" + MergedMaterial->GetName();
		FString OutAssetName;
		FString OutPackageName;
		AssetToolsModule.Get().CreateUniqueAssetName(PackagePath, TEXT("_MAT"), OutPackageName, OutAssetName);
		UPackage* Package = CreatePackage(*OutPackageName);
		MergedMaterial->Rename(*OutAssetName, Package, REN_DontCreateRedirectors);
	}

	OutAssetsToSync.AddUnique(MergedMaterial);
	return MergedMaterial;
}

#undef LOCTEXT_NAMESPACE
#endif
