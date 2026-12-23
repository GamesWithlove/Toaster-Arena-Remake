// Copyright 2025 Jacob Kostenick, All rights reserved.

#pragma once
#include "CoreMinimal.h"
#include "PhysicsEngine/PhysicsAsset.h"
#include "Engine/SkinnedAssetCommon.h"
#include "Animation/MorphTarget.h"
#include "Rendering/SkeletalMeshVertexBuffer.h"
#include "Rendering/SkeletalMeshRenderData.h"
#include "MagicKDTree.h"
#include "MagicMergeDefines.h"
#include "Engine/SkeletalMeshSocket.h"
#if WITH_MORPH_TOOLS_SOURCE
#include "MorphToolsRuntimeData.h"
#endif
#include "MagicSkeletalMerger.generated.h"


USTRUCT(BlueprintType, Category="Magic Merge")
struct MAGICMERGERUNTIME_API FMagicMeshUVTransform
{
	GENERATED_BODY()

	FMagicMeshUVTransform()
	{
		// defaults that wont do anything
		Offset = FVector2f::ZeroVector;
		Scale = FVector2f::One();
	}

	FORCEINLINE bool HasAnyTransforms() const
	{
		return HasScale() || HasOffset();
	}

	FORCEINLINE bool HasScale() const
	{
		return !Scale.Equals(FVector2f::One());
	}

	FORCEINLINE bool HasOffset() const
	{
		return !Offset.Equals(FVector2f::ZeroVector);
	}

	// Example: offset of (1,0) will move the uv for this mesh one whole slot to the right. an offset of (2, 1.5) will move it 2 slots to the right and 1.5 slots down
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Merge Params")
	FVector2f Offset;

	// uniform scale to apply per axis XY/UV axis
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Merge Params")
	FVector2f Scale;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Merge Params")
	bool bApplyScaleFirst = true;
};


DECLARE_LOG_CATEGORY_EXTERN(LogMagicSkeletalMeshMerging, All, All);

USTRUCT(BlueprintType, Category="Magic Merge")
struct MAGICMERGERUNTIME_API FMagicMergeSkeletalMeshToMerge
{
	GENERATED_BODY()

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Merge Params")
	TObjectPtr<USkeletalMesh> Mesh;

	// Optional UV transform for this mesh - each key in the map corresponds to a uv set 
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Merge Params", DisplayName="UV Transforms (Optional)")
	TMap<int32, FMagicMeshUVTransform> UVTransforms = {{0, FMagicMeshUVTransform()}};

	// Optional physics asset override for this mesh
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Merge Params", DisplayName="Physics Asset Override (Optional)")
	TObjectPtr<UPhysicsAsset> PhysicsAssetOverride;

#if WITH_MORPH_TOOLS_SOURCE
	// i would just store the runtime data ass here but uproperties cant be inside preprocessor block
	// probably no one will use this but me anwyay unless u really know what u are doing
	TSharedPtr<TMap<FName, struct FMorphToolsMorphTarget>> MorphToolsMorphTargetData;
#endif

	UPROPERTY()
	bool bIsEditorMerge = false;

	// Optional, but this is required for runtime merging of morph targets
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Merge Params", DisplayName="MorphData (Optional)", meta=(EditCondition="!bIsEditorMerge", EditConditionHides, HideEditConditionToggle))
	TObjectPtr<class UMagicMergeMorphData> MagicMergeMorphData;

	FMagicMergeSkeletalMeshToMerge(USkeletalMesh* InMesh, UMagicMergeMorphData* MorphData, UPhysicsAsset* InPhysicsAssetOverride): Mesh(InMesh), PhysicsAssetOverride(InPhysicsAssetOverride), MagicMergeMorphData(MorphData)
	{
	}

	FMagicMergeSkeletalMeshToMerge(): Mesh(nullptr), PhysicsAssetOverride(nullptr), MagicMergeMorphData(nullptr)
	{
	}

	FORCEINLINE bool Equals(const FMagicMergeSkeletalMeshToMerge& Other) const
	{
		return (
			this->Mesh == Other.Mesh && this->PhysicsAssetOverride == Other.PhysicsAssetOverride
		);
	}

	FORCEINLINE bool operator==(const FMagicMergeSkeletalMeshToMerge& Other) const
	{
		return Equals(Other);
	}

	FORCEINLINE bool operator!=(const FMagicMergeSkeletalMeshToMerge& Other) const
	{
		return !Equals(Other);
	}
};

USTRUCT(BlueprintType, Category="Magic Merge")
struct MAGICMERGERUNTIME_API FMagicMorphBakeOption
{
	GENERATED_BODY()

	public:
		UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Morph Baking")
		float MorphWeight = 0.f;

		UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Morph Baking")
		FName MorphName = NAME_None;

		UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Morph Baking")
		bool bRemoveMorphAfterBaking = true;
};

USTRUCT(BlueprintType, Category="Magic Merge")
struct MAGICMERGERUNTIME_API FMagicStaticMeshToMerge
{
	GENERATED_BODY()

	FMagicStaticMeshToMerge()
	{
		Mesh = nullptr;
	}
	
	FMagicStaticMeshToMerge(UStaticMesh* InMesh, FName InBoneName = NAME_None, const FTransform& InTransform = FTransform::Identity)
	{
		Mesh = InMesh;
		BoneName = InBoneName;
		GlobalOffset = InTransform;
	}

	UPROPERTY(EditAnywhere, Category = "Merge Params")
	TObjectPtr<UStaticMesh> Mesh;

	// bone to be 100% weighted to
	UPROPERTY(EditAnywhere, Category = "Merge Params")
	FName BoneName = NAME_None;

	// OPTIONAL global offset for this mesh
	UPROPERTY(EditAnywhere, Category = "Merge Params")
	FTransform GlobalOffset = FTransform::Identity;
};

USTRUCT(BlueprintType, Category="Magic Merge")
struct MAGICMERGERUNTIME_API FMagicMeshMergeParams
{
	GENERATED_BODY()

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Merge Params")
	TArray<FMagicMergeSkeletalMeshToMerge> MeshesToMerge;
	
	// static meshes can be merged with the skeletal meshes, you must provide a valid bone name, the static mesh will be 100% weighted to that bone
	// requires at least one skeletal mesh in MeshesToMerge with the BoneName already present
	// EDITOR ONLY, this will not do anything in a packaged game
	UPROPERTY(EditAnywhere, Category = "Merge Params")
	TArray<FMagicStaticMeshToMerge> StaticMeshes;

	// Whether or not the resulting mesh needs to be accessed by the CPU for any reason (e.g. for spawning particle effects).
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Merge Params")
	bool bNeedsCpuAccess;

	// if true, and the source meshes contain cloth, it will be re-created on the merged mesh if possible
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Merge Params")
	bool bCreateCloth;

	// merge morph targets (optional)
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Merge Params")
	bool bMergeMorphTargets;

	// morphs to bake, optional, requires bMergeMorphTargets to be set to true or it will do nothing!
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Merge Params")
	TArray<FMagicMorphBakeOption> MorphsToBake;

	// non-cloth slots that use the same material will be merged
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Merge Params")
	bool bMergeIdenticalMaterials;

	// OPTIONAL physics asset to use, otherwise the physics asset of all meshes will be attempted to be merged together
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Merge Params|Physics", DisplayName="Physics Asset (Optional)")
	TObjectPtr<UPhysicsAsset> PhysicsAsset;

	// OPTIONAL list of bones to omit from the generated merged physics asset, it will omit all bodies and constraints associated with the bone name
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Merge Params|Physics", DisplayName="Bone/Bodies To Omit (Optional)")
	TArray<FName> BoneBodiesToOmit;

	// optional skeleton to use if you already have a compatible one.
	// if you dont pass in a skeleton, 1 of the following will happen:
	// 1. If all meshes passed in use the same skeleton, that skeleton will be assigned to the result mesh
	// 2. Otherwise, an attempt will be made to auto-generate a new compatible skeleton
	// NOTE: if you pass a skeleton and its missing bones, that one of the mesh needs, it WILL crash, so be very careful
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Merge Params", DisplayName="Skeleton (Optional)", AdvancedDisplay)
	TObjectPtr<USkeleton> Skeleton;


	FMagicMeshMergeParams()
	{
		bNeedsCpuAccess = false;
		bCreateCloth = true;
		Skeleton = nullptr;
		bMergeMorphTargets = true;
		PhysicsAsset = nullptr;
		bMergeIdenticalMaterials = true;
	}
};

class MAGICMERGERUNTIME_API FMagicSkeletalMerger
{
	public:
		FMagicSkeletalMerger
		(
			USkeletalMesh* InMergeMesh
			, const TArray<FMagicMergeSkeletalMeshToMerge>& MeshesToMerge
			, bool CreateClothSecition
			, bool CopyMorphTarget
			, const TArray<FMagicMorphBakeOption>& InMorphsToBake
			, EMeshBufferAccess MeshBufferAccess = EMeshBufferAccess::Default
			, bool InMergeSameMaterials = true
		);

		~FMagicSkeletalMerger()
		{
			LodRenderSectionTrees.Empty();
		}

		static UPhysicsAsset* DuplicatePhysicsAsset(const UPhysicsAsset* CopyMe, UObject* Outer);

		/** Info about source mesh used in merge. */
		struct FMergeMeshInfo
		{
			/** Mapping from RefSkeleton bone index in source mesh to output bone index. */
			TArray<int32> SrcToDestRefSkeletonMap;
		};

		struct FMergeSectionInfo
		{
			/** ptr to source skeletal mesh for this section */
			const USkeletalMesh* SkelMesh;
			/** ptr to source section for merging */
			const FSkelMeshRenderSection* Section;
			/** mapping from the original BoneMap for this sections chunk to the new MergedBoneMap */
			TArray<FBoneIndexType> BoneMapToMergedBoneMap;

			const TMap<int32, FMagicMeshUVTransform>& UVTransforms;

			FMergeSectionInfo(const USkeletalMesh* InSkelMesh, const FSkelMeshRenderSection* InSection, const TMap<int32, FMagicMeshUVTransform>& InMeshUVTransforms)
				: SkelMesh(InSkelMesh)
				  , Section(InSection)
				  , UVTransforms(InMeshUVTransforms)
			{
			}
		};

		struct FNewSectionInfo
		{
			int32 SrcMeshIndex;
			int32 SectionIdx;
			bool bHasCloth;
			/** array of existing sections to merge */
			TArray<FMergeSectionInfo> MergeSections;
			/** merged bonemap */
			TArray<FBoneIndexType> MergedBoneMap;
			/** material for use by this section */
			UMaterialInterface* Material;

			/**
			* if -1 then we use the Material* to match new section entries
			* otherwise the MaterialId is used to find new section entries
			*/
			int32 MaterialId;

			/** material slot name, if multiple section use the same material we use the first slot name found */
			FName SlotName;

			/** Default UVChannelData for new sections. Will be recomputed if necessary */
			FMeshUVChannelInfo UVChannelData;

			FNewSectionInfo(UMaterialInterface* InMaterial, int32 InMaterialId, FName InSlotName, const FMeshUVChannelInfo& InUVChannelData)
				: SrcMeshIndex(INDEX_NONE), SectionIdx(INDEX_NONE), bHasCloth(false), Material(InMaterial)
				  , MaterialId(InMaterialId)
				  , SlotName(InSlotName)
				  , UVChannelData(InUVChannelData)
			{
			}
		};

		/**
		 * Merge/Composite skeleton and meshes together from the list of source meshes.
		 * @param RefPoseOverrides - An optional override for the merged skeleton's reference pose.
		 * @return true if succeeded
		 */

		bool DoMerge();
		void MergeSkeleton();

		/**
		 * Creates the merged mesh from the 'SrcMeshList' (note, this should only be called after MergeSkeleton()).
		 * Use when the reference skeleton is needed prior to finalizing the merged meshes (do not use with DoMerge()).
		 * @return 'true' if successful; 'false' otherwise.
		 */
		bool FinalizeMesh();
		void BuildCloth(TArray<FNewSectionInfo>& NewSectionArray, int32 LODIdx) const;

		void RegisterMorphs(const TArray<UMorphTarget*>& MorphTargets) const;

		/**
		* Creates a new LOD model and adds the new merged sections to it. Modifies the MergedMesh.
		* @param LODIdx - current LOD to process
		*/
		template <typename VertexDataType, int32 NumTexCoords>
		void GenerateLODModel
		(
			int32 LODIdx
		);

	private:
		struct FCompareMorphTargetDeltas
		{
			FORCEINLINE bool operator()(const FMorphTargetDelta& A, const FMorphTargetDelta& B) const
			{
				return (static_cast<int32>(A.SourceIdx) - static_cast<int32>(B.SourceIdx)) < 0;
			}
		};

		// mesh name -> lodIndex -> vert remap for that mesh lod
		TMap<FName, TMap<int32, TArray<int32>>> OriginalVertIdxToNewPerLod;

		/** Destination merged mesh */
		USkeletalMesh* MergeMesh;

		/** Array of source skeletal meshes  */
		const TArray<FMagicMergeSkeletalMeshToMerge>& MeshesToMerge;

		bool bCreateCloth;
		bool bMergeIdenticalMaterials;
		bool bMergeMorphTargets;
		TMap<FName, FMagicMorphBakeOption> MorphBakeMap;
		// lod idx -> section idx -> kd tree of section points
		TMap<int32, TMap<int32, const TSharedPtr<FMagicKDTree>>> LodRenderSectionTrees;

		/** Whether or not the resulting mesh needs to be accessed by the CPU (e.g. for particle spawning).*/
		EMeshBufferAccess MeshBufferAccess;

		/** Array of source mesh info structs. */
		TArray<FMergeMeshInfo> SrcMeshInfo;
		/** New reference skeleton, made from creating union of each part's skeleton. */
		FReferenceSkeleton NewRefSkeleton;

		/** Matches the Materials array in the final mesh - used for creating the right number of Material slots. */
		TArray<int32> MaterialIds;


		/** keeps track of an existing section that need to be merged with another */


		/**
		* Merge a bonemap with an existing bonemap and keep track of remapping
		* (a bonemap is a list of indices of bones in the USkeletalMesh::RefSkeleton array)
		* @param MergedBoneMap - out merged bonemap
		* @param BoneMapToMergedBoneMap - out of mapping from original bonemap to new merged bonemap
		* @param BoneMap - input bonemap to merge
		*/
		void MergeBoneMap(TArray<FBoneIndexType>& MergedBoneMap, TArray<FBoneIndexType>& BoneMapToMergedBoneMap, const TArray<FBoneIndexType>& BoneMap);

		void MergeMorphTargets(bool bForceAddAll = false);

		void UpdateMorphedClothVertices() const;
		void BakeMorphIfNeeded(const FMorphTargetLODModel& MorphLodModel, FSkeletalMeshLODRenderData& TargetLodData, const FName MorphName, const int32 LodIdx) const;

		void MergeMorphTargetImpl_Editor(bool bForceAddAll) const;
		void MergeMorphTargetImpl_Runtime(bool bForceAddAll, bool bUseMorphTools) const;

		/**
		* Generate the list of sections that need to be created along with info needed to merge sections
		* @param NewSectionArray - out array to populate
		* @param LODIdx - current LOD to process
		*/
		void GenerateNewSectionArray
		(
			TArray<FNewSectionInfo>& NewSectionArray
			, int32 LODIdx
		);

		/**
		* (Re)initialize and merge skeletal mesh info from the list of source meshes to the merge mesh
		* @return true if succeeded
		*/
		bool ProcessMergeMesh() const;

		/**
		 * Returns the number of LODs that can be supported by the meshes in 'SourceMeshList'.
		 */
		int32 CalculateLodCount(const TArray<FMagicMergeSkeletalMeshToMerge>& SourceMeshList) const;

		/**
		 * Builds a new 'RefSkeleton' from the reference skeletons in the 'SourceMeshList'.
		 */
		void BuildReferenceSkeleton(const USkeleton* SkeletonAsset);

		/**
		 * Releases any resources the 'MergeMesh' is currently holding.
		 */
		void ReleaseMergeMeshResources(int32 Slack) const;

		/**
		 * Copies and adds the 'NewSocket' to the MergeMesh's MeshOnlySocketList only if the socket does not already exist.
		 * @return 'true' if the socket is added; 'false' otherwise.
		 */
		bool AddSocket(const USkeletalMeshSocket* NewSocket, bool bIsSkeletonSocket) const;

		/**
		 * Adds only the new sockets from the 'NewSockets' array to the 'ExistingSocketList'.
		 */
		void AddSockets(const TArray<USkeletalMeshSocket*>& NewSockets, bool bAreSkeletonSockets) const;

		/**
		 * Builds a new 'SocketList' from the sockets in the 'SourceMeshList'.
		 */
		void BuildSockets() const;
};
