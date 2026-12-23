// Copyright 2025 Jacob Kostenick, All rights reserved.

#include "MagicMergeBPLibrary.h"

#include "MagicMergeMorphData.h"
#include "Engine/SkeletalMesh.h"
#include "Engine/MeshMerging.h"
#include "Misc/PackageName.h"
#include "UObject/UObjectBaseUtility.h"
#include "UObject/Package.h"
#include "Materials/Material.h"
#include "Animation/Skeleton.h"
#include "Modules/ModuleManager.h"
#include "Engine/StaticMesh.h"
#include "Async/ParallelFor.h"
#include "Async/Future.h"
#include "Async/Async.h"
#include "MagicSectionMergeLibrary.h"
#include "MagicSectionMergeOptions.h"
#include "MagicSkeletalMerger.h"
#include "SkeletalMergingLibrary.h"
#include "SkeletalMeshCompiler.h"
#include "Engine/SkeletalMeshSocket.h"

#include "PhysicsEngine/PhysicsAsset.h"
#include "PhysicsEngine/PhysicsConstraintTemplate.h"
#include "Rendering/SkeletalMeshLODModel.h"
#if ENGINE_MINOR_VERSION > 4
#include "PhysicsEngine/SkeletalBodySetup.h"
#endif
#include "Rendering/SkeletalMeshLODRenderData.h"
#include "Rendering/SkeletalMeshModel.h"
#include "Rendering/SkeletalMeshRenderData.h"

#if WITH_EDITOR && WITH_EDITORONLY_DATA
#include "AssetRegistry/AssetRegistryModule.h"
#include "MeshUtilities.h"
#include "IMeshMergeUtilities.h"
#include "MeshUtilities.h"
#include "MeshMergeHelpers.h"
#include "StaticToSkeletalMeshConverter.h"
#if ENGINE_MINOR_VERSION > 4
#include "MeshMerge/MeshMergingSettings.h"
#endif
#endif

#if WITH_MORPH_TOOLS_SOURCE
#include "MorphToolsRuntimeData.h"
#endif

#define LOCTEXT_NAMESPACE "MagicMergeBPLibrary"

DEFINE_LOG_CATEGORY(LogMagicMergeBPLibrary);

class IMeshUtilities;


UObject* UMagicMergeBPLibrary::MergeSections_BakedMaterials(const UMagicMergeMeshSectionMergeOptions_BakedMaterials* Options)
{
#if WITH_EDITOR && WITH_EDITORONLY_DATA
	FMeshMergingSettings MergingSettings;
	MergingSettings.bMergeMaterials = true;
	MergingSettings.bMergeEquivalentMaterials = false;
	MergingSettings.bUseVertexDataForBakingMaterial = true;
	MergingSettings.bReuseMeshLightmapUVs = false;
	MergingSettings.LODSelectionType = EMeshLODSelectionType::SpecificLOD;
	MergingSettings.SpecificLOD = 0;
	MergingSettings.MaterialSettings.TextureSizingType = TextureSizingType_UseSingleTextureSize;
	MergingSettings.MaterialSettings.TextureSize = MagicMergeResolutionMap.FindChecked(Options->TextureResolution);

	MergingSettings.MaterialSettings.bNormalMap = Options->TexturesToGenerate.FindChecked(EMagicMergeTextureType::Normal);
	MergingSettings.MaterialSettings.bMetallicMap = Options->TexturesToGenerate.FindChecked(EMagicMergeTextureType::Metallic);
	MergingSettings.MaterialSettings.bRoughnessMap = Options->TexturesToGenerate.FindChecked(EMagicMergeTextureType::Roughness);
	MergingSettings.MaterialSettings.bAnisotropyMap = Options->TexturesToGenerate.FindChecked(EMagicMergeTextureType::Anisotropy);
	MergingSettings.MaterialSettings.bSpecularMap = Options->TexturesToGenerate.FindChecked(EMagicMergeTextureType::Specular);
	MergingSettings.MaterialSettings.bEmissiveMap = Options->TexturesToGenerate.FindChecked(EMagicMergeTextureType::EmissiveColor);
	MergingSettings.MaterialSettings.bOpacityMap = Options->TexturesToGenerate.FindChecked(EMagicMergeTextureType::Opacity);
	MergingSettings.MaterialSettings.bOpacityMaskMap = Options->TexturesToGenerate.FindChecked(EMagicMergeTextureType::OpacityMask);
	MergingSettings.MaterialSettings.bAmbientOcclusionMap = Options->TexturesToGenerate.FindChecked(EMagicMergeTextureType::AmbientOcclusion);

	if (Options->StaticMesh)
	{
		UStaticMesh* MeshToUse = Options->bDuplicateMesh ? UMagicMergeBPLibrary::DuplicateAsset<UStaticMesh>(Options->StaticMesh.Get(), "_SectionMerge") : Options->StaticMesh.Get();
		FMagicMeshSectionMergerLibrary::MergeSections_BakedMaterials<UStaticMesh>
		(
			MeshToUse
			, MergingSettings
			, Options->LodMergeConfigs
			, Options->bMaintainOriginalUVLayouts
			, Options->TexturesToGenerate
			, Options->bRemoveAllUnusedMaterials
			, Options->TextureResolution
			, Options->bReplaceConstantTextures
		);
		return MeshToUse;
	}
	else if (Options->SkeletalMesh)
	{
		USkeletalMesh* MeshToUse = Options->bDuplicateMesh ? UMagicMergeBPLibrary::DuplicateAsset<USkeletalMesh>(Options->SkeletalMesh.Get(), "_SectionMerge") : Options->SkeletalMesh.Get();
		FMagicMeshSectionMergerLibrary::MergeSections_BakedMaterials<USkeletalMesh>
		(
			MeshToUse
			, MergingSettings
			, Options->LodMergeConfigs
			, Options->bMaintainOriginalUVLayouts
			, Options->TexturesToGenerate
			, Options->bRemoveAllUnusedMaterials
			, Options->TextureResolution
			, Options->bReplaceConstantTextures
		);
		return MeshToUse;
	}
#endif
	return nullptr;
}

UStreamableRenderAsset* UMagicMergeBPLibrary::MergeIdenticalSections(UStreamableRenderAsset* MeshToMerge, const bool bMakeCopy)
{
	UStreamableRenderAsset* Ret = nullptr;
#if WITH_EDITORONLY_DATA && WITH_EDITOR
	if (UStaticMesh* StaticMesh = Cast<UStaticMesh>(MeshToMerge))
	{
		UStaticMesh* Mesh = bMakeCopy ? UMagicMergeBPLibrary::DuplicateAsset<UStaticMesh>(StaticMesh) : StaticMesh;
		FMagicMeshSectionMergerLibrary::MergeIdenticalMaterialSlots(Mesh);
		Ret = Mesh;
	}
	else if (USkeletalMesh* SkeletalMesh = Cast<USkeletalMesh>(MeshToMerge))
	{
		USkeletalMesh* Mesh = bMakeCopy ? UMagicMergeBPLibrary::DuplicateAsset<USkeletalMesh>(SkeletalMesh) : SkeletalMesh;
		FMagicMeshSectionMergerLibrary::MergeIdenticalMaterialSlots(Mesh);
		Ret = Mesh;
	}
#endif
	return Ret;
}


TMap<EMagicMergeTextureType, UTexture2D*> UMagicMergeBPLibrary::BakeUDIMSection(UMagicMergeUDIMBakeOptions* Options)
{
	TMap<EMagicMergeTextureType, UTexture2D*> Ret;

#if WITH_EDITOR && WITH_EDITORONLY_DATA

	if (!Options)
	{
		return Ret;
	}

	Options->AddToRoot();

	FScopedSlowTask OverallProgress = FScopedSlowTask(2, LOCTEXT("GatheringData", "Gathering Data for UDIM Tile baking..."));
	OverallProgress.MakeDialog();

	const USkeletalMesh* SkMesh = Options->SkeletalMesh.IsValid() ? Options->SkeletalMesh.Get() : nullptr;
	const UStaticMesh* StaticMesh = Options->StaticMesh.IsValid() ? Options->StaticMesh.Get() : nullptr;
	Options->OutputSize = MagicMergeResolutionMap.FindChecked(Options->TextureResolution);
	Options->MaterialToBake = Options->MaterialOverride;
	FMeshDescription MeshDesc;
	if (SkMesh)
	{
		Options->MeshPathName = SkMesh->GetPathName();
		Options->MeshName = SkMesh->GetName();
#if ENGINE_MINOR_VERSION < 4
		SkMesh->GetMeshDescription(0, MeshDesc);
#else
		SkMesh->CloneMeshDescription(0, MeshDesc);
#endif

		Options->TargetSectionIndex = FMagicMeshSectionMergerLibrary::GetSectionNames(SkMesh, 0, true).IndexOfByKey(Options->TargetSection);
		if (!Options->MaterialToBake)
		{
			const TMap<int32, UMaterialInterface*> MaterialsForLod = FMagicMeshSectionMergerLibrary::GetAllMaterialsUsedbyLOD(SkMesh, 0);
			if (UMaterialInterface* const* Found = MaterialsForLod.Find(Options->TargetSectionIndex))
			{
				Options->MaterialToBake = *Found;
			}
		}
	}
	else if (StaticMesh)
	{
		Options->MeshPathName = StaticMesh->GetPathName();
		Options->MeshName = StaticMesh->GetName();
		Options->TargetSectionIndex = FMagicMeshSectionMergerLibrary::GetSectionNames(StaticMesh, 0, true).IndexOfByKey(Options->TargetSection);
		StaticMesh->CloneMeshDescription(0, MeshDesc);
		if (!Options->MaterialToBake)
		{
			const TMap<int32, UMaterialInterface*> MaterialsForLod = FMagicMeshSectionMergerLibrary::GetAllMaterialsUsedbyLOD(StaticMesh, 0);
			if (UMaterialInterface* const* Found = MaterialsForLod.Find(Options->TargetSectionIndex))
			{
				Options->MaterialToBake = *Found;
			}
		}
		if (MeshDesc.IsEmpty() || !MeshDesc.VertexInstances().Num())
		{
			FMeshMergeHelpers::RetrieveMesh(StaticMesh, 0, MeshDesc);
		}
	}

	if (MeshDesc.IsEmpty() || !MeshDesc.VertexInstances().Num() || Options->TargetSectionIndex == INDEX_NONE || !Options->MaterialToBake)
	{
		Options->RemoveFromRoot();
		return Ret;
	}

	Options->MeshDesc = MeshDesc;
	FMeshMergingSettings MergingSettings;
	MergingSettings.bMergeMaterials = true;
	MergingSettings.bMergeEquivalentMaterials = false;
	MergingSettings.bUseVertexDataForBakingMaterial = true;
	MergingSettings.bReuseMeshLightmapUVs = false;
	MergingSettings.LODSelectionType = EMeshLODSelectionType::SpecificLOD;
	MergingSettings.SpecificLOD = 0;
	MergingSettings.MaterialSettings.TextureSizingType = TextureSizingType_UseSingleTextureSize;
	MergingSettings.MaterialSettings.TextureSize = Options->OutputSize;
	MergingSettings.MaterialSettings.bNormalMap = Options->TexturesToGenerate.FindChecked(EMagicMergeTextureType::Normal);
	MergingSettings.MaterialSettings.bMetallicMap = Options->TexturesToGenerate.FindChecked(EMagicMergeTextureType::Metallic);
	MergingSettings.MaterialSettings.bRoughnessMap = Options->TexturesToGenerate.FindChecked(EMagicMergeTextureType::Roughness);
	MergingSettings.MaterialSettings.bAnisotropyMap = Options->TexturesToGenerate.FindChecked(EMagicMergeTextureType::Anisotropy);
	MergingSettings.MaterialSettings.bSpecularMap = Options->TexturesToGenerate.FindChecked(EMagicMergeTextureType::Specular);
	MergingSettings.MaterialSettings.bEmissiveMap = Options->TexturesToGenerate.FindChecked(EMagicMergeTextureType::EmissiveColor);
	MergingSettings.MaterialSettings.bOpacityMap = Options->TexturesToGenerate.FindChecked(EMagicMergeTextureType::Opacity);
	MergingSettings.MaterialSettings.bOpacityMaskMap = Options->TexturesToGenerate.FindChecked(EMagicMergeTextureType::OpacityMask);
	MergingSettings.MaterialSettings.bAmbientOcclusionMap = Options->TexturesToGenerate.FindChecked(EMagicMergeTextureType::AmbientOcclusion);

	OverallProgress.EnterProgressFrame(1, FText::Format(LOCTEXT("BakingUDIM", "Baking {0} UDIM tiles for mesh section: {1}.."), FText::FromString(FString::FromInt(Options->NumUDIMTiles)), FText::FromString(Options->TargetSection)));

	Ret = FMagicMeshSectionMergerLibrary::BakeUDIMSection_Impl
	(
		Options->MaterialToBake
		, Options->TargetSectionIndex
		, Options->NumUDIMTiles
		, MergingSettings
		, Options->MeshPathName
		, Options->MeshName
		, Options->MeshDesc
		, Options->OutputSize
		, Options->TexturesToGenerate
		, Options->bSaveIntermediateTextures
	);

	Options->RemoveFromRoot();
#endif
	return Ret;
}

USkeletalMesh* UMagicMergeBPLibrary::MergeSkeletalMeshes_Runtime(const FMagicMeshMergeParams& Params)
{
	if (!IsInGameThread())
	{
		PrintOnScreenMessage("Skeletal Meshes can only be merged on the game thread! Aborting merge.", ELogVerbosity::Error);
		return nullptr;
	}

	const TArray<FMagicMergeSkeletalMeshToMerge> MeshesToMerge = Params.MeshesToMerge.FilterByPredicate([](const FMagicMergeSkeletalMeshToMerge& M) { return M.Mesh != nullptr; });

	// we need at least 1 skeletal mesh
	if (!MeshesToMerge.Num())
	{
		PrintOnScreenMessage("At least one skeletal mesh is required! Aborting", ELogVerbosity::Error);
		return nullptr;
	}

	const TArray<FMagicStaticMeshToMerge> Statics = Params.StaticMeshes.FilterByPredicate([](const FMagicStaticMeshToMerge& M) { return M.Mesh != nullptr && M.BoneName != NAME_None; });

	if ((MeshesToMerge.Num() + Statics.Num()) < 2)
	{
		PrintOnScreenMessage("Only " + FString::FromInt(MeshesToMerge.Num()) + " meshes to merge passed! Aborting", ELogVerbosity::Error);
		return nullptr;
	}

	FMagicMeshMergeParams ParamsCopy = Params;
	USkeletalMesh* Mesh = MergeMeshes_Impl(ParamsCopy, nullptr, false);

	return Mesh;
}

/*void UMagicMergeBPLibrary::UpdatePerPolyCollision(USkeletalMeshComponent* SkeletalMeshComponent)
{
	// logic is from USkeletalMeshComponent::UpdateKinematicBonesToAnim - keep it up to date with that
	SkeletalMeshComponent->GetSkeletalMeshAsset()->SetEnablePerPolyCollision(true);
	SkeletalMeshComponent->RecreatePhysicsState();
	if (SkeletalMeshComponent && SkeletalMeshComponent->BodyInstance.IsValidBodyInstance())
	{
		const FSkinWeightVertexBuffer* SkinWeightBuffer = SkeletalMeshComponent->GetSkinWeightBuffer(0);
		if (SkinWeightBuffer && SkeletalMeshComponent->GetSkeletalMeshRenderData() && SkeletalMeshComponent->GetSkeletalMeshRenderData()->LODRenderData.IsValidIndex(0))
		{
			const FSkeletalMeshLODRenderData& LODData = SkeletalMeshComponent->GetSkeletalMeshRenderData()->LODRenderData[0];
			TArray<FMatrix44f> RefToLocals;
			TArray<FVector3f> NewPositions;
			{
				SkeletalMeshComponent->CacheRefToLocalMatrices(RefToLocals);
				USkeletalMeshComponent::ComputeSkinnedPositions(SkeletalMeshComponent, NewPositions, RefToLocals, LODData, *SkinWeightBuffer);
				SkeletalMeshComponent->GetBodyInstance()->UpdateTriMeshVertices(UE::LWC::ConvertArrayType<FVector>(NewPositions));
			}
		}
		
	}
}*/


#if WITH_EDITOR && WITH_EDITORONLY_DATA
// similar to static bool ConvertSingleMeshToSkeletalMesh in SkeletalMeshModelingToolsMeshConverter.cpp
USkeletalMesh* ConvertSingleMeshToSkeletalMesh(const UStaticMesh* InStaticMesh, USkeleton* ExistingSkeleton, const FName BoneName, const FTransform& GlobalTransform)
{
	// see USkeletalMeshFromStaticMeshFactory::FactoryCreateNew
	USkeletalMesh* SkeletalMesh = NewObject<USkeletalMesh>(GetTransientPackage(), MakeUniqueObjectName(GetTransientPackage(), USkeletalMesh::StaticClass()), RF_Transient);
	FStaticToSkeletalMeshConverter::InitializeSkeletalMeshFromStaticMesh(SkeletalMesh, InStaticMesh, ExistingSkeleton->GetReferenceSkeleton(), BoneName);
	SkeletalMesh->SetSkeleton(ExistingSkeleton);

	if (!GlobalTransform.GetLocation().IsNearlyZero() || !GlobalTransform.GetRotation().Rotator().IsNearlyZero() || !GlobalTransform.GetScale3D().Equals(FVector::One()))
	{
		FTransform TransformToUse = GlobalTransform;
		FVector ScaledLoc = TransformToUse.GetLocation();
		ScaledLoc.X *= GlobalTransform.GetScale3D().X;
		ScaledLoc.Y *= GlobalTransform.GetScale3D().Y;
		ScaledLoc.Z *= GlobalTransform.GetScale3D().Z;
		TransformToUse.SetLocation(ScaledLoc);

		FScopedSkeletalMeshPostEditChange ScopedPostEditChange(SkeletalMesh);
		SkeletalMesh->PreEditChange(nullptr);
		// offset the new mesh globally
		for (int32 LodIdx = 0; LodIdx < SkeletalMesh->GetLODNum(); LodIdx++)
		{
			FSkeletalMeshImportData LodImportData = FMagicMeshSectionMergerLibrary::LoadImportData(SkeletalMesh, LodIdx);
			for (FVector3f& P : LodImportData.Points)
			{
				P = FVector3f(TransformToUse.TransformPosition(FVector(P)));
			}
			FMagicMeshSectionMergerLibrary::SaveImportData(SkeletalMesh, LodIdx, LodImportData);
		}
	}

	return SkeletalMesh;
}
#endif

USkeletalMesh* UMagicMergeBPLibrary::MergeMeshes_Impl
(
	FMagicMeshMergeParams& Params
	, USkeletalMesh* BaseMesh /*= nullptr*/
	, bool bFromEditorVersion
)
{
	for (const FMagicMergeSkeletalMeshToMerge& M : Params.MeshesToMerge)
	{
		if (!M.Mesh)
		{
			PrintOnScreenMessage("nullptr mesh passed. Aborting", ELogVerbosity::Error, bFromEditorVersion);
			return nullptr;
		}

		int32 MaterialIndex = 0;
		for (const FSkeletalMaterial& Mat : M.Mesh->GetMaterials())
		{
			if (Mat.MaterialInterface == nullptr)
			{
				PrintOnScreenMessage("null material found on mesh '" + M.Mesh->GetName() + "' at index " + FString::FromInt(MaterialIndex) + ". Aborting merge.", ELogVerbosity::Error, bFromEditorVersion);
				return nullptr;
			}
			MaterialIndex++;;
		}

		if (M.MagicMergeMorphData)
		{
			if (M.MagicMergeMorphData->SourceMesh.LoadSynchronous() != M.Mesh)
			{
				PrintOnScreenMessage("the morph data for mesh '" + M.Mesh->GetName() + "' does not match the source mesh in the morph data asset! Continuing, but this may cause crashes unless you REALLY know what you are doing.", ELogVerbosity::Warning);
			}
		}
	}

	BaseMesh = BaseMesh ? BaseMesh : NewObject<USkeletalMesh>();

	const EMeshBufferAccess BufferAccess = Params.bNeedsCpuAccess ? EMeshBufferAccess::ForceCPUAndGPU : EMeshBufferAccess::Default;
	TArray<USkeleton*> UniqueSkeletons;

	if (Params.Skeleton)
	{
		BaseMesh->SetSkeleton(Params.Skeleton);
		UniqueSkeletons.Add(Params.Skeleton);
	}
	else
	{
		for (const FMagicMergeSkeletalMeshToMerge& M : Params.MeshesToMerge)
		{
			UniqueSkeletons.AddUnique(M.Mesh->GetSkeleton());
		}

		if (UniqueSkeletons.Num() == 1)
		{
			BaseMesh->SetSkeleton(UniqueSkeletons[0]);
		}
	}

#if WITH_EDITOR && WITH_EDITORONLY_DATA
	// convert static meshes to skeletal and just run them through the merger like normal if we have them
	if (Params.StaticMeshes.Num())
	{
		for (const FMagicStaticMeshToMerge& StaticMesh : Params.StaticMeshes)
		{
			if (!StaticMesh.Mesh) continue;

			// existing skeleton with the target bone name must already exist. its a requirement of this feature, just loop through all unique skeletons until we find one with the correct bone name
			USkeleton* TargetSkeleton = nullptr;
			int32 TargetBoneIndex = INDEX_NONE;

			// find a skeleton in unique skeletons that has the bone name
			for (USkeleton* Skel : UniqueSkeletons)
			{
				TargetBoneIndex = Skel->GetReferenceSkeleton().FindRawBoneIndex(StaticMesh.BoneName);
				if (TargetBoneIndex != INDEX_NONE)
				{
					TargetSkeleton = Skel;
					break;
				}
			}

			if (TargetBoneIndex == INDEX_NONE)
			{
				PrintOnScreenMessage("StaticMesh " + StaticMesh.Mesh->GetName() + " cannot be merged. Invalid bone name passed: " + StaticMesh.BoneName.ToString(), ELogVerbosity::Error);
				continue;
			}

			USkeletalMesh* SkelMeshFromStatic = ConvertSingleMeshToSkeletalMesh(StaticMesh.Mesh, TargetSkeleton, StaticMesh.BoneName, StaticMesh.GlobalOffset);
			FMagicMergeSkeletalMeshToMerge StaticMeshToMerge = FMagicMergeSkeletalMeshToMerge(SkelMeshFromStatic, nullptr, nullptr);
			Params.MeshesToMerge.Add(StaticMeshToMerge);
		}
	}
#endif

	if (Params.PhysicsAsset)
	{
		BaseMesh->SetPhysicsAsset(Params.PhysicsAsset);
	}
	else
	{
		UPhysicsAsset* BasePhat = nullptr;
		TArray<UPhysicsAsset*> OtherPhats;
		for (const FMagicMergeSkeletalMeshToMerge& M : Params.MeshesToMerge)
		{
			if (M.Mesh->GetPhysicsAsset() || M.PhysicsAssetOverride)
			{
				if (!BasePhat)
				{
#if WITH_EDITOR && WITH_EDITORONLY_DATA
					// if we are in the editor create a real asset
					if (bFromEditorVersion)
					{
						BasePhat = DuplicateAsset(!!M.PhysicsAssetOverride ? M.PhysicsAssetOverride.Get() : M.Mesh->GetPhysicsAsset());
					}
					else
					{
						// create a transient physics asset
						BasePhat = FMagicSkeletalMerger::DuplicatePhysicsAsset(!!M.PhysicsAssetOverride ? M.PhysicsAssetOverride.Get() : M.Mesh->GetPhysicsAsset(), BaseMesh);
					}
#else
					// create a transient physics asset
					BasePhat = FMagicSkeletalMerger::DuplicatePhysicsAsset(!!M.PhysicsAssetOverride ? M.PhysicsAssetOverride.Get() : M.Mesh->GetPhysicsAsset(), BaseMesh);
#endif
				}
				else
				{
					OtherPhats.AddUnique(!!M.PhysicsAssetOverride ? M.PhysicsAssetOverride.Get() : M.Mesh->GetPhysicsAsset());
				}
			}
		}
		if (BasePhat)
		{
			BaseMesh->SetPhysicsAsset(BasePhat);
			if (OtherPhats.Num())
			{
				MergePhysicsAssets(OtherPhats, Params.BoneBodiesToOmit, BasePhat);
			}
		}
	}

	FMagicSkeletalMerger Merger
	(
		BaseMesh
		, Params.MeshesToMerge
		, Params.bCreateCloth
		, Params.bMergeMorphTargets
		, Params.MorphsToBake
		, BufferAccess
		, Params.bMergeIdenticalMaterials
	);

	if (!Merger.DoMerge())
	{
		PrintOnScreenMessage("Merge Failed!", ELogVerbosity::Error);
		return nullptr;
	}

	// if is editor version, it can be handled when opening the mesh in content browser, no need to try to do it here
	if (BaseMesh->GetSkeleton() == nullptr && !bFromEditorVersion)
	{
		FSkeletonMergeParams SkeletonMergeParams;
		SkeletonMergeParams.SkeletonsToMerge = UniqueSkeletons;
		SkeletonMergeParams.bMergeSockets = true;
		SkeletonMergeParams.bMergeBlendProfiles = true;
		SkeletonMergeParams.bMergeCurveNames = true;
		SkeletonMergeParams.bMergeVirtualBones = true;
		SkeletonMergeParams.bMergeAnimSlotGroups = true;
		USkeleton* GeneratedSkel = USkeletalMergingLibrary::MergeSkeletons(SkeletonMergeParams);
		for (const USkeleton* Skel : UniqueSkeletons)
		{
			GeneratedSkel->AddCompatibleSkeleton(Skel);
		}
		BaseMesh->SetSkeleton(GeneratedSkel);

#if ENGINE_MINOR_VERSION < 4
		GeneratedSkel->MergeAllBonesToBoneTree(BaseMesh);
#else
		GeneratedSkel->MergeAllBonesToBoneTree(BaseMesh, false);
#endif
	}

	// now merge mesh curve datas too if we have any
	{
		TMap<FName, const FCurveMetaData*> UniqueCurveDatas;

		for (const FMagicMergeSkeletalMeshToMerge& Mesh : Params.MeshesToMerge)
		{
			if (const UAnimCurveMetaData* AnimCurveMetaData = Mesh.Mesh->GetAssetUserData<UAnimCurveMetaData>())
			{
				AnimCurveMetaData->ForEachCurveMetaData
				(
					[&UniqueCurveDatas](FName InCurveName, const FCurveMetaData& InCurveMetaData)
					{
						UniqueCurveDatas.FindOrAdd(InCurveName, &InCurveMetaData);
					}
				);
			}
		}
		UAnimCurveMetaData* CurveDataForMesh = BaseMesh->GetAssetUserData<UAnimCurveMetaData>();
		if (CurveDataForMesh == nullptr)
		{
			CurveDataForMesh = NewObject<UAnimCurveMetaData>(BaseMesh, NAME_None, RF_Transactional);
			BaseMesh->AddAssetUserData(CurveDataForMesh);
		}
		for (const TPair<FName, const FCurveMetaData*>& CurveMetaDataPair : UniqueCurveDatas)
		{
			if (CurveMetaDataPair.Value)
			{
				CurveDataForMesh->AddCurveMetaData(CurveMetaDataPair.Key);

				// curve exists, not copy the actual data...
				FCurveMetaData& AddedData = *CurveDataForMesh->GetCurveMetaData(CurveMetaDataPair.Key);
				AddedData = *CurveMetaDataPair.Value;
				for (FBoneReference& BoneReference : AddedData.LinkedBones)
				{
					// im not sure these are even needed these are mesh curves and not skeleton curves, probably doesnt hurt
					BoneReference.Initialize(BaseMesh->GetSkeleton());
				}
			}
		}
	}

	if (BaseMesh && BaseMesh->GetSkeleton())
	{
		for (const TObjectPtr<UMorphTarget>& M : BaseMesh->GetMorphTargets())
		{
			BaseMesh->GetSkeleton()->AccumulateCurveMetaData(M->GetFName(), false, true);
		}
	}

	return BaseMesh;
}

USkeletalMesh* UMagicMergeBPLibrary::MergeMeshes_Editor
(
	const FMagicMeshMergeParams& Params
	, const FString& PackagePath
	, const FString& AssetName
)
{
#if WITH_EDITOR && WITH_EDITORONLY_DATA

	IAssetTools& AssetToolsModule = FModuleManager::GetModuleChecked<FAssetToolsModule>("AssetTools").Get();
	FString FormatedAssetName;
	FString BasePackageName = PackagePath + "/" + AssetName;
	FString UniquePackageName;
	AssetToolsModule.CreateUniqueAssetName(BasePackageName, "", UniquePackageName, FormatedAssetName);
	UPackage* Package = CreatePackage(*UniquePackageName);
	if (!Package)
	{
		return nullptr;
	}

	Package->FullyLoad();

	USkeletalMesh* BaseMesh = NewObject<USkeletalMesh>(Package, *FormatedAssetName, RF_Public | RF_Standalone);
	if (!BaseMesh)
	{
		return nullptr;
	}
	FMagicMeshMergeParams ParamsCopy = Params;
	BaseMesh = MergeMeshes_Impl(ParamsCopy, BaseMesh, true);
	if (!BaseMesh)
	{
		PrintOnScreenMessage("Merge Failed!", ELogVerbosity::Error);
		return nullptr;
	}

	// now derive the imported model from the render data
	FSkeletalMeshModel* NewImportedModel = BaseMesh->GetImportedModel();
	{
		int32 MeshImportedVertexIdx = 0;
		const FSkeletalMeshRenderData* RenderData = BaseMesh->GetResourceForRendering();

		for (int32 LODIdx = 0; LODIdx < RenderData->LODRenderData.Num(); LODIdx++)
		{
			int32 OriginalIndex = 0;
			FSkeletalMeshLODModel* NewLODModel = new FSkeletalMeshLODModel();
			NewImportedModel->LODModels.Add(NewLODModel);
			{
				const FSkeletalMeshLODRenderData* SourceRenderData = &RenderData->LODRenderData[LODIdx];
				TArray<int32> MeshToImportVertexMap;
				MeshToImportVertexMap.SetNumZeroed(SourceRenderData->GetNumVertices());

				TArray<uint32> IndexBuffer;
				IndexBuffer.Reserve(SourceRenderData->MultiSizeIndexContainer.GetIndexBuffer()->Num());
				for (int32 i = 0; i < SourceRenderData->MultiSizeIndexContainer.GetIndexBuffer()->Num(); i++)
				{
					IndexBuffer.Add(SourceRenderData->MultiSizeIndexContainer.GetIndexBuffer()->Get(i));
				}

				TArray<FSkelMeshSection> Sections;
				Sections.Reserve(SourceRenderData->RenderSections.Num());
				int32 MeshVertexIndex = 0;
				for (int32 RenderSectionIdx = 0; RenderSectionIdx < SourceRenderData->RenderSections.Num(); RenderSectionIdx++)
				{
					const FSkelMeshRenderSection& SourceRenderSection = SourceRenderData->RenderSections[RenderSectionIdx];
					FSkelMeshSection Section;
					Section.BaseIndex = SourceRenderSection.BaseIndex;
					Section.BaseVertexIndex = SourceRenderSection.BaseVertexIndex;
					Section.bCastShadow = SourceRenderSection.bCastShadow;
					Section.bDisabled = SourceRenderSection.bDisabled;
					Section.BoneMap = SourceRenderSection.BoneMap;
					Section.bRecomputeTangent = SourceRenderSection.bRecomputeTangent;
					Section.bSelected = false;
					Section.ClothingData = SourceRenderSection.ClothingData;
					Section.ClothMappingDataLODs = SourceRenderSection.ClothMappingDataLODs;
					Section.CorrespondClothAssetIndex = SourceRenderSection.CorrespondClothAssetIndex;
					Section.GenerateUpToLodIndex = -1;
					Section.MaterialIndex = SourceRenderSection.MaterialIndex;

					Section.MaxBoneInfluences = SourceRenderData->GetSkinWeightVertexBuffer()->GetMaxBoneInfluences();

					Section.NumTriangles = SourceRenderSection.NumTriangles;
					Section.NumVertices = SourceRenderSection.NumVertices;

					// from UnrealBakeHelpers.cpp
					Section.OriginalDataSectionIndex = OriginalIndex++;
					FSkelMeshSourceSectionUserData& SectionUserData = NewImportedModel->LODModels[LODIdx].UserSectionsData.FindOrAdd(Section.OriginalDataSectionIndex);
					SectionUserData.CorrespondClothAssetIndex = SourceRenderSection.CorrespondClothAssetIndex;
					SectionUserData.ClothingData.AssetGuid = SourceRenderSection.ClothingData.AssetGuid;
					SectionUserData.ClothingData.AssetLodIndex = SourceRenderSection.ClothingData.AssetLodIndex;
					SectionUserData.bCastShadow = SourceRenderSection.bCastShadow;
					SectionUserData.bDisabled = SourceRenderSection.bDisabled;
					SectionUserData.bRecomputeTangent = SourceRenderSection.bRecomputeTangent;
					SectionUserData.RecomputeTangentsVertexMaskChannel = SourceRenderSection.RecomputeTangentsVertexMaskChannel;
					SectionUserData.bVisibleInRayTracing = SourceRenderSection.bVisibleInRayTracing;

					TArray<FSoftSkinVertex>& DestVertices{Section.SoftVertices};
					for (uint32 SectionVertexIdx = SourceRenderSection.BaseVertexIndex; SectionVertexIdx < SourceRenderSection.BaseVertexIndex + SourceRenderSection.GetNumVertices(); ++SectionVertexIdx)
					{
						MeshToImportVertexMap[MeshVertexIndex] = MeshImportedVertexIdx;
						MeshVertexIndex++;
						MeshImportedVertexIdx++;
						DestVertices.Emplace();
						FSoftSkinVertex& DestVertex = DestVertices.Last();

						DestVertex.Position = SourceRenderData->StaticVertexBuffers.PositionVertexBuffer.VertexPosition(SectionVertexIdx);
						DestVertex.TangentX = SourceRenderData->StaticVertexBuffers.StaticMeshVertexBuffer.VertexTangentX(SectionVertexIdx);
						DestVertex.TangentY = SourceRenderData->StaticVertexBuffers.StaticMeshVertexBuffer.VertexTangentY(SectionVertexIdx);
						DestVertex.TangentZ = SourceRenderData->StaticVertexBuffers.StaticMeshVertexBuffer.VertexTangentZ(SectionVertexIdx);

						FMemory::Memzero(DestVertex.UVs);
						for (uint32 j = 0; j < SourceRenderData->StaticVertexBuffers.StaticMeshVertexBuffer.GetNumTexCoords(); j++)
						{
							DestVertex.UVs[j] = SourceRenderData->StaticVertexBuffers.StaticMeshVertexBuffer.GetVertexUV(SectionVertexIdx, j);
						}
						if (BaseMesh->GetHasVertexColors())
						{
							DestVertex.Color = SourceRenderData->StaticVertexBuffers.ColorVertexBuffer.VertexColor(SectionVertexIdx);
						}

						FMemory::Memzero(DestVertex.InfluenceBones);
						FMemory::Memzero(DestVertex.InfluenceWeights);

						const FSkinWeightInfo& SrcSkinWeights{
							SourceRenderData->GetSkinWeightVertexBuffer()->GetVertexSkinWeights(SectionVertexIdx)
						};

						for (uint32 l = 0; l < MAX_TOTAL_INFLUENCES; ++l)
						{
							DestVertex.InfluenceBones[l] = SrcSkinWeights.InfluenceBones[l];
							DestVertex.InfluenceWeights[l] = SrcSkinWeights.InfluenceWeights[l];
						}

						// im getting crashes here, but i dont think i even need to do this, just let CreateImportDataFromLODModel handle it, then rebuild the mesh...
						// so lets just comment it out and see what happens.
						// if (SourceRenderSection.DuplicatedVerticesBuffer.bHasOverlappingVertices)
						// {
						// 	const int32 VertexInSection{DestVertices.Num() - 1};
						// 	const uint32 DupVertIndexStride{
						// 		SourceRenderSection.DuplicatedVerticesBuffer.DupVertIndexData.GetStride()
						// 	};
						// 	const uint8* const DupVertIndexPtr{
						// 		SourceRenderSection.DuplicatedVerticesBuffer.DupVertIndexData.GetDataPointer()
						// 	};
						//
						// 	const FIndexLengthPair* IndexAndCount{
						// 		reinterpret_cast<const FIndexLengthPair* const>(DupVertIndexPtr + VertexInSection *
						// 			DupVertIndexStride)
						// 	};
						// 	for (uint32 M = 0; M < IndexAndCount->Length; ++M)
						// 	{
						// 		const auto DupVertStride{SourceRenderSection.DuplicatedVerticesBuffer.DupVertData.GetStride()};
						// 		const auto DupVertPtr{SourceRenderSection.DuplicatedVerticesBuffer.DupVertData.GetDataPointer()};
						// 		Section.OverlappingVertices.FindOrAdd(VertexInSection).Add(*reinterpret_cast<const uint32* const>(DupVertPtr + (IndexAndCount->Index + M) * DupVertStride));
						// 	}
						// }
					}
					Sections.Add(Section);
				}

				NewLODModel->ActiveBoneIndices = SourceRenderData->ActiveBoneIndices;
				NewLODModel->IndexBuffer = IndexBuffer;
				NewLODModel->MaxImportVertex = SourceRenderData->GetNumVertices();
				NewLODModel->MeshToImportVertexMap = MeshToImportVertexMap;
				NewLODModel->NumTexCoords = SourceRenderData->GetNumTexCoords();
				NewLODModel->NumVertices = SourceRenderData->GetNumVertices();
				NewLODModel->RequiredBones = SourceRenderData->RequiredBones;
				NewLODModel->Sections = Sections;

				TMap<FName, FImportedSkinWeightProfileData> MergedImportedSkinWeightProfile;
				for (const FMagicMergeSkeletalMeshToMerge& MeshToMerge : Params.MeshesToMerge)
				{
					MergedImportedSkinWeightProfile.Append(MeshToMerge.Mesh->GetImportedModel()->LODModels[LODIdx].SkinWeightProfiles);
				}
				for (const FSkinWeightProfileInfo& Profile : BaseMesh->GetSkinWeightProfiles())
				{
					NewLODModel->SkinWeightProfiles.Add(Profile.Name, *MergedImportedSkinWeightProfile.Find(Profile.Name));
				}
			}

			//NOTE: important to set this so CreateImportDataFromLODModel doesnt exit early if it thinks the mesh is reduced
			BaseMesh->GetLODInfo(LODIdx)->ReductionSettings.TerminationCriterion = SkeletalMeshTerminationCriterion::SMTC_NumOfTriangles;
			BaseMesh->GetLODInfo(LODIdx)->ReductionSettings.NumOfTrianglesPercentage = 1.f;

			NewImportedModel->LODModels[LODIdx].SyncronizeUserSectionsDataArray();
		}
	}

	// now use mesh utilities to generate the import data from the lod model we just generated
	IMeshUtilities& MeshUtilities = FModuleManager::Get().LoadModuleChecked<IMeshUtilities>("MeshUtilities");
	MeshUtilities.CreateImportDataFromLODModel
	(
		BaseMesh
#if ENGINE_MINOR_VERSION > 3
		, true
#endif
	);

	// register the package
	Package->MarkPackageDirty();
	BaseMesh->MarkPackageDirty();
	BaseMesh->InvalidateDeriveDataCacheGUID();
	BaseMesh->Build();

	FSkinnedAssetCompilingManager& Manager = FSkinnedAssetCompilingManager::Get();
	if (Manager.IsAsyncCompilationAllowed(BaseMesh))
	{
		Manager.FinishCompilation({BaseMesh});
	}

	FAssetRegistryModule::AssetCreated(BaseMesh);

	// I cant remember why i do this but im sure i have a reason?... i wrote this originally like 4 years ago lol
	FProperty* Prop = FindFieldChecked<FProperty>(USkeletalMesh::StaticClass(), USkeletalMesh::GetSkeletonMemberName());
	FPropertyChangedEvent PropChange(Prop);
	BaseMesh->PostEditChangeProperty(PropChange);

	return BaseMesh;
#else
	return nullptr;
#endif
}

USkeletalMesh* UMagicMergeBPLibrary::MergeSkeletalMeshes_EditorOnly
(
	const FMagicMeshMergeParams& Params
)
{
#if WITH_EDITOR && WITH_EDITORONLY_DATA
	const TArray<FMagicMergeSkeletalMeshToMerge> MeshesToMerge = Params.MeshesToMerge.FilterByPredicate([](const FMagicMergeSkeletalMeshToMerge& M) { return M.Mesh != nullptr; });
	if (!MeshesToMerge.Num())
	{
		PrintOnScreenMessage("At least one skeletal mesh is required! Aborting", ELogVerbosity::Error);
		return nullptr;
	}
	const TArray<FMagicStaticMeshToMerge> Statics = Params.StaticMeshes.FilterByPredicate([](const FMagicStaticMeshToMerge& M) { return M.Mesh != nullptr && M.BoneName != NAME_None; });
	if (MeshesToMerge.Num() + Statics.Num() < 2)
	{
		return nullptr;
	}

	const FString PackagePath = FPaths::GetPath(MeshesToMerge[0].Mesh->GetPathName());
	const FString PackageName = MeshesToMerge[0].Mesh->GetName() + "_MagicMerged";

	USkeletalMesh* MergedMesh = MergeMeshes_Editor
	(
		Params
		, PackagePath
		, PackageName
	);
	return MergedMesh;
#endif
	return nullptr;
}

void UMagicMergeBPLibrary::RemoveCurvesByName(USkeleton* Skeleton, FString NameContains)
{
#if WITH_EDITOR
	if (Skeleton)
	{
		TArray<FName> CurvesToRemove;

		if (const UAnimCurveMetaData* AnimCurveMetaData = Skeleton->GetAssetUserData<UAnimCurveMetaData>())
		{
			AnimCurveMetaData->ForEachCurveMetaData
			(
				[&CurvesToRemove, NameContains](FName InCurveName, const FCurveMetaData& InCurveMetaData)
				{
					if (InCurveName.ToString().Contains(NameContains, ESearchCase::IgnoreCase))
					{
						CurvesToRemove.AddUnique(InCurveName);
					}
				}
			);
		}

		for (const FName CurveName : CurvesToRemove)
		{
			Skeleton->RemoveCurveMetaData(CurveName);
		}

		Skeleton->MarkPackageDirty();
	}
#endif
}

UPhysicsAsset* UMagicMergeBPLibrary::MergePhysicsAssets
(
	const TArray<UPhysicsAsset*>& PhysicsAssets
	, const TArray<FName>& BoneBodiesToOmit
	, UPhysicsAsset* BaseAsset /*= nullptr*/
)
{
	if (PhysicsAssets.Num())
	{
		// use first asset as base
		int32 StartIdx = 0;
		UPhysicsAsset* MergedAsset = nullptr;
		if (BaseAsset)
		{
			MergedAsset = BaseAsset;
		}
		else
		{
#if WITH_EDITOR && WITH_EDITORONLY_DATA
			MergedAsset = DuplicateAsset<UPhysicsAsset>(PhysicsAssets[0]);
			StartIdx = 1;
#else
			MergedAsset = FMagicSkeletalMerger::DuplicatePhysicsAsset(PhysicsAssets[0], GetTransientPackage());
#endif
		}

		for (int32 AssetIdx = StartIdx; AssetIdx < PhysicsAssets.Num(); AssetIdx++)
		{
			const UPhysicsAsset* CopyMe = PhysicsAssets[AssetIdx];

			// first copy constraints
			for (const TObjectPtr<UPhysicsConstraintTemplate>& CSToCopy : CopyMe->ConstraintSetup)
			{
				if (!CSToCopy) continue;

				if (BoneBodiesToOmit.Contains(CSToCopy->DefaultInstance.ConstraintBone1) || BoneBodiesToOmit.Contains(CSToCopy->DefaultInstance.ConstraintBone2))
				{
					continue;
				}

				// do we already have a constraint for these 2 bones?
				const TObjectPtr<UPhysicsConstraintTemplate>* ExistingCS = MergedAsset->ConstraintSetup.FindByPredicate
				(
					[CSToCopy](const TObjectPtr<UPhysicsConstraintTemplate>& TestCS)
					{
						return (
							TestCS->DefaultInstance.ConstraintBone1 == CSToCopy->DefaultInstance.ConstraintBone1
							&& TestCS->DefaultInstance.ConstraintBone2 == CSToCopy->DefaultInstance.ConstraintBone2
						);
					}
				);
				if (!ExistingCS)
				{
					UPhysicsConstraintTemplate* NewCs = DuplicateObject<UPhysicsConstraintTemplate>(CSToCopy, MergedAsset);
					MergedAsset->ConstraintSetup.Add(NewCs);
#if WITH_EDITORONLY_DATA
					for (const FPhysicsConstraintProfileHandle& Profile : NewCs->ProfileHandles)
					{
						MergedAsset->ConstraintProfiles.AddUnique(Profile.ProfileName);
					}
#endif
				}
			}

			// now copy body setups
			for (const TObjectPtr<USkeletalBodySetup>& SetUpToCopy : CopyMe->SkeletalBodySetups)
			{
				if (!SetUpToCopy) continue;

				if (BoneBodiesToOmit.Contains(SetUpToCopy->BoneName))
				{
					continue;
				}

				// does NewAsset have a body setup for this bone already?
				const TObjectPtr<USkeletalBodySetup>* ExistingSetup = MergedAsset->SkeletalBodySetups.FindByPredicate
				(
					[SetUpToCopy](const TObjectPtr<USkeletalBodySetup>& Sbs)
					{
						return Sbs->BoneName == SetUpToCopy->BoneName;
					}
				);

				TObjectPtr<USkeletalBodySetup> UseSetup = ExistingSetup ? *ExistingSetup : nullptr;
				if (!UseSetup)
				{
					// just duplicate it
					const FName SBSName = MakeUniqueObjectName(GetTransientPackage(), USkeletalBodySetup::StaticClass(), SetUpToCopy->GetFName(), EUniqueObjectNameOptions::GloballyUnique);
					USkeletalBodySetup* DupedSetup = DuplicateObject(SetUpToCopy, MergedAsset, SBSName);
					UseSetup = DupedSetup;
					MergedAsset->SkeletalBodySetups.Add(DupedSetup);
				}
				else
				{
					UseSetup->AddCollisionFrom(SetUpToCopy);
				}

				// now copy physical animation profiles
				// NOTE: unfortunately this wont work at runtime since the setters are editor only and PhysicalAnimationData is a private field.
				// if it was public i could make it work
				// 				const TArray<FPhysicalAnimationProfile>& ProfilesToCopy = SetUpToCopy->GetPhysicalAnimationProfiles();
				// 				for (const FPhysicalAnimationProfile& ProfileToCopy : ProfilesToCopy)
				// 				{
				// 					const FPhysicalAnimationProfile* ExistingProfile = UseSetup->FindPhysicalAnimationProfile(ProfileToCopy.ProfileName);
				// 					if (!ExistingProfile)
				// 					{
				// 						// duplicate it
				// 						UseSetup->AddPhysicalAnimationProfile(ProfileToCopy.ProfileName);
				// 						FPhysicalAnimationProfile* NewProfile = UseSetup->FindPhysicalAnimationProfile(ProfileToCopy.ProfileName);
				// 						NewProfile->PhysicalAnimationData = ProfileToCopy.PhysicalAnimationData;
				// #if WITH_EDITORONLY_DATA
				// 						MergedAsset->PhysicalAnimationProfiles.AddUnique(NewProfile->ProfileName);
				// #endif
				// 					}
				// 				}
			}
		}

		MergedAsset->UpdateBodySetupIndexMap();
		MergedAsset->UpdateBoundsBodiesArray();
		return MergedAsset;
	}

	return nullptr;
}

#if WITH_EDITOR
#include "Editor.h"
#endif

void UMagicMergeBPLibrary::PrintOnScreenMessage(const FString& Message, ELogVerbosity::Type Verbosity, bool bShowMessageDialog)
{
#if WITH_EDITOR
	const FColor Color = Verbosity < ELogVerbosity::Warning ? FColor::Red : (Verbosity == ELogVerbosity::Warning ? FColor::Yellow : FColor::Green);
	GEditor->AddOnScreenDebugMessage(INDEX_NONE, 5.f, Color, Message);

	if (bShowMessageDialog)
	{
		FMessageDialog::Open(Verbosity == ELogVerbosity::Error ? EAppMsgCategory::Error : EAppMsgCategory::Info, EAppMsgType::Ok, FText::FromString(Message));
	}

#else
	FFrame::KismetExecutionMessage(*Message, Verbosity);
#endif
	switch (Verbosity)
	{
		case ELogVerbosity::Error:
		{
			UE_LOG(LogMagicMergeBPLibrary, Error, TEXT("%s"), *Message)
			break;
		}
		case ELogVerbosity::Warning:
		{
			UE_LOG(LogMagicMergeBPLibrary, Warning, TEXT("%s"), *Message);
			break;
		}
		default:
		{
			UE_LOG(LogMagicMergeBPLibrary, Display, TEXT("%s"), *Message);
		}
	}
}

#undef LOCTEXT_NAMESPACE
