// Copyright 2025 Jacob Kostenick, All rights reserved.

#include "MagicSkeletalMerger.h"
#include "EngineUtils.h"
#include "SkeletalMeshTypes.h"
#include "ClothingAsset.h"
#include "ClothPhysicalMeshData.h"
#include "GPUSkinPublicDefs.h"
#include "MagicMergeMorphData.h"
#include "RawIndexBuffer.h"
#include "SkeletalRenderPublic.h"
#include "Engine/SkeletalMeshSocket.h"
#include "Animation/Skeleton.h"
#include "Misc/MessageDialog.h"
#include "Rendering/SkeletalMeshRenderData.h"
#if ENGINE_MINOR_VERSION > 4
#include "PhysicsEngine/SkeletalBodySetup.h"
#endif
#include "ClothConfig.h"
#include "Rendering/SkeletalMeshVertexClothBuffer.h"
#include "Engine/SkeletalMesh.h"
#include "Engine/SkinnedAssetCommon.h"
#include "PhysicsEngine/PhysicsAsset.h"

// Only used to be able to create new clothing assets and assign a new guid to them at runtime
class UMagicMergeNewClothingAsset : public UClothingAssetCommon
{
	public:
		void AssignNewGuid()
		{
			AssetGuid = FGuid::NewGuid();
		}
};

/**
 * note for anything who looks in here
 * the bulk of this file is like 99% identical to SkeletalMeshMerge.cpp in the engine
 * other than the cloth and morph target handling and other minor simplifications im trying to keep it mostly the same for ease of maintainence with engine updates
 */

DEFINE_LOG_CATEGORY(LogMagicSkeletalMeshMerging)

FMagicSkeletalMerger::FMagicSkeletalMerger
(
	USkeletalMesh* InMergeMesh
	, const TArray<FMagicMergeSkeletalMeshToMerge>& InMeshesToMerge
	, bool CreateCloth
	, bool MergeMorphs
	, const TArray<FMagicMorphBakeOption>& InMorphsToBake
	, EMeshBufferAccess InMeshBufferAccess
	, bool MergeIdenticalMaterials
)
	: MergeMesh(InMergeMesh)
	  , MeshesToMerge(InMeshesToMerge)
	  , bCreateCloth(CreateCloth)
	  , bMergeIdenticalMaterials(MergeIdenticalMaterials)
	  , bMergeMorphTargets(MergeMorphs)
	  , MeshBufferAccess(InMeshBufferAccess)
{
	check(MergeMesh);

	for (const FMagicMorphBakeOption& M : InMorphsToBake)
	{
		MorphBakeMap.Add(M.MorphName, M);
	}
}

UPhysicsAsset* FMagicSkeletalMerger::DuplicatePhysicsAsset(const UPhysicsAsset* CopyMe, UObject* Outer)
{
	const FName PhysicsAssetName = MakeUniqueObjectName(Outer, UPhysicsAsset::StaticClass(), CopyMe->GetFName(), EUniqueObjectNameOptions::GloballyUnique);

	UPhysicsAsset* Duped = DuplicateObject(CopyMe, Outer, PhysicsAssetName);
	TArray<FName> BodySetUps;

	int32 BodyIdx = 0;
	for (const TObjectPtr<USkeletalBodySetup>& SetUpToCopy : CopyMe->SkeletalBodySetups)
	{
		const FName SBSName = MakeUniqueObjectName(Outer, USkeletalBodySetup::StaticClass(), SetUpToCopy->GetFName(), EUniqueObjectNameOptions::GloballyUnique);
		Duped->SkeletalBodySetups[BodyIdx] = DuplicateObject(SetUpToCopy, Duped, SBSName);
		BodyIdx++;
	}
	return Duped;
}

/** Helper macro to call GenerateLODModel which requires compile time vertex type. */
#define GENERATE_LOD_MODEL( VertexType, NumUVs ) \
{\
	switch( NumUVs )\
	{\
	case 1:\
		GenerateLODModel< VertexType<1>,1 >( LODIdx );\
		break;\
	case 2:\
		GenerateLODModel< VertexType<2> ,2>( LODIdx );\
		break;\
	case 3:\
		GenerateLODModel< VertexType<3> ,3>( LODIdx );\
		break;\
	case 4:\
		GenerateLODModel< VertexType<4>,4 >( LODIdx );\
		break;\
	default:\
		checkf(false, TEXT("Invalid number of UV sets.  Must be between 0 and 4") );\
		break;\
	}\
}

/**
* Merge/Composite the list of source meshes onto the merge one
* The MergeMesh is reinitialized
* @return true if succeeded
*/
bool FMagicSkeletalMerger::DoMerge()
{
	MergeSkeleton();

	return FinalizeMesh();
}

void FMagicSkeletalMerger::MergeSkeleton()
{
	// Release the rendering resources.

	if (MergeMesh->GetResourceForRendering())
	{
		check(IsInGameThread());
		MergeMesh->ReleaseResources();
		MergeMesh->ReleaseResourcesFence.Wait();
	}

	// Build the reference skeleton & sockets.

	BuildReferenceSkeleton(MergeMesh->GetSkeleton());

	// Assign new reference skeleton.
	MergeMesh->SetRefSkeleton(NewRefSkeleton);

	if (IsInGameThread())
	{
		BuildSockets();
	}
	else
	{
		UE_LOG(LogMagicSkeletalMeshMerging, Warning, TEXT("Not in game thread, could not build mergemesh skeletal mesh sockets!"));
	}


	// Rebuild inverse ref pose matrices here as some access patterns 
	// may need to access these matrices before FinalizeMesh is called
	// (which would *normally* rebuild the inv ref matrices).
	MergeMesh->GetRefBasesInvMatrix().Empty();
	MergeMesh->CalculateInvRefMatrices();
}

bool FMagicSkeletalMerger::FinalizeMesh()
{
	bool Result = true;

	// Find the common maximum number of LODs available in the list of source meshes.

	const int32 MaxNumLODs = CalculateLodCount(MeshesToMerge);

	if (MaxNumLODs < 1)
	{
		UE_LOG(LogMagicSkeletalMeshMerging, Error, TEXT("Invalid source mesh list"));
		return false;
	}

	ReleaseMergeMeshResources(MaxNumLODs);

	// Create a mapping from each input mesh bone to bones in the merged mesh.

	SrcMeshInfo.Empty();
	SrcMeshInfo.AddZeroed(MeshesToMerge.Num());

	/*bool bAnyMeshHasPerPolyCollision = false;*/

	for (int32 MeshIdx = 0; MeshIdx < MeshesToMerge.Num(); MeshIdx++)
	{
		USkeletalMesh* SrcMesh = MeshesToMerge[MeshIdx].Mesh;
		if (SrcMesh)
		{
			if (SrcMesh->GetHasVertexColors())
			{
				MergeMesh->SetHasVertexColors(true);
#if WITH_EDITORONLY_DATA
				MergeMesh->SetVertexColorGuid(FGuid::NewGuid());
#endif
			}

			/*if (SrcMesh->GetEnablePerPolyCollision())
			{
				bAnyMeshHasPerPolyCollision = true;
			}*/

			FMergeMeshInfo& MeshInfo = SrcMeshInfo[MeshIdx];
			MeshInfo.SrcToDestRefSkeletonMap.AddUninitialized(SrcMesh->GetRefSkeleton().GetRawBoneNum());

			for (int32 BoneIndex = 0; BoneIndex < SrcMesh->GetRefSkeleton().GetRawBoneNum(); BoneIndex++)
			{
				FName SrcBoneName = SrcMesh->GetRefSkeleton().GetBoneName(BoneIndex);
				int32 DestBoneIndex = NewRefSkeleton.FindBoneIndex(SrcBoneName);

				if (DestBoneIndex == INDEX_NONE)
				{
					// Missing bones shouldn't be possible, but can happen with invalid meshes;
					// map any bone we are missing to the 'root'.

					DestBoneIndex = 0;
				}

				MeshInfo.SrcToDestRefSkeletonMap[BoneIndex] = DestBoneIndex;
			}
		}
	}

	// If things are going ok so far...
	if (Result)
	{
		// Array of per-lod number of UV sets
		TArray<uint32> PerLODNumUVSets;
		PerLODNumUVSets.AddZeroed(MaxNumLODs);

		// Get the number of UV sets for each LOD.
		for (int32 MeshIdx = 0; MeshIdx < MeshesToMerge.Num(); MeshIdx++)
		{
			const USkeletalMesh* SrcSkelMesh = MeshesToMerge[MeshIdx].Mesh;
			FSkeletalMeshRenderData* SrcResource = SrcSkelMesh->GetResourceForRendering();
			for (int32 LODIdx = 0; LODIdx < MaxNumLODs; LODIdx++)
			{
				if (SrcResource->LODRenderData.IsValidIndex(LODIdx))
				{
					uint32& NumUVSets = PerLODNumUVSets[LODIdx];
					NumUVSets = FMath::Max(NumUVSets, SrcResource->LODRenderData[LODIdx].GetNumTexCoords());
				}
			}
		}

		// process each LOD for the new merged mesh
		MergeMesh->AllocateResourceForRendering();

		// TODO, add a parralel for here if num lods > 1, will probably need to pre-alloc some stuff
		for (int32 LODIdx = 0; LODIdx < MaxNumLODs; LODIdx++)
		{
			FSkeletalMeshLODInfo* LODInfoPtr = MergeMesh->GetLODInfo(LODIdx);
			if (!LODInfoPtr)
			{
				LODInfoPtr = MeshesToMerge[0].Mesh->GetLODInfo(LODIdx);
			}
			bool bUseFullPrecisionUVs = LODInfoPtr ? LODInfoPtr->BuildSettings.bUseFullPrecisionUVs : false;
			if (!bUseFullPrecisionUVs)
			{
				GENERATE_LOD_MODEL(TGPUSkinVertexFloat16Uvs, PerLODNumUVSets[LODIdx]);
			}
			else
			{
				GENERATE_LOD_MODEL(TGPUSkinVertexFloat32Uvs, PerLODNumUVSets[LODIdx]);
			}
		}

		// update the merge skel mesh entries
		if (!ProcessMergeMesh())
		{
			Result = false;
		}

		// If in game, streaming must be disabled as there are no files to stream from.
		// In editor, the engine can stream from the DDC and create the required files on cook.
		if (!GIsEditor)
		{
			MergeMesh->NeverStream = true;
		}

		if (bMergeMorphTargets)
		{
			MergeMorphTargets();
		}
		
		/*if (bAnyMeshHasPerPolyCollision)
		{
			MergeMesh->CreateBodySetup();
			for (int32 MeshIdx = 0; MeshIdx < MeshesToMerge.Num(); MeshIdx++)
			{
				const USkeletalMesh* SrcMesh = MeshesToMerge[MeshIdx].Mesh;
				if (SrcMesh->GetBodySetup() && SrcMesh->GetEnablePerPolyCollision())
				{
					MergeMesh->SetBodySetup(SrcMesh->GetBodySetup());
					MergeMesh->SetEnablePerPolyCollision(false);
					break;
				}
			
			}
		}*/

		// Reinitialize the mesh's render resources.
		if (IsInGameThread())
		{
			//asserts if not happen on game thread
			MergeMesh->InitMorphTargets();
			MergeMesh->InitResources();
		}
		else
		{
			UE_LOG(LogMagicSkeletalMeshMerging, Warning, TEXT("Not in game thread, could not initialize mergemesh resources! You must do it yourself on the main thread!"));
		}
	}


	return Result;
}

/**
* Merge a bonemap with an existing bonemap and keep track of remapping
* (a bonemap is a list of indices of bones in the USkeletalMesh::RefSkeleton array)
* @param MergedBoneMap - out merged bonemap
* @param BoneMapToMergedBoneMap - out of mapping from original bonemap to new merged bonemap
* @param BoneMap - input bonemap to merge
*/
void FMagicSkeletalMerger::MergeBoneMap(TArray<FBoneIndexType>& MergedBoneMap, TArray<FBoneIndexType>& BoneMapToMergedBoneMap, const TArray<FBoneIndexType>& BoneMap)
{
	BoneMapToMergedBoneMap.AddUninitialized(BoneMap.Num());
	for (int32 IdxB = 0; IdxB < BoneMap.Num(); IdxB++)
	{
		BoneMapToMergedBoneMap[IdxB] = MergedBoneMap.AddUnique(BoneMap[IdxB]);
	}
}

static void BoneMapToNewRefSkel(const TArray<FBoneIndexType>& InBoneMap, const TArray<int32>& SrcToDestRefSkeletonMap, TArray<FBoneIndexType>& OutBoneMap)
{
	OutBoneMap.Empty();
	OutBoneMap.AddUninitialized(InBoneMap.Num());

	for (int32 i = 0; i < InBoneMap.Num(); i++)
	{
		check(InBoneMap[i] < SrcToDestRefSkeletonMap.Num());
		OutBoneMap[i] = SrcToDestRefSkeletonMap[InBoneMap[i]];
	}
}

void FMagicSkeletalMerger::RegisterMorphs(const TArray<UMorphTarget*>& MorphTargets) const
{
	if (MorphTargets.Num() > 0)
	{
		for (UMorphTarget* Morph : MorphTargets)
		{
			// if no lods have any vertices, remove the morph
			const bool bValid = Algo::AnyOf
			(
				Morph->GetMorphLODModels()
				, [](const FMorphTargetLODModel& Model)
				{
					return Model.Vertices.Num() > 0;
				}
			);

			if (bValid)
			{
				if (const FMagicMorphBakeOption* BakeInfo = MorphBakeMap.Find(Morph->GetFName()))
				{
					if (BakeInfo->bRemoveMorphAfterBaking)
					{
						continue;
					}
				}

				Morph->BaseSkelMesh = MergeMesh;
				MergeMesh->RegisterMorphTarget(Morph, false);
				if (MergeMesh->GetSkeleton())
				{
					MergeMesh->GetSkeleton()->AccumulateCurveMetaData(Morph->GetFName(), false, true);
				}
			}
			else
			{
				UE_LOG(LogMagicSkeletalMeshMerging, Warning, TEXT("Morph Target %s has no data, skipping add"), *Morph->GetName())
			}
		}
	}
}

void FMagicSkeletalMerger::MergeMorphTargets(bool bForceAddAll /* = false */)
{
	bool bUseMorphTools = false;
	bool bUseRuntimeData = false;
#if WITH_MORPH_TOOLS_SOURCE
	bUseRuntimeData = MeshesToMerge.FilterByPredicate([](const FMagicMergeSkeletalMeshToMerge& M) { return M.MorphToolsMorphTargetData.IsValid(); }).Num() > 0;
	bUseMorphTools = bUseRuntimeData;
#endif

	if (!bUseRuntimeData)
	{
		bUseRuntimeData = MeshesToMerge.FilterByPredicate([](const FMagicMergeSkeletalMeshToMerge& M) { return M.MagicMergeMorphData != nullptr; }).Num() > 0;
	}

	if (MergeMesh->GetMeshClothingAssets().Num() && MorphBakeMap.Num())
	{
		const int32 NumLods = this->MergeMesh->GetLODNum();
		for (int32 LodIdx = 0; LodIdx < NumLods; LodIdx++)
		{
			FSkeletalMeshLODRenderData& TargetLodData = MergeMesh->GetResourceForRendering()->LODRenderData[LodIdx];

			for (int32 SecIdx = 0; SecIdx < TargetLodData.RenderSections.Num(); SecIdx++)
			{
				FSkelMeshRenderSection& RenderSec = TargetLodData.RenderSections[SecIdx];
				if (RenderSec.HasClothingData())
				{
					if (UClothingAssetCommon* ClothingAsset = Cast<UClothingAssetCommon>
					(
						MergeMesh->GetSectionClothingAsset(LodIdx, SecIdx)
					))
					{
						// build kd-tree of the original, un-morphed points to look up later for this render section in order to bake the cloth data
						const uint32 StartIdx = RenderSec.BaseVertexIndex;
						const uint32 LastIdx = StartIdx + RenderSec.NumVertices;
						TArray<FVector3f> SectionPositions;

						for (uint32 VertIdx = StartIdx; VertIdx < LastIdx; VertIdx++)
						{
							const FVector3f VertexPosition = TargetLodData.StaticVertexBuffers.PositionVertexBuffer.VertexPosition(VertIdx);
							SectionPositions.Add(VertexPosition);
						}
						LodRenderSectionTrees.FindOrAdd(LodIdx).Add(SecIdx, FMagicKDTree::FromPoints(SectionPositions));
					}
				}
			}
		}
	}

	// if someone pass in runtime morph data, use that instead even if in editor
	if (bUseRuntimeData)
	{
		MergeMorphTargetImpl_Runtime(bForceAddAll, bUseMorphTools);
	}
	else
	{
		// this version will do nothing at runtime
		MergeMorphTargetImpl_Editor(bForceAddAll);
	}
}

void ApplyMorphBlend(FFinalSkinVertex& DestVertex, const FMorphTargetDelta& SrcMorph, float Weight)
{
	DestVertex.Position += SrcMorph.PositionDelta * Weight;

	// Save W before = operator. That overwrites W to be 127.
	int8 W = DestVertex.TangentZ.Vector.W;

	FVector TanZ = DestVertex.TangentZ.ToFVector();

	// add normal offset. can only apply normal deltas up to a weight of 1
	DestVertex.TangentZ = (TanZ + FVector(SrcMorph.TangentZDelta * FMath::Min(Weight, 1.0f))).GetUnsafeNormal();
	// Recover W
	DestVertex.TangentZ.Vector.W = W;
}

// this is basically just copying what happens in in UClothingAssetCommon::InvalidateFlaggedCachedData - keep it in sync what that on engine changes
void RegeneratePhysicalClothData(const UClothingAssetCommon* ClothingAsset, FClothPhysicalMeshData& PhysicalMeshData)
{
	const bool bNeedsInverseMasses = Algo::AnyOf(ClothingAsset->ClothConfigs, [](const TPair<FName, TObjectPtr<UClothConfigBase>>& Config) { return Config.Value->NeedsInverseMasses(); });
	const bool bNeedsNumInfluences = Algo::AnyOf(ClothingAsset->ClothConfigs, [](const TPair<FName, TObjectPtr<UClothConfigBase>>& Config) { return Config.Value->NeedsNumInfluences(); });
	const bool bNeedsSelfCollisionData = Algo::AnyOf(ClothingAsset->ClothConfigs, [](const TPair<FName, TObjectPtr<UClothConfigBase>>& Config) { return Config.Value->NeedsSelfCollisionData(); });
	const bool bNeedsTethers = Algo::AnyOf(ClothingAsset->ClothConfigs, [](const TPair<FName, TObjectPtr<UClothConfigBase>>& Config) { return Config.Value->NeedsTethers(); });

	float SelfCollisionRadius = 0.f;
	if (bNeedsSelfCollisionData)
	{
		for (const TPair<FName, TObjectPtr<UClothConfigBase>>& ClothConfig : ClothingAsset->ClothConfigs)
		{
			SelfCollisionRadius = FMath::Max(SelfCollisionRadius, ClothConfig.Value->GetSelfCollisionRadius());
		}
	}
	if (bNeedsInverseMasses)
	{
		PhysicalMeshData.CalculateInverseMasses();
	}

	// this one is not needed since we arent changing bone/weight information
	if (bNeedsNumInfluences)
	{
		PhysicalMeshData.CalculateNumInfluences();
	}
	if (bNeedsSelfCollisionData)
	{
		PhysicalMeshData.BuildSelfCollisionData(SelfCollisionRadius);
	}

	// invalidate and regenerate cached values since the vertices changed
	if (bNeedsTethers)
	{
		bool bThethersUseEuclideanDistance = false;
		bool bThethersUseGeodesicDistance = false;
		for (const TPair<FName, TObjectPtr<UClothConfigBase>>& ClothConfig : ClothingAsset->ClothConfigs)
		{
			if (ClothConfig.Value->NeedsTethers())
			{
				if (ClothConfig.Value->TethersUseGeodesicDistance())
				{
					bThethersUseGeodesicDistance = true;
				}
				else
				{
					bThethersUseEuclideanDistance = true;
				}
			}
		}
		PhysicalMeshData.CalculateTethers(bThethersUseEuclideanDistance, bThethersUseGeodesicDistance);
	}
}

void FMagicSkeletalMerger::UpdateMorphedClothVertices() const
{
	const int32 NumLods = this->MergeMesh->GetLODNum();
	for (int32 LodIdx = 0; LodIdx < NumLods; LodIdx++)
	{
		FSkeletalMeshLODRenderData& TargetLodData = MergeMesh->GetResourceForRendering()->LODRenderData[LodIdx];

		for (int32 SecIdx = 0; SecIdx < TargetLodData.RenderSections.Num(); SecIdx++)
		{
			FSkelMeshRenderSection& RenderSec = TargetLodData.RenderSections[SecIdx];
			if (RenderSec.HasClothingData())
			{
				if (UClothingAssetCommon* ClothingAsset = Cast<UClothingAssetCommon>
				(
					MergeMesh->GetSectionClothingAsset(LodIdx, SecIdx)
				))
				{
					// build kd-tree of the original, un-morphed points for the section
					const uint32 StartIdx = RenderSec.BaseVertexIndex;
					const uint32 LastIdx = StartIdx + RenderSec.NumVertices;
					TArray<FVector3f> SectionPositions;

					for (uint32 VertIdx = StartIdx; VertIdx < LastIdx; VertIdx++)
					{
						const FVector3f VertexPosition = TargetLodData.StaticVertexBuffers.PositionVertexBuffer.VertexPosition(VertIdx);
						SectionPositions.Add(VertexPosition);
					}
					const TSharedPtr<FMagicKDTree>& SectionTree = LodRenderSectionTrees.FindChecked(LodIdx).FindChecked(SecIdx);
					FClothPhysicalMeshData& PhysicalMeshData = ClothingAsset->LodData[LodIdx].PhysicalMeshData;

					for (int32 ClothVertIdx = 0; ClothVertIdx < PhysicalMeshData.Vertices.Num(); ClothVertIdx++)
					{
						const FVector3f& ClothPt = PhysicalMeshData.Vertices[ClothVertIdx];
						const int32 CloestVertIndexInSection = SectionTree->NearestNeighborSearch(ClothPt);
						const int32 ActualIdxOnMesh = CloestVertIndexInSection + RenderSec.BaseVertexIndex;
						const FVector3f MorphedPosition = TargetLodData.StaticVertexBuffers.PositionVertexBuffer.VertexPosition(ActualIdxOnMesh);
						// assign new pos
						PhysicalMeshData.Vertices[ClothVertIdx] = MorphedPosition;
						const FVector4f MorphedTangentZ = TargetLodData.StaticVertexBuffers.StaticMeshVertexBuffer.VertexTangentZ(ActualIdxOnMesh);
						// assign new normal
						PhysicalMeshData.Normals[ClothVertIdx] = FVector3f(MorphedTangentZ);
					}
					RegeneratePhysicalClothData(ClothingAsset, PhysicalMeshData);
				}
			}
		}
	}
}

void FMagicSkeletalMerger::BakeMorphIfNeeded(const FMorphTargetLODModel& MorphLodModel, FSkeletalMeshLODRenderData& TargetLodData, const FName MorphName, const int32 LodIdx) const
{
	if (const FMagicMorphBakeOption* BakeInfo = MorphBakeMap.Find(MorphName))
	{
		// bake morphs on main lod data
		for (const FMorphTargetDelta& Delta : MorphLodModel.Vertices)
		{
			FFinalSkinVertex Vertex;
			Vertex.Position = TargetLodData.StaticVertexBuffers.PositionVertexBuffer.VertexPosition(Delta.SourceIdx);
			Vertex.TangentX = TargetLodData.StaticVertexBuffers.StaticMeshVertexBuffer.VertexTangentX(Delta.SourceIdx);
			Vertex.TangentZ = TargetLodData.StaticVertexBuffers.StaticMeshVertexBuffer.VertexTangentZ(Delta.SourceIdx);
			ApplyMorphBlend(Vertex, Delta, BakeInfo->MorphWeight);
			TargetLodData.StaticVertexBuffers.StaticMeshVertexBuffer.SetVertexTangents
			(
				Delta.SourceIdx
				, Vertex.TangentX.ToFVector3f()
				, Vertex.GetTangentY()
				, Vertex.TangentZ.ToFVector3f()
			);
			TargetLodData.StaticVertexBuffers.PositionVertexBuffer.VertexPosition(Delta.SourceIdx) = Vertex.Position;
		}
	}
}

void FMagicSkeletalMerger::MergeMorphTargetImpl_Editor(bool bForceAddAll) const
{
#if WITH_EDITOR && WITH_EDITORONLY_DATA
	auto GatherMorphsForMesh = [](USkeletalMesh* Mesh)-> TMap<FName, UMorphTarget*>
	{
		TMap<FName, UMorphTarget*> Ret;
		for (TObjectPtr<UMorphTarget>& Target : Mesh->GetMorphTargets())
		{
			Ret.Add(Target.GetFName(), Target);
		}
		return Ret;
	};


	TArray<UMorphTarget*> NewMorphTargets = TArray<UMorphTarget*>();
	bool bOut = false;

	// build a map of all morph targets we might want
	TSet<FName> PossibleMorphsToAdd;
	for (int32 MeshIdx = 0; MeshIdx < MeshesToMerge.Num(); ++MeshIdx)
	{
		for (const TObjectPtr<UMorphTarget>& Morph : MeshesToMerge[MeshIdx].Mesh->GetMorphTargets())
		{
			PossibleMorphsToAdd.Add(Morph->GetFName());
		}
	}

	for (int32 LODIndex = 0; LODIndex < MergeMesh->GetResourceForRendering()->LODRenderData.Num(); ++LODIndex)
	{
		FSkeletalMeshLODRenderData& TargetLodData = MergeMesh->GetResourceForRendering()->LODRenderData[LODIndex];

		TArray<int32> VertexIndexToSectionIdx;
		VertexIndexToSectionIdx.SetNumZeroed(TargetLodData.GetNumVertices());
		for (uint32 RenderVertexIdx = 0; RenderVertexIdx < TargetLodData.GetNumVertices(); RenderVertexIdx++)
		{
			int32 SectionIdx;
			int32 SectionVertexIndex;
			TargetLodData.GetSectionFromVertexIndex(static_cast<int32>(RenderVertexIdx), SectionIdx, SectionVertexIndex);
			VertexIndexToSectionIdx[RenderVertexIdx] = SectionIdx;
		}


		// morph name -> array of delta for new morph target
		TMap<FName, TArray<FMorphTargetDelta>> DeltasPerMorph;

		for (int32 MeshIdx = 0; MeshIdx < MeshesToMerge.Num(); MeshIdx++)
		{
			const TMap<FName, UMorphTarget*> MeshMorphs = GatherMorphsForMesh(MeshesToMerge[MeshIdx].Mesh);

			if (MeshMorphs.Num() < 1)
			{
				continue;
			}

			TArray<FName> AllMorphs;
			MeshMorphs.GetKeys(AllMorphs);
			if (LODIndex > 0 && (MeshMorphs.FindChecked(AllMorphs[0])->GetMorphLODModels().Num() < LODIndex + 1))
			{
				bOut = true;
				break;
			}

			const FName MeshName = MeshesToMerge[MeshIdx].Mesh->GetFName();
			const TMap<int32, TArray<int32>>& OriginalMeshMapPerLod = this->OriginalVertIdxToNewPerLod.FindChecked(MeshName);
			const TArray<int32>* OriginalMeshMapForLod = OriginalMeshMapPerLod.Find(LODIndex);
			if (!OriginalMeshMapForLod)
			{
				continue;
			}

			for (auto Morph = MeshMorphs.CreateConstIterator(); Morph; ++Morph)
			{
				// dont add morphs that werent present on the original mesh, i may have removed them on purpose (e.g) baking				
				const FName MorphName = Morph.Key();

				if (!DeltasPerMorph.Contains(MorphName))
				{
					DeltasPerMorph.Add(MorphName, TArray<FMorphTargetDelta>{});
					if (LODIndex == 0)
					{
						NewMorphTargets.Add(NewObject<UMorphTarget>(MergeMesh, MorphName));
					}
				}

				TArray<FMorphTargetDelta>* DeltasForNewMorph = DeltasPerMorph.Find(MorphName);
				const TArray<FMorphTargetDelta>& DeltasFromOldMorph = Morph.Value()->GetMorphLODModels()[LODIndex].Vertices;

				for (FMorphTargetDelta Vert : DeltasFromOldMorph)
				{
					const int32 OldSrcIdx = Vert.SourceIdx;
					const int32 NewSourceIdx = (*OriginalMeshMapForLod)[OldSrcIdx];
					check(NewSourceIdx >= 0);
					Vert.SourceIdx = NewSourceIdx;
					DeltasForNewMorph->Add(Vert);
				}
			}
		}

		if (bOut)
		{
			break;
		}

		for (int32 MorphIdx = 0; MorphIdx < NewMorphTargets.Num(); ++MorphIdx)
		{
			UMorphTarget* MorphTarget = NewMorphTargets[MorphIdx];
			const FName MorphName = MorphTarget->GetFName();
			if (LODIndex >= MorphTarget->GetMorphLODModels().Num())
			{
				MorphTarget->GetMorphLODModels().AddDefaulted(LODIndex - MorphTarget->GetMorphLODModels().Num() + 1);
			}

			FMorphTargetLODModel& MorphModel = MorphTarget->GetMorphLODModels()[LODIndex];
			MorphModel.Vertices.Empty(DeltasPerMorph[MorphName].Num());
			MorphModel.bGeneratedByEngine = false;

			for (const FMorphTargetDelta SrcDelta : DeltasPerMorph[MorphName])
			{
				if (SrcDelta.PositionDelta.SizeSquared() > FMath::Square(0.015f) ||
					(SrcDelta.TangentZDelta.SizeSquared() > 0.01f))
				{
					MorphModel.Vertices.Add(SrcDelta);
					MorphModel.SectionIndices.AddUnique(VertexIndexToSectionIdx[SrcDelta.SourceIdx]);
				}
			}
			MorphModel.NumBaseMeshVerts = TargetLodData.GetNumVertices();
			MorphModel.Vertices.Sort(FCompareMorphTargetDeltas());
			MorphModel.Vertices.Shrink();
			MorphModel.NumVertices = MorphModel.Vertices.Num();

			BakeMorphIfNeeded(MorphModel, TargetLodData, MorphName, LODIndex);
		}
	}
	if (MorphBakeMap.Num())
	{
		UpdateMorphedClothVertices();
	}
	RegisterMorphs(NewMorphTargets);
#endif
}

void FMagicSkeletalMerger::MergeMorphTargetImpl_Runtime(bool bForceAddAll, bool bUseMorphTools) const
{
	TArray<UMorphTarget*> NewMorphTargets = TArray<UMorphTarget*>();
	bool bOut = false;

	// build a map of all morph targets we might want
	TSet<FName> PossibleMorphsToAdd;
	for (int32 MeshIdx = 0; MeshIdx < MeshesToMerge.Num(); ++MeshIdx)
	{
		for (const TObjectPtr<UMorphTarget>& Morph : MeshesToMerge[MeshIdx].Mesh->GetMorphTargets())
		{
			PossibleMorphsToAdd.Add(Morph->GetFName());
		}
	}

	for (int32 LODIndex = 0; LODIndex < MergeMesh->GetResourceForRendering()->LODRenderData.Num(); ++LODIndex)
	{
		FSkeletalMeshLODRenderData& TargetLodData = MergeMesh->GetResourceForRendering()->LODRenderData[LODIndex];

		TArray<int32> VertexIndexToSectionIdx;
		VertexIndexToSectionIdx.SetNumZeroed(TargetLodData.GetNumVertices());
		for (uint32 RenderVertexIdx = 0; RenderVertexIdx < TargetLodData.GetNumVertices(); RenderVertexIdx++)
		{
			int32 SectionIdx;
			int32 SectionVertexIndex;
			TargetLodData.GetSectionFromVertexIndex(static_cast<int32>(RenderVertexIdx), SectionIdx, SectionVertexIndex);
			VertexIndexToSectionIdx[RenderVertexIdx] = SectionIdx;
		}
		// morph name -> array of delta for new morph target
		TMap<FName, TArray<FMorphTargetDelta>> DeltasPerMorph;
		// morph name -> array of lod models


		for (int32 MeshIdx = 0; MeshIdx < MeshesToMerge.Num(); ++MeshIdx)
		{
			TMap<FName, TArray<FMorphTargetLODModel>> MeshMorphs;

			if (!bUseMorphTools)
			{
				if (!MeshesToMerge[MeshIdx].MagicMergeMorphData) continue;
			}
			else
			{
#if WITH_MORPH_TOOLS_SOURCE
				if (!MeshesToMerge[MeshIdx].MorphToolsMorphTargetData.IsValid()) continue;
#endif
			}

#if WITH_MORPH_TOOLS_SOURCE
			TSharedPtr<TMap<FName, FMorphToolsMorphTarget>> MorphData = MeshesToMerge[MeshIdx].MorphToolsMorphTargetData;
			if (MorphData.IsValid())
			{
				for (auto DataIter = MorphData->CreateConstIterator(); DataIter; ++DataIter)
				{
					for (int32 LodModelIdx = 0; LodModelIdx < DataIter.Value().LodModels.Num(); LodModelIdx++)
					{
						MeshMorphs.FindOrAdd(DataIter.Key()).Add(DataIter->Value.LodModels[LodModelIdx].ToLodModel());
					}
				}
			}
#endif
			if (!MeshMorphs.Num() && MeshesToMerge[MeshIdx].MagicMergeMorphData != nullptr)
			{
				const TMap<FName, FMagicMergeMorphTarget>& MagicMorphData = MeshesToMerge[MeshIdx].MagicMergeMorphData->GetMorphs();
				if (MagicMorphData.Num())
				{
					for (auto DataIter = MagicMorphData.CreateConstIterator(); DataIter; ++DataIter)
					{
						for (int32 LodModelIdx = 0; LodModelIdx < DataIter.Value().LodModels.Num(); LodModelIdx++)
						{
							MeshMorphs.FindOrAdd(DataIter.Key()).Add(DataIter->Value.LodModels[LodModelIdx].ToLodModel());
						}
					}
				}
			}

			if (MeshesToMerge[MeshIdx].Mesh == nullptr || MeshMorphs.Num() < 1)
			{
				continue;
			}

			TArray<FName> AllMorphNames;
			MeshMorphs.GetKeys(AllMorphNames);
			if (LODIndex > 0 && (MeshMorphs.FindChecked(AllMorphNames[0]).Num() < LODIndex + 1))
			{
				bOut = true;
				break;
			}

			const FName MeshName = MeshesToMerge[MeshIdx].Mesh->GetFName();
			const TMap<int32, TArray<int32>>& OriginalMeshMapPerLod = this->OriginalVertIdxToNewPerLod.FindChecked(MeshName);
			const TArray<int32>* OriginalMeshMapForLod = OriginalMeshMapPerLod.Find(LODIndex);
			if (!OriginalMeshMapForLod)
			{
				continue;
			}

			for (auto Morph = MeshMorphs.CreateConstIterator(); Morph; ++Morph)
			{
				// dont add morphs that werent present on the original mesh, i may have removed them on purpose (e.g) baking				
				const FName MorphName = Morph.Key();
				if (!bForceAddAll && !PossibleMorphsToAdd.Contains(MorphName))
				{
					continue;
				}

				if (!DeltasPerMorph.Contains(MorphName))
				{
					DeltasPerMorph.Add(MorphName, TArray<FMorphTargetDelta>{});
					if (LODIndex == 0)
					{
						NewMorphTargets.Add(NewObject<UMorphTarget>(MergeMesh, MorphName));
					}
				}

				if (!Morph.Value().IsValidIndex(LODIndex)) continue;

				TArray<FMorphTargetDelta>* DeltasForNewMorph = DeltasPerMorph.Find(MorphName);
				const TArray<FMorphTargetDelta>& DeltasFromOldMorph = Morph.Value()[LODIndex].Vertices;

				for (FMorphTargetDelta Vert : DeltasFromOldMorph)
				{
					const int32 OldSrcIdx = Vert.SourceIdx;
					const int32 NewSourcIdx = (*OriginalMeshMapForLod)[OldSrcIdx];
					check(NewSourcIdx >= 0);
					Vert.SourceIdx = NewSourcIdx;
					DeltasForNewMorph->Add(Vert);
				}
			}
		}

		if (bOut)
		{
			break;
		}

		for (int32 MorphIdx = 0; MorphIdx < NewMorphTargets.Num(); ++MorphIdx)
		{
			UMorphTarget* MorphTarget = NewMorphTargets[MorphIdx];
			const FName MorphName = MorphTarget->GetFName();
			if (LODIndex >= MorphTarget->GetMorphLODModels().Num())
			{
				MorphTarget->GetMorphLODModels().AddDefaulted(LODIndex - MorphTarget->GetMorphLODModels().Num() + 1);
			}

			FMorphTargetLODModel& MorphModel = MorphTarget->GetMorphLODModels()[LODIndex];
			MorphModel.Vertices.Empty(DeltasPerMorph[MorphName].Num());
			MorphModel.bGeneratedByEngine = false;

			for (const FMorphTargetDelta SrcDelta : DeltasPerMorph[MorphName])
			{
				if (SrcDelta.PositionDelta.SizeSquared() > FMath::Square(0.015f) ||
					(SrcDelta.TangentZDelta.SizeSquared() > 0.01f))
				{
					MorphModel.Vertices.Add(SrcDelta);
					MorphModel.SectionIndices.AddUnique(VertexIndexToSectionIdx[SrcDelta.SourceIdx]);
				}
			}
			MorphModel.NumBaseMeshVerts = TargetLodData.GetNumVertices();
			MorphModel.Vertices.Sort(FCompareMorphTargetDeltas());
			MorphModel.Vertices.Shrink();
			MorphModel.NumVertices = MorphModel.Vertices.Num();

			BakeMorphIfNeeded(MorphModel, TargetLodData, MorphName, LODIndex);
		}
	}

	if (MorphBakeMap.Num())
	{
		UpdateMorphedClothVertices();
	}

	RegisterMorphs(NewMorphTargets);
}

void FMagicSkeletalMerger::GenerateNewSectionArray
(
	TArray<FNewSectionInfo>& NewSectionArray
	, const int32 LODIdx
)
{
	const int32 MaxGPUSkinBones = FGPUBaseSkinVertexFactory::GetMaxGPUSkinBones();

	NewSectionArray.Empty();

	for (int32 MeshIdx = 0; MeshIdx < MeshesToMerge.Num(); MeshIdx++)
	{
		if (const USkeletalMesh* SrcMesh = MeshesToMerge[MeshIdx].Mesh)
		{
			const FString MeshName = SrcMesh->GetName();
			FSkeletalMeshRenderData* SrcResource = SrcMesh->GetResourceForRendering();
			const int32 SourceLODIdx = FMath::Min(LODIdx, SrcResource->LODRenderData.Num() - 1);
			FSkeletalMeshLODRenderData& SrcLODData = SrcResource->LODRenderData[SourceLODIdx];
			const FSkeletalMeshLODInfo& SrcLODInfo = *(SrcMesh->GetLODInfo(SourceLODIdx));

			// iterate over each section of this LOD
			for (int32 SectionIdx = 0; SectionIdx < SrcLODData.RenderSections.Num(); SectionIdx++)
			{
				constexpr int32 MaterialId = -1;
				FSkelMeshRenderSection& Section = SrcLODData.RenderSections[SectionIdx];

				// Convert Chunk.BoneMap from src to dest bone indices
				TArray<FBoneIndexType> DestChunkBoneMap;
				BoneMapToNewRefSkel(Section.BoneMap, SrcMeshInfo[MeshIdx].SrcToDestRefSkeletonMap, DestChunkBoneMap);

				// get the material for this section
				int32 MaterialIndex = Section.MaterialIndex;

				// use the remapping of material indices if there is a valid value
				if (SrcLODInfo.LODMaterialMap.IsValidIndex(SectionIdx) && SrcLODInfo.LODMaterialMap[SectionIdx] != INDEX_NONE && SrcMesh->GetMaterials().Num() > 0)
				{
					MaterialIndex = FMath::Clamp<int32>(SrcLODInfo.LODMaterialMap[SectionIdx], 0, SrcMesh->GetMaterials().Num() - 1);
				}

				// for meshes with disabled sections it seems this is sometimes invalid, and the LODMaterialMap isnt quite right either all the time
				// just make sure its a valid index and continue...
				MaterialIndex = FMath::Clamp<int32>(MaterialIndex, 0, SrcMesh->GetMaterials().Num() - 1);

				const FSkeletalMaterial& SkeletalMaterial = SrcMesh->GetMaterials()[MaterialIndex];
				UMaterialInterface* Material = SkeletalMaterial.MaterialInterface;

				// see if there is an existing entry in the array of new sections that matches its material
				// if there is a match then the source section can be added to its list of sections to merge 
				int32 FoundIdx = INDEX_NONE;
				for (int32 Idx = 0; Idx < NewSectionArray.Num(); Idx++)
				{
					FNewSectionInfo& NewSectionInfo = NewSectionArray[Idx];

					// check for a matching material or a matching material index id if it is valid  
					if (!Section.HasClothingData())
					{
						if (!bMergeIdenticalMaterials)
						{
							break;
						}
						if (Material == NewSectionInfo.Material)
						{
							check(NewSectionInfo.MergeSections.Num());
							if (NewSectionInfo.bHasCloth)
							{
								goto NewEntry;
							}

							// merge the bonemap from the source section with the existing merged bonemap
							TArray<FBoneIndexType> TempMergedBoneMap(NewSectionInfo.MergedBoneMap);
							TArray<FBoneIndexType> TempBoneMapToMergedBoneMap;
							MergeBoneMap(TempMergedBoneMap, TempBoneMapToMergedBoneMap, DestChunkBoneMap);

							// check to see if the newly merged bonemap is still within the bone limit for GPU skinning
							if (TempMergedBoneMap.Num() <= MaxGPUSkinBones)
							{
								// add the source section as a new merge entry
								FMergeSectionInfo& MergeSectionInfo = *new(NewSectionInfo.MergeSections) FMergeSectionInfo
								(
									SrcMesh
									, &SrcLODData.RenderSections[SectionIdx]
									, MeshesToMerge[MeshIdx].UVTransforms
								);
								// keep track of remapping for the existing chunk's bonemap 
								// so that the bone matrix indices can be updated for the vertices
								MergeSectionInfo.BoneMapToMergedBoneMap = TempBoneMapToMergedBoneMap;

								// use the updated bonemap for this new section
								NewSectionInfo.MergedBoneMap = TempMergedBoneMap;

								// keep track of the entry that was found
								FoundIdx = Idx;
								break;
							}
						}
					}
				}

				// new section entries will be created if the material for the source section was not found 
				// or merging it with an existing entry would go over the bone limit for GPU skinning
				if (FoundIdx == INDEX_NONE)
				{
				NewEntry:
					// create a new section entry
					// note to self: im prefixing the slot name here with mesh name so it stays unique after meshes are merged.
					// if its not unique. then when you call GenerateImportDataFromLodModel, the lod utilities code merges the sections even when it should not
					// this doesnt matter for runtime merge but might as well keep it the same
					const FString MaterialSlotName = MeshName + "_" + SkeletalMaterial.MaterialSlotName.ToString();
					const FMeshUVChannelInfo& UVChannelData = SkeletalMaterial.UVChannelData;
					FNewSectionInfo& NewSectionInfo = *new(NewSectionArray) FNewSectionInfo(Material, MaterialId, FName(*MaterialSlotName), UVChannelData);
					NewSectionInfo.bHasCloth = false;
					// initialize the merged bonemap to simply use the original chunk bonemap
					NewSectionInfo.MergedBoneMap = DestChunkBoneMap;
					if (Section.HasClothingData())
					{
						NewSectionInfo.SrcMeshIndex = MeshIdx;
						NewSectionInfo.bHasCloth = true;
						NewSectionInfo.SectionIdx = SectionIdx;
					}
					// add a new merge section entry
					FMergeSectionInfo& MergeSectionInfo = *new(NewSectionInfo.MergeSections) FMergeSectionInfo
					(
						SrcMesh
						, &SrcLODData.RenderSections[SectionIdx]
						, MeshesToMerge[MeshIdx].UVTransforms
					);
					// since merged bonemap == chunk.bonemap then remapping is just pass-through
					MergeSectionInfo.BoneMapToMergedBoneMap.Empty(DestChunkBoneMap.Num());
					for (int32 i = 0; i < DestChunkBoneMap.Num(); i++)
					{
						MergeSectionInfo.BoneMapToMergedBoneMap.Add(static_cast<FBoneIndexType>(i));
					}
				}
			}
		}
	}
}

template <typename VertexDataType, int32 NumTexCoords>
void CopyVertexFromSource
(
	VertexDataType& DestVert
	, const FSkeletalMeshLODRenderData& SrcLODData
	, int32 SourceVertIdx
	, bool bSourceLODUsesFullPrecisionUVs
	, const TMap<int32, FMagicMeshUVTransform>& UVTransforms
)
{
	DestVert.Position = SrcLODData.StaticVertexBuffers.PositionVertexBuffer.VertexPosition(SourceVertIdx);
	DestVert.TangentX = SrcLODData.StaticVertexBuffers.StaticMeshVertexBuffer.VertexTangentX(SourceVertIdx);
	DestVert.TangentZ = SrcLODData.StaticVertexBuffers.StaticMeshVertexBuffer.VertexTangentZ(SourceVertIdx);

	// Copy all UVs that are available
	uint32 LODNumTexCoords = SrcLODData.StaticVertexBuffers.StaticMeshVertexBuffer.GetNumTexCoords();
	const uint32 ValidLoopCount = FMath::Min(VertexDataType::NumTexCoords, LODNumTexCoords);
	for (uint32 UVIndex = 0; UVIndex < ValidLoopCount; ++UVIndex)
	{
		FVector2D UVs;
		if (bSourceLODUsesFullPrecisionUVs)
		{
			UVs = FVector2D(SrcLODData.StaticVertexBuffers.StaticMeshVertexBuffer.GetVertexUV_Typed<TGPUSkinVertexFloat32Uvs<NumTexCoords>::StaticMeshVertexUVType>(SourceVertIdx, UVIndex));
		}
		else
		{
			UVs = FVector2D(SrcLODData.StaticVertexBuffers.StaticMeshVertexBuffer.GetVertexUV_Typed<TGPUSkinVertexFloat16Uvs<NumTexCoords>::StaticMeshVertexUVType>(SourceVertIdx, UVIndex));
		}

		if (const FMagicMeshUVTransform* UVTransform = UVTransforms.Find(UVIndex))
		{
			if (UVTransform->HasAnyTransforms())
			{
				if (UVTransform->HasScale() && UVTransform->bApplyScaleFirst)
				{
					UVs.X *= UVTransform->Scale.X;
					UVs.Y *= UVTransform->Scale.Y;
				}

				if (UVTransform->HasOffset())
				{
					UVs.X += UVTransform->Offset.X;
					UVs.Y += UVTransform->Offset.Y;
				}

				if (UVTransform->HasScale() && !UVTransform->bApplyScaleFirst)
				{
					UVs.X *= UVTransform->Scale.X;
					UVs.Y *= UVTransform->Scale.Y;
				}
			}
		}

		DestVert.UVs[UVIndex] = FVector2f(UVs); // LWC_TODO: Precision loss
	}

	// now just fill up zero value if we didn't reach till end
	for (uint32 UVIndex = ValidLoopCount; UVIndex < VertexDataType::NumTexCoords; ++UVIndex)
	{
		DestVert.UVs[UVIndex] = FVector2f::ZeroVector;
	}
}

void FMagicSkeletalMerger::BuildCloth(TArray<FNewSectionInfo>& NewSectionArray, const int32 LODIdx) const
{
	FSkeletalMeshLODRenderData& MergeLODData = MergeMesh->GetResourceForRendering()->LODRenderData[LODIdx];
	TArray<FMeshToMeshVertData> MappingData;
	TArray<FClothBufferIndexMapping> ClothIndexMapping;

	for (int32 Idx = 0; Idx < NewSectionArray.Num(); Idx++)
	{
		const FNewSectionInfo& NewSectionInfo = NewSectionArray[Idx];
		if (NewSectionInfo.bHasCloth)
		{
			FSkelMeshRenderSection& TargetSection = MergeLODData.RenderSections[Idx];
			const FSkelMeshRenderSection* SourceSection = NewSectionInfo.MergeSections[0].Section;
			const UClothingAssetCommon* const SourceClothingAsset = Cast<UClothingAssetCommon>(MeshesToMerge[NewSectionInfo.SrcMeshIndex].Mesh->GetSectionClothingAsset(LODIdx, NewSectionInfo.SectionIdx));

			const FName NewClothAssetName = MakeUniqueObjectName(MergeMesh, UPhysicsAsset::StaticClass(), SourceClothingAsset->GetFName(), EUniqueObjectNameOptions::GloballyUnique);

			UMagicMergeNewClothingAsset* NewClothAsset = NewObject<UMagicMergeNewClothingAsset>(MergeMesh, NewClothAssetName);
			NewClothAsset->AssignNewGuid();

			// modify the stuff on this duped asset then move it over at the end by copying it to NewClothAsset
			UClothingAssetCommon* DupedAsset = DuplicateObject<UClothingAssetCommon>(SourceClothingAsset, nullptr);

			DupedAsset->PhysicsAsset = SourceClothingAsset->PhysicsAsset;
			DupedAsset->PostUpdateAllAssets();

			TargetSection.ClothMappingDataLODs = SourceSection->ClothMappingDataLODs;
			TargetSection.ClothingData.AssetGuid = NewClothAsset->GetAssetGuid();
			TargetSection.ClothingData.AssetLodIndex = SourceSection->ClothingData.AssetLodIndex;

			constexpr int32 ClothLODBias = 0;
			FClothBufferIndexMapping ClothBufferIndexMapping;
			ClothBufferIndexMapping.BaseVertexIndex = TargetSection.BaseVertexIndex;
			ClothBufferIndexMapping.MappingOffset = static_cast<uint32>(MappingData.Num());
			ClothBufferIndexMapping.LODBiasStride = static_cast<uint32>(TargetSection.ClothMappingDataLODs[ClothLODBias].Num());
			ClothIndexMapping.Add(ClothBufferIndexMapping);
			for (const TArray<FMeshToMeshVertData>& ClothMappingDataLOD : TargetSection.ClothMappingDataLODs)
			{
				MappingData += ClothMappingDataLOD;
			}

			for (int32 UseBoneIndex = 0; UseBoneIndex < SourceClothingAsset->UsedBoneNames.Num(); UseBoneIndex++)
			{
				const FName BoneName = SourceClothingAsset->UsedBoneNames[UseBoneIndex];
				const int32 BoneOnNewRefSkel = this->NewRefSkeleton.FindBoneIndex(BoneName);
				if (DupedAsset->UsedBoneIndices[UseBoneIndex] != BoneOnNewRefSkel)
				{
					DupedAsset->UsedBoneIndices[UseBoneIndex] = BoneOnNewRefSkel;
				}
			}

			const USkeletalMesh* OriginalClothOwnerMesh = MeshesToMerge[NewSectionInfo.SrcMeshIndex].Mesh;
			const FReferenceSkeleton& OriginalRefSkel = OriginalClothOwnerMesh->GetRefSkeleton();

			const int32 OldRefBoneIndex = SourceClothingAsset->ReferenceBoneIndex;
			const FName OldRefBoneName = OriginalRefSkel.GetBoneName(OldRefBoneIndex);
			const int32 NewRefBoneIndex = this->NewRefSkeleton.FindBoneIndex(OldRefBoneName);
			if (NewRefBoneIndex != INDEX_NONE)
			{
				DupedAsset->ReferenceBoneIndex = NewRefBoneIndex;
			}

			// now remap the bone indices the physical mesh data to the new merged bone indices
			FClothPhysicalMeshData& PhysicalMeshData = DupedAsset->LodData[LODIdx].PhysicalMeshData;
			TArray<FClothVertBoneData>& BoneData = PhysicalMeshData.BoneData;

			for (FClothVertBoneData& WeightData : BoneData)
			{
				for (uint16 InfluenceIndex = 0; InfluenceIndex < FClothVertBoneData::MaxTotalInfluences; InfluenceIndex++)
				{
					const uint16 OriginalBoneIndex = WeightData.BoneIndices[InfluenceIndex];
					if (OriginalBoneIndex != INDEX_NONE && SourceClothingAsset->UsedBoneNames.IsValidIndex(OriginalBoneIndex))
					{
						const FName BoneName = SourceClothingAsset->UsedBoneNames[OriginalBoneIndex];
						if (BoneName != NAME_None)
						{
							const int32 NewIndex = DupedAsset->UsedBoneNames.IndexOfByKey(BoneName);
							if (NewIndex != INDEX_NONE && NewIndex != OriginalBoneIndex)
							{
								WeightData.BoneIndices[InfluenceIndex] = NewIndex;
							}
						}
					}
				}
			}

			NewClothAsset->LodMap = MoveTemp(DupedAsset->LodMap);
			NewClothAsset->LodData = MoveTemp(DupedAsset->LodData);
			NewClothAsset->UsedBoneIndices = MoveTemp(DupedAsset->UsedBoneIndices);
			NewClothAsset->UsedBoneNames = MoveTemp(DupedAsset->UsedBoneNames);
			NewClothAsset->ReferenceBoneIndex = DupedAsset->ReferenceBoneIndex;
			NewClothAsset->PhysicsAsset = DupedAsset->PhysicsAsset;
			NewClothAsset->ClothConfigs = DupedAsset->ClothConfigs;

			// from Uzian | Mainframe thanks!
			for (TPair<FName, TObjectPtr<UClothConfigBase>>& ClothConfigItem : NewClothAsset->ClothConfigs)
			{
				if (UClothConfigCommon* const ClothConfig = Cast<UClothConfigCommon>(ClothConfigItem.Value))
				{
					ClothConfigItem.Value = DuplicateObject<UClothConfigCommon>(ClothConfig, MergeMesh, ClothConfig->GetFName());
				}
			}

			NewClothAsset->PostUpdateAllAssets();

			MergeMesh->GetMeshClothingAssets().AddUnique(NewClothAsset);
			TargetSection.CorrespondClothAssetIndex = MergeMesh->GetClothingAssetIndex(NewClothAsset);
			TargetSection.ClothingData.AssetGuid = NewClothAsset->GetAssetGuid();
			TargetSection.ClothingData.AssetLodIndex = SourceSection->ClothingData.AssetLodIndex;

			DupedAsset->MarkAsGarbage();
			DupedAsset = nullptr;
		}
		else
		{
			ClothIndexMapping.Add({0, 0, 0});
		}
	}

	MergeLODData.ClothVertexBuffer.Init(MappingData, ClothIndexMapping);
	MergeMesh->SetHasActiveClothingAssets(true);
}

/**
* Creates a new LOD model and adds the new merged sections to it. Modifies the MergedMesh.
* @param LODIdx - current LOD to process
*/
template <typename VertexDataType, int32 NumTexCoords>
void FMagicSkeletalMerger::GenerateLODModel
(
	int32 LODIdx
)
{
	// add the new LOD model entry
	FSkeletalMeshRenderData* MergeResource = MergeMesh->GetResourceForRendering();
	check(MergeResource);

	FSkeletalMeshLODRenderData& MergeLODData = *new FSkeletalMeshLODRenderData;
	MergeResource->LODRenderData.Add(&MergeLODData);
	// add the new LOD info entry
	FSkeletalMeshLODInfo& MergeLODInfo = MergeMesh->AddLODInfo();
	MergeLODInfo.ScreenSize = MergeLODInfo.LODHysteresis = UE_MAX_FLT;

	// generate an array with info about new sections that need to be created
	TArray<FNewSectionInfo> NewSectionArray;
	GenerateNewSectionArray(NewSectionArray, LODIdx);

	uint32 MaxIndex = 0;

	// merged vertex buffer
	TArray<VertexDataType> MergedVertexBuffer;
	// merged skin weight buffer
	TArray<FSkinWeightInfo> MergedSkinWeightBuffer;
	// merged vertex color buffer
	TArray<FColor> MergedColorBuffer;
	// merged index buffer
	TArray<uint32> MergedIndexBuffer;

	// The total number of UV sets for this LOD model
	uint32 TotalNumUVs = 0;

	uint32 SourceMaxBoneInfluences = 0;
	bool bSourceUse16BitBoneIndex = false;

	int32 TotalVerts = 0;
	bool bFoundclothAsset = false;

	for (int32 CreateIdx = 0; CreateIdx < NewSectionArray.Num(); CreateIdx++)
	{
		const FNewSectionInfo& NewSectionInfo = NewSectionArray[CreateIdx];

		// ActiveBoneIndices contains all the bones used by the verts from all the sections of this LOD model
		// Add the bones used by this new section
		for (int32 Idx = 0; Idx < NewSectionInfo.MergedBoneMap.Num(); Idx++)
		{
			MergeLODData.ActiveBoneIndices.AddUnique(NewSectionInfo.MergedBoneMap[Idx]);
		}

		// add the new section entry
		FSkelMeshRenderSection& Section = *new(MergeLODData.RenderSections) FSkelMeshRenderSection;

		// calculate flags for new section
		bool bAnySectionToMergeCastsShadows = false;
		bool bAnySectionToMergeRecomputeTangents = false;
		bool bAnySectionVisibleInRayTracing = false;
		ESkinVertexColorChannel RecomputeTangentChannel = ESkinVertexColorChannel::None;
		for (const FMergeSectionInfo& MergeSection : NewSectionInfo.MergeSections)
		{
			if (MergeSection.Section->bCastShadow)
			{
				bAnySectionToMergeCastsShadows = true;
			}
			if (MergeSection.Section->bRecomputeTangent)
			{
				bAnySectionToMergeRecomputeTangents = true;
			}
			if (MergeSection.Section->RecomputeTangentsVertexMaskChannel != ESkinVertexColorChannel::None)
			{
				RecomputeTangentChannel = MergeSection.Section->RecomputeTangentsVertexMaskChannel;
			}
			if (MergeSection.Section->bVisibleInRayTracing)
			{
				bAnySectionVisibleInRayTracing = true;
			}
		}

		Section.bCastShadow = bAnySectionToMergeCastsShadows;
		Section.bRecomputeTangent = bAnySectionToMergeRecomputeTangents;
		Section.RecomputeTangentsVertexMaskChannel = RecomputeTangentChannel;
		Section.bVisibleInRayTracing = bAnySectionVisibleInRayTracing;

		// set the new bonemap from the merged sections
		// these are the bones that will be used by this new section
		Section.BoneMap = NewSectionInfo.MergedBoneMap;

		// init vert totals
		Section.NumVertices = 0;

		// keep track of the current base vertex for this section in the merged vertex buffer
		Section.BaseVertexIndex = TotalVerts; //MergedVertexBuffer.Num();

		// find existing material index
		check(MergeMesh->GetMaterials().Num() == MaterialIds.Num());
		int32 MatIndex = INDEX_NONE;
		if (NewSectionInfo.MaterialId == -1 && bMergeIdenticalMaterials && !NewSectionInfo.bHasCloth)
		{
			MatIndex = MergeMesh->GetMaterials().Find(NewSectionInfo.Material);
		}
		else if (bMergeIdenticalMaterials && !NewSectionInfo.bHasCloth)
		{
			MatIndex = MaterialIds.Find(NewSectionInfo.MaterialId);
		}

		// if it doesn't exist, make new entry
		if (MatIndex == INDEX_NONE)
		{
			FSkeletalMaterial SkeletalMaterial(NewSectionInfo.Material, true, false, NewSectionInfo.SlotName, NAME_None);
#if WITH_EDITORONLY_DATA
			SkeletalMaterial.ImportedMaterialSlotName = NAME_None;
#endif
			SkeletalMaterial.UVChannelData = NewSectionInfo.UVChannelData;
			MergeMesh->GetMaterials().Add(SkeletalMaterial);
			MaterialIds.Add(NewSectionInfo.MaterialId);
			Section.MaterialIndex = MergeMesh->GetMaterials().Num() - 1;
		}
		else
		{
			Section.MaterialIndex = MatIndex;
		}

		// init tri totals
		Section.NumTriangles = 0;
		// keep track of the current base index for this section in the merged index buffer
		Section.BaseIndex = MergedIndexBuffer.Num();

		FMeshUVChannelInfo& MergedUVData = MergeMesh->GetMaterials()[Section.MaterialIndex].UVChannelData;

		// iterate over all of the sections that need to be merged together
		for (int32 MergeIdx = 0; MergeIdx < NewSectionInfo.MergeSections.Num(); MergeIdx++)
		{
			const FMergeSectionInfo& MergeSectionInfo = NewSectionInfo.MergeSections[MergeIdx];

			// update old vertex to new map, needed for morph targets
			if (!this->OriginalVertIdxToNewPerLod.Contains(MergeSectionInfo.SkelMesh->GetFName()))
			{
				OriginalVertIdxToNewPerLod.Add(MergeSectionInfo.SkelMesh->GetFName(), {});
			}

			TMap<int32, TArray<int32>>& VertMapForMeshAndLod = OriginalVertIdxToNewPerLod.FindChecked(MergeSectionInfo.SkelMesh->GetFName());
			if (!VertMapForMeshAndLod.Contains(LODIdx))
			{
				TArray<int32> VertMapForLod;
				const int32 NumVertsInOldMeshLod = MergeSectionInfo.SkelMesh->GetResourceForRendering()->LODRenderData[LODIdx].GetNumVertices();
				VertMapForLod.AddZeroed(NumVertsInOldMeshLod);
				VertMapForMeshAndLod.Add(LODIdx, VertMapForLod);
			}

			TArray<int32>& OriginalVertexIndexToNewForLod = VertMapForMeshAndLod.FindChecked(LODIdx);

			int32 SourceLODIdx = FMath::Min(LODIdx, MergeSectionInfo.SkelMesh->GetResourceForRendering()->LODRenderData.Num() - 1);

			// Take the max UV density for each UVChannel between all sections that are being merged.
			const int32 NewSectionMatId = MergeSectionInfo.Section->MaterialIndex;
			if (MergeSectionInfo.SkelMesh->GetMaterials().IsValidIndex(NewSectionMatId))
			{
				const FMeshUVChannelInfo& NewSectionUVData = MergeSectionInfo.SkelMesh->GetMaterials()[NewSectionMatId].UVChannelData;
				for (int32 i = 0; i < MAX_TEXCOORDS; i++)
				{
					const float NewSectionUVDensity = NewSectionUVData.LocalUVDensities[i];
					float& UVDensity = MergedUVData.LocalUVDensities[i];

					UVDensity = FMath::Max(UVDensity, NewSectionUVDensity);
				}
			}

			// get the source skel LOD info from this merge entry
			const FSkeletalMeshLODInfo& SrcLODInfo = *(MergeSectionInfo.SkelMesh->GetLODInfo(SourceLODIdx));

			// keep track of the lowest LOD displayfactor and hysteresis
			MergeLODInfo.ScreenSize.Default = FMath::Min<float>(MergeLODInfo.ScreenSize.Default, SrcLODInfo.ScreenSize.Default);
#if WITH_EDITORONLY_DATA
			for (const TPair<FName, float>& PerPlatform : SrcLODInfo.ScreenSize.PerPlatform)
			{
				float* Value = MergeLODInfo.ScreenSize.PerPlatform.Find(PerPlatform.Key);
				if (Value)
				{
					*Value = FMath::Min<float>(PerPlatform.Value, *Value);
				}
				else
				{
					MergeLODInfo.ScreenSize.PerPlatform.Add(PerPlatform.Key, PerPlatform.Value);
				}
			}
#endif
			MergeLODInfo.BuildSettings.bUseFullPrecisionUVs |= SrcLODInfo.BuildSettings.bUseFullPrecisionUVs;
			MergeLODInfo.BuildSettings.bUseBackwardsCompatibleF16TruncUVs |= SrcLODInfo.BuildSettings.bUseBackwardsCompatibleF16TruncUVs;
			MergeLODInfo.BuildSettings.bUseHighPrecisionTangentBasis |= SrcLODInfo.BuildSettings.bUseHighPrecisionTangentBasis;

			MergeLODInfo.LODHysteresis = FMath::Min<float>(MergeLODInfo.LODHysteresis, SrcLODInfo.LODHysteresis);

			// get the source skel LOD model from this merge entry
			const FSkeletalMeshLODRenderData& SrcLODData = MergeSectionInfo.SkelMesh->GetResourceForRendering()->LODRenderData[SourceLODIdx];

			// add required bones from this source model entry to the merge model entry
			for (int32 Idx = 0; Idx < SrcLODData.RequiredBones.Num(); Idx++)
			{
				FName SrcLODBoneName = MergeSectionInfo.SkelMesh->GetRefSkeleton().GetBoneName(SrcLODData.RequiredBones[Idx]);
				int32 MergeBoneIndex = NewRefSkeleton.FindBoneIndex(SrcLODBoneName);

				if (MergeBoneIndex != INDEX_NONE)
				{
					MergeLODData.RequiredBones.AddUnique(MergeBoneIndex);
				}
			}

			// update vert total
			Section.NumVertices += MergeSectionInfo.Section->NumVertices;

			// update total number of vertices 
			const int32 NumTotalVertices = MergeSectionInfo.Section->NumVertices;

			// add the vertices from the original source mesh to the merged vertex buffer					
			const int32 MaxVertIdx = FMath::Min<int32>
			(
				MergeSectionInfo.Section->BaseVertexIndex + NumTotalVertices
				, SrcLODData.StaticVertexBuffers.PositionVertexBuffer.GetNumVertices()
			);

			const int32 MaxColorIdx = SrcLODData.StaticVertexBuffers.ColorVertexBuffer.GetNumVertices();

			// update max number of influences
			const uint32 MaxBoneInfluences = SrcLODData.GetSkinWeightVertexBuffer()->GetMaxBoneInfluences();
			const bool bUse16BitBoneIndex = SrcLODData.GetSkinWeightVertexBuffer()->Use16BitBoneIndex();

			SourceMaxBoneInfluences = FMath::Max(SourceMaxBoneInfluences, MaxBoneInfluences);
			bSourceUse16BitBoneIndex |= bUse16BitBoneIndex;

			// update RenderSection number of max influences
			Section.MaxBoneInfluences = MaxBoneInfluences;

			// update total number of TexCoords
			const uint32 LODNumTexCoords = SrcLODData.StaticVertexBuffers.StaticMeshVertexBuffer.GetNumTexCoords();
			if (TotalNumUVs < LODNumTexCoords)
			{
				TotalNumUVs = LODNumTexCoords;
			}

			// keep track of the current base vertex index before adding any new vertices
			// this will be needed to remap the index buffer values to the new range
			const int32 CurrentBaseVertexIndex = TotalVerts; // MergedVertexBuffer.Num();

			for (int32 VertIdx = MergeSectionInfo.Section->BaseVertexIndex; VertIdx < MaxVertIdx; VertIdx++)
			{
				// add the new vertex
				VertexDataType& DestVert = MergedVertexBuffer[MergedVertexBuffer.AddUninitialized()];
				FSkinWeightInfo& DestWeight = MergedSkinWeightBuffer[MergedSkinWeightBuffer.AddUninitialized()];

				CopyVertexFromSource<VertexDataType, NumTexCoords>(DestVert, SrcLODData, VertIdx, SrcLODInfo.BuildSettings.bUseFullPrecisionUVs, MergeSectionInfo.UVTransforms);

				// update original vertex index to new vertex index map
				OriginalVertexIndexToNewForLod[VertIdx] = TotalVerts;
				TotalVerts += 1;

				DestWeight = SrcLODData.GetSkinWeightVertexBuffer()->GetVertexSkinWeights(VertIdx);

				// if the mesh uses vertex colors, copy the source color if possible or default to white
				if (MergeMesh->GetHasVertexColors())
				{
					if (VertIdx < MaxColorIdx)
					{
						const FColor& SrcColor = SrcLODData.StaticVertexBuffers.ColorVertexBuffer.VertexColor(VertIdx);
						MergedColorBuffer.Add(SrcColor);
					}
					else
					{
						const FColor ColorWhite(255, 255, 255);
						MergedColorBuffer.Add(ColorWhite);
					}
				}

				// remap the bone index used by this vertex to match the mergedbonemap 
				for (uint32 Idx = 0; Idx < MAX_TOTAL_INFLUENCES; Idx++)
				{
					if (DestWeight.InfluenceWeights[Idx] > 0)
					{
						checkSlow(MergeSectionInfo.BoneMapToMergedBoneMap.IsValidIndex(DestWeight.InfluenceBones[Idx]));
						DestWeight.InfluenceBones[Idx] = (FBoneIndexType)MergeSectionInfo.BoneMapToMergedBoneMap[DestWeight.InfluenceBones[Idx]];
					}
				}
			}

			// update total number of triangles
			Section.NumTriangles += MergeSectionInfo.Section->NumTriangles;

			// add the indices from the original source mesh to the merged index buffer					
			const int32 MaxIndexIdx = FMath::Min<int32>
			(
				MergeSectionInfo.Section->BaseIndex + MergeSectionInfo.Section->NumTriangles * 3
				, SrcLODData.MultiSizeIndexContainer.GetIndexBuffer()->Num()
			);

			for (int32 IndexIdx = MergeSectionInfo.Section->BaseIndex; IndexIdx < MaxIndexIdx; IndexIdx++)
			{
				uint32 SrcIndex = SrcLODData.MultiSizeIndexContainer.GetIndexBuffer()->Get(IndexIdx);

				// add offset to each index to match the new entries in the merged vertex buffer
				checkSlow(SrcIndex >= MergeSectionInfo.Section->BaseVertexIndex);
				uint32 DstIndex = SrcIndex - MergeSectionInfo.Section->BaseVertexIndex + CurrentBaseVertexIndex;
				checkSlow(DstIndex < (uint32)MergedVertexBuffer.Num());

				// add the new index to the merged vertex buffer
				MergedIndexBuffer.Add(DstIndex);
				if (MaxIndex < DstIndex)
				{
					MaxIndex = DstIndex;
				}
			}

			{
				if (MergeSectionInfo.Section->DuplicatedVerticesBuffer.bHasOverlappingVertices)
				{
					if (Section.DuplicatedVerticesBuffer.bHasOverlappingVertices)
					{
						// Merge
						int32 StartIndex = Section.DuplicatedVerticesBuffer.DupVertData.Num();
						int32 StartVertex = Section.DuplicatedVerticesBuffer.DupVertIndexData.Num();
						Section.DuplicatedVerticesBuffer.DupVertData.ResizeBuffer(StartIndex + MergeSectionInfo.Section->DuplicatedVerticesBuffer.DupVertData.Num());
						Section.DuplicatedVerticesBuffer.DupVertIndexData.ResizeBuffer(Section.NumVertices);

						uint8* VertData = Section.DuplicatedVerticesBuffer.DupVertData.GetDataPointer();
						uint8* IndexData = Section.DuplicatedVerticesBuffer.DupVertIndexData.GetDataPointer();
						for (int32 i = StartIndex; i < Section.DuplicatedVerticesBuffer.DupVertData.Num(); ++i)
						{
							*((uint32*)(VertData + i * sizeof(uint32))) += CurrentBaseVertexIndex - MergeSectionInfo.Section->BaseVertexIndex;
						}
						for (uint32 i = StartVertex; i < Section.NumVertices; ++i)
						{
							((FIndexLengthPair*)(IndexData + i * sizeof(FIndexLengthPair)))->Index += StartIndex;
						}
					}
					else
					{
						Section.DuplicatedVerticesBuffer.DupVertData = MergeSectionInfo.Section->DuplicatedVerticesBuffer.DupVertData;
						Section.DuplicatedVerticesBuffer.DupVertIndexData = MergeSectionInfo.Section->DuplicatedVerticesBuffer.DupVertIndexData;
						uint8* VertData = Section.DuplicatedVerticesBuffer.DupVertData.GetDataPointer();
						for (int32 i = 0; i < Section.DuplicatedVerticesBuffer.DupVertData.Num(); ++i)
						{
							*((uint32*)(VertData + i * sizeof(uint32))) += CurrentBaseVertexIndex - MergeSectionInfo.Section->BaseVertexIndex;
						}
					}
					Section.DuplicatedVerticesBuffer.bHasOverlappingVertices = true;
				}
				else
				{
					Section.DuplicatedVerticesBuffer.DupVertData.ResizeBuffer(1);
					Section.DuplicatedVerticesBuffer.DupVertIndexData.ResizeBuffer(Section.NumVertices);

					uint8* VertData = Section.DuplicatedVerticesBuffer.DupVertData.GetDataPointer();
					uint8* IndexData = Section.DuplicatedVerticesBuffer.DupVertIndexData.GetDataPointer();

					FMemory::Memzero(IndexData, Section.NumVertices * sizeof(FIndexLengthPair));
					FMemory::Memzero(VertData, sizeof(uint32));
				}
			}
		}
		if (NewSectionInfo.bHasCloth)
		{
			bFoundclothAsset = true;
		}
	}

	const bool bNeedsCPUAccess = (MeshBufferAccess == EMeshBufferAccess::ForceCPUAndGPU) ||
		MergeResource->RequiresCPUSkinning(GMaxRHIFeatureLevel);

	// sort required bone array in strictly increasing order
	MergeLODData.RequiredBones.Sort();
	MergeMesh->GetRefSkeleton().EnsureParentsExistAndSort(MergeLODData.ActiveBoneIndices);

	// copy the new vertices and indices to the vertex buffer for the new model
	MergeLODData.StaticVertexBuffers.StaticMeshVertexBuffer.SetUseFullPrecisionUVs(MergeLODInfo.BuildSettings.bUseFullPrecisionUVs);

	MergeLODData.StaticVertexBuffers.PositionVertexBuffer.Init(MergedVertexBuffer.Num(), bNeedsCPUAccess);
	MergeLODData.StaticVertexBuffers.StaticMeshVertexBuffer.Init(MergedVertexBuffer.Num(), TotalNumUVs, bNeedsCPUAccess);

	bool bUseBackwardsCompatibleF16TruncUVs = MergeLODInfo.BuildSettings.bUseBackwardsCompatibleF16TruncUVs;

	for (int i = 0; i < MergedVertexBuffer.Num(); i++)
	{
		MergeLODData.StaticVertexBuffers.PositionVertexBuffer.VertexPosition(i) = MergedVertexBuffer[i].Position;
		MergeLODData.StaticVertexBuffers.StaticMeshVertexBuffer.SetVertexTangents(i, MergedVertexBuffer[i].TangentX.ToFVector3f(), MergedVertexBuffer[i].GetTangentY(), MergedVertexBuffer[i].TangentZ.ToFVector3f());
		for (uint32 j = 0; j < TotalNumUVs; j++)
		{
			MergeLODData.StaticVertexBuffers.StaticMeshVertexBuffer.SetVertexUV(i, j, MergedVertexBuffer[i].UVs[j], bUseBackwardsCompatibleF16TruncUVs);
		}
	}

	MergeLODData.SkinWeightVertexBuffer.SetMaxBoneInfluences(SourceMaxBoneInfluences);
	MergeLODData.SkinWeightVertexBuffer.SetUse16BitBoneIndex(bSourceUse16BitBoneIndex);
	MergeLODData.SkinWeightVertexBuffer.SetNeedsCPUAccess(bNeedsCPUAccess);

	// copy vertex resource arrays
	MergeLODData.SkinWeightVertexBuffer = MergedSkinWeightBuffer;

	if (MergeMesh->GetHasVertexColors())
	{
		MergeLODData.StaticVertexBuffers.ColorVertexBuffer.InitFromColorArray(MergedColorBuffer);
	}


	const uint8 DataTypeSize = (MaxIndex < MAX_uint16) ? sizeof(uint16) : sizeof(uint32);
	MergeLODData.MultiSizeIndexContainer.RebuildIndexBuffer(DataTypeSize, MergedIndexBuffer);
	if (bFoundclothAsset && bCreateCloth)
	{
		BuildCloth(NewSectionArray, LODIdx);
	}
}

/**
* (Re)initialize and merge skeletal mesh info from the list of source meshes to the merge mesh
* @return true if succeeded
*/
bool FMagicSkeletalMerger::ProcessMergeMesh() const
{
	bool Result = true;

	// copy settings and bone info from src meshes
	bool bNeedsInit = true;

	for (int32 MeshIdx = 0; MeshIdx < MeshesToMerge.Num(); MeshIdx++)
	{
		if (const USkeletalMesh* SrcMesh = MeshesToMerge[MeshIdx].Mesh)
		{
			if (bNeedsInit)
			{
				// initialize the merged mesh with the first src mesh entry used
				MergeMesh->SetImportedBounds(SrcMesh->GetImportedBounds());

				// only initialize once
				bNeedsInit = false;
			}
			else
			{
				// add bounds
				MergeMesh->SetImportedBounds(MergeMesh->GetImportedBounds() + SrcMesh->GetImportedBounds());
			}
		}
	}

	// Rebuild inverse ref pose matrices.
	MergeMesh->GetRefBasesInvMatrix().Empty();
	MergeMesh->CalculateInvRefMatrices();

	return Result;
}

int32 FMagicSkeletalMerger::CalculateLodCount(const TArray<FMagicMergeSkeletalMeshToMerge>& SourceMeshList) const
{
	int32 LodCount = INT_MAX;

	for (int32 i = 0, MeshCount = SourceMeshList.Num(); i < MeshCount; ++i)
	{
		USkeletalMesh* SourceMesh = SourceMeshList[i].Mesh;

		if (SourceMesh)
		{
			LodCount = FMath::Min<int32>(LodCount, SourceMesh->GetLODNum());
		}
	}

	if (LodCount == INT_MAX)
	{
		return -1;
	}

	// Decrease the number of LODs we are going to make based on StripTopLODs.
	// But, make sure there is at least one.

	LodCount = FMath::Max(LodCount, 1);

	return LodCount;
}

void FMagicSkeletalMerger::BuildReferenceSkeleton(const USkeleton* SkeletonAsset)
{
	NewRefSkeleton.Empty();

	// Iterate through all the source mesh reference skeletons and compose the merged reference skeleton.

	FReferenceSkeletonModifier RefSkelModifier(NewRefSkeleton, SkeletonAsset);

	for (int32 MeshIndex = 0; MeshIndex < MeshesToMerge.Num(); ++MeshIndex)
	{
		USkeletalMesh* SourceMesh = MeshesToMerge[MeshIndex].Mesh;

		if (!SourceMesh)
		{
			continue;
		}

		// Initialise new RefSkeleton with first mesh.

		if (NewRefSkeleton.GetRawBoneNum() == 0)
		{
			NewRefSkeleton = SourceMesh->GetRefSkeleton();
			continue;
		}

		// For subsequent meshes, add any missing bones.

		for (int32 i = 1; i < SourceMesh->GetRefSkeleton().GetRawBoneNum(); ++i)
		{
			FName SourceBoneName = SourceMesh->GetRefSkeleton().GetBoneName(i);
			const int32 TargetBoneIndex = NewRefSkeleton.FindRawBoneIndex(SourceBoneName);

			// If the source bone is present in the new RefSkeleton, we skip it.

			if (TargetBoneIndex != INDEX_NONE)
			{
				continue;
			}

			// Add the source bone to the RefSkeleton.

			const int32 SourceParentIndex = SourceMesh->GetRefSkeleton().GetParentIndex(i);
			FName SourceParentName = SourceMesh->GetRefSkeleton().GetBoneName(SourceParentIndex);
			const int32 TargetParentIndex = NewRefSkeleton.FindRawBoneIndex(SourceParentName);

			if (TargetParentIndex == INDEX_NONE)
			{
				continue;
			}

			FMeshBoneInfo MeshBoneInfo = SourceMesh->GetRefSkeleton().GetRefBoneInfo()[i];
			MeshBoneInfo.ParentIndex = TargetParentIndex;

			RefSkelModifier.Add(MeshBoneInfo, SourceMesh->GetRefSkeleton().GetRefBonePose()[i]);
		}
	}
}

void FMagicSkeletalMerger::ReleaseMergeMeshResources(int32 Slack) const
{
	FSkeletalMeshRenderData* Resource = MergeMesh->GetResourceForRendering();
	if (Resource)
	{
		Resource->LODRenderData.Empty(Slack);
	}

	MergeMesh->SetNumSourceModels(0);
	MergeMesh->GetMaterials().Empty();
}

bool FMagicSkeletalMerger::AddSocket(const USkeletalMeshSocket* NewSocket, bool bIsSkeletonSocket) const
{
	TArray<TObjectPtr<USkeletalMeshSocket>>& MergeMeshSockets = MergeMesh->GetMeshOnlySocketList();

	// Verify the socket doesn't already exist in the current Mesh list.
	for (USkeletalMeshSocket const* const ExistingSocket : MergeMeshSockets)
	{
		if (ExistingSocket->SocketName == NewSocket->SocketName)
		{
			return false;
		}
	}

	// The Skeleton will only be valid in cases where the passed in mesh already had a skeleton
	// (i.e. an existing mesh was used, or a created mesh was explicitly assigned a skeleton).
	// In either case, we want to avoid adding sockets to the Skeleton (as it is shared), but we
	// still need to check against it to prevent duplication.
	if (bIsSkeletonSocket && MergeMesh->GetSkeleton())
	{
		for (USkeletalMeshSocket const* const ExistingSocket : MergeMesh->GetSkeleton()->Sockets)
		{
			return false;
		}
	}

	USkeletalMeshSocket* NewSocketDuplicate = CastChecked<USkeletalMeshSocket>(StaticDuplicateObject(NewSocket, MergeMesh));
	MergeMeshSockets.Add(NewSocketDuplicate);

	return true;
}

void FMagicSkeletalMerger::AddSockets(const TArray<USkeletalMeshSocket*>& NewSockets, bool bAreSkeletonSockets) const
{
	for (const USkeletalMeshSocket* NewSocket : NewSockets)
	{
		AddSocket(NewSocket, bAreSkeletonSockets);
	}
}

void FMagicSkeletalMerger::BuildSockets() const
{
	TArray<TObjectPtr<USkeletalMeshSocket>>& MeshSocketList = MergeMesh->GetMeshOnlySocketList();
	MeshSocketList.Empty();

	// Iterate through the all the source MESH sockets, only adding the new sockets.

	for (const FMagicMergeSkeletalMeshToMerge& SourceMesh : MeshesToMerge)
	{
		if (SourceMesh.Mesh)
		{
			const TArray<USkeletalMeshSocket*>& NewMeshSocketList = SourceMesh.Mesh->GetMeshOnlySocketList();
			AddSockets(NewMeshSocketList, false);
		}
	}

	// Iterate through the all the source SKELETON sockets, only adding the new sockets.

	for (const FMagicMergeSkeletalMeshToMerge& SourceMesh : MeshesToMerge)
	{
		if (SourceMesh.Mesh)
		{
			const TArray<USkeletalMeshSocket*>& NewSkeletonSocketList = SourceMesh.Mesh->GetSkeleton()->Sockets;
			AddSockets(NewSkeletonSocketList, true);
		}
	}

	MergeMesh->RebuildSocketMap();
}
