// Copyright 2025 Jacob Kostenick, All rights reserved.

#pragma once
#if WITH_EDITOR && WITH_EDITORONLY_DATA

#include "CoreMinimal.h"
#include "AssetToolsModule.h"
#include "Engine/StaticMesh.h"
#include "IMeshMergeUtilities.h"
#include "SceneTypes.h"
#include "StaticMeshComponentAdapter.h"
#include "MaterialShared.h"
#include "Engine/MeshMerging.h"
#include "MeshMergeDataTracker.h"
#include "MagicSectionMergeOptions.h"
#include "StaticMeshOperations.h"
#include "SkeletalMeshAttributes.h"
#include "Engine/SkinnedAssetCommon.h"
#include "Exporters/FbxExportOption.h"
#include "Materials/MaterialInstanceConstant.h"

DECLARE_LOG_CATEGORY_EXTERN(LogMagicSectionMerge, Log, All);

struct FMeshLODKey;
typedef TPair<uint32, uint32> MaterialRemapPair;

class FCustomMeshMergeDataTracker : public FMeshMergeDataTracker
{
	public:
		virtual ~FCustomMeshMergeDataTracker()
		{
		}

		void ResetSectionRemappings()
		{
			UniqueSectionIndexPerLOD.Empty();
			UniqueSectionToMeshLOD.Empty();
		}

		virtual void AddSectionRemapping(int32 MeshIndex, int32 LODIndex, int32 OriginalIndex, int32 UniqueIndex)
		{
			return FMeshMergeDataTracker::AddSectionRemapping(MeshIndex, LODIndex, OriginalIndex, UniqueIndex);
		}

		virtual int32 AddSection(const FSectionInfo& SectionInfo)
		{
			// overriding this cuz i only want to merge stuff that has been explicitly selected to be merged
			return UniqueSections.Add(SectionInfo);
			// return FMeshMergeDataTracker::AddSection(SectionInfo);
		}

		TArray<FName> GetPossibleSlotNamesForMaterial(UMaterialInterface* MaterialInterface) const
		{
			TArray<FName> Ret;
			for (const FSectionInfo& Sec : UniqueSections)
			{
				if (Sec.Material == MaterialInterface)
				{
					Ret.Add(Sec.MaterialSlotName);
				}
			}

			if (!Ret.Num())
			{
				Ret.Add(this->GetMaterialSlotName(MaterialInterface));
			}
			return Ret;
		}

		virtual FMeshDescription& AddAndRetrieveRawMesh(int32 MeshIndex, int32 LODIndex, const UStaticMesh* InMesh)
		{
			return FMeshMergeDataTracker::AddAndRetrieveRawMesh(MeshIndex, LODIndex, const_cast<UStaticMesh*>(InMesh));
		}

		FMeshDescription& AddAndRetrieveRawMesh_Skeletal(int32 MeshIndex, int32 LODIndex, const USkeletalMesh* InMesh)
		{
			checkf(!RawMeshLODs.Contains(FMeshLODKey(MeshIndex, LODIndex, nullptr)), TEXT("Raw Mesh already added for this key"));
			FMeshDescription& MeshDescription = RawMeshLODs.Add(FMeshLODKey(MeshIndex, LODIndex, nullptr));
			FSkeletalMeshAttributes(MeshDescription).Register();
			return MeshDescription;
		}
};


class FConstSkeletalMeshAdapter : public IMaterialBakingAdapter
{
	public:
		FConstSkeletalMeshAdapter(const USkeletalMesh* InSkeletalMesh);

		/** Begin IMaterialBakingAdapter overrides */
		virtual int32 GetNumberOfLODs() const override;
		virtual void RetrieveRawMeshData(int32 LODIndex, FMeshDescription& InOutRawMesh, bool bPropogateMeshData) const override;
		virtual void RetrieveMeshSections(int32 LODIndex, TArray<FSectionInfo>& InOutSectionInfo) const override;
		virtual TArray<int32> GetSectionsToOmitFromLod(int32 LODIndex) const;
		virtual int32 GetMaterialIndex(int32 LODIndex, int32 SectionIndex) const override;


		virtual void ApplySettings(int32 LODIndex, FMeshData& InOutMeshData) const override
		{
		}

		virtual UPackage* GetOuter() const override;
		virtual FString GetBaseName() const override;
		virtual FName GetMaterialSlotName(int32 MaterialIndex) const override;
		virtual FName GetImportedMaterialSlotName(int32 MaterialIndex) const override;
		virtual void SetMaterial(int32 MaterialIndex, UMaterialInterface* Material) override;
		virtual void RemapMaterialIndex(int32 LODIndex, int32 SectionIndex, int32 NewMaterialIndex) override;
		virtual int32 AddMaterial(UMaterialInterface* Material) override;
		virtual int32 AddMaterial(UMaterialInterface* Material, const FName& SlotName, const FName& ImportedSlotName) override;
		virtual void UpdateUVChannelData() override;
		virtual bool IsAsset() const override;
		virtual int32 LightmapUVIndex() const override;
		virtual FBoxSphereBounds GetBounds() const override;
		/** End IMaterialBakingAdapter overrides */

	protected:
		const USkeletalMesh* SkeletalMesh;
		int32 NumLODs;
};

class FConstStaticMeshAdapter : public IMaterialBakingAdapter
{
	public:
		FConstStaticMeshAdapter(const UStaticMesh* InStaticMesh);

		/** Begin IMaterialBakingAdapter overrides */
		virtual int32 GetNumberOfLODs() const override;
		virtual void RetrieveRawMeshData(int32 LODIndex, FMeshDescription& InOutRawMesh, bool bPropogateMeshData) const override;
		virtual void RetrieveMeshSections(int32 LODIndex, TArray<FSectionInfo>& InOutSectionInfo) const override;
		virtual int32 GetMaterialIndex(int32 LODIndex, int32 SectionIndex) const override;
		virtual void ApplySettings(int32 LODIndex, FMeshData& InOutMeshData) const override;
		virtual UPackage* GetOuter() const override;
		virtual FString GetBaseName() const override;
		virtual FName GetMaterialSlotName(int32 MaterialIndex) const override;
		virtual FName GetImportedMaterialSlotName(int32 MaterialIndex) const override;
		virtual void SetMaterial(int32 MaterialIndex, UMaterialInterface* Material) override;
		virtual void RemapMaterialIndex(int32 LODIndex, int32 SectionIndex, int32 NewMaterialIndex) override;
		virtual int32 AddMaterial(UMaterialInterface* Material) override;
		virtual int32 AddMaterial(UMaterialInterface* Material, const FName& SlotName, const FName& ImportedSlotName) override;
		virtual void UpdateUVChannelData() override;
		virtual bool IsAsset() const override;
		virtual int32 LightmapUVIndex() const override;
		virtual FBoxSphereBounds GetBounds() const override;
		/** End IMaterialBakingAdapter overrides */

	protected:
		const UStaticMesh* StaticMesh;
		int32 NumLODs;
};

struct FSectionToMergeInfo
{
	TSet<int32> SectionsToMerge;
	// sections that should be removed from the mesh (via GenerateUpToLodIdx)...
	TArray<int32> SectionsToOmitForLod;
	int32 LodIdx;
	TArray<FString> AllSectionNamesInLod;
	TArray<UMaterialInterface*> UniqueMaterials;
	TMap<UMaterialInterface*, UMaterialInterface*> CollapsedMaterialMap;
	FCustomMeshMergeDataTracker DataTracker;
	IMaterialBakingAdapter* Adapter;
	TArray<UMaterialInterface*> LODMaterialsToKeep;
	TArray<UMaterialInterface*> MaterialsBeingMerged;
	TMap<int32, TMap<int32, UMaterialInterface*>> SectionToMaterialBackupPerLOD;
	TMap<int32, UClothingAssetBase*> OldSectionToClothAsset;

	// if this lod is auto generated, what lod is it based on? (the Base LOD parameter in reduction settings), if not auto generated lod this should be -1
	int32 GeneratedFromIndex;

	// only for texture binning version
	TMap<int32, TArray<UTexture2D*>> SectionsAndTextures;
};

class MAGICMERGERUNTIME_API FMagicMeshSectionMergerLibrary
{
	public:
		friend class UMagicMergeBPLibrary;

	private:
		struct FLodMergeResult
		{
			TMap<int32, UMaterialInterface*> FinalSectionIdxToMaterialForLod;
			int32 LodIdx;
			UMaterialInterface* BakedMaterialForLOD;
			TMap<int32, int32> OldSectionIndexToNewSectionIndex;
			TMap<int32, int32> NewSectionIndexToOldSectionIndex;
		};

	public:
		static FSkeletalMeshImportData LoadImportData
		(
			const USkeletalMesh* Mesh
			, const int32 LodIdx
		);
		static void SaveImportData(USkeletalMesh* Mesh, const int32 LODIndex, FSkeletalMeshImportData& InMesh);
		static bool CanMeshBeMerged(const USkeletalMesh* Mesh);
		static void FixImportedSlotNames(USkeletalMesh* Mesh);
		static void FixImportedSlotNames(UStaticMesh* Mesh);
		static bool CanMeshBeMerged(const UStaticMesh* Mesh);

		static TArray<FString> GetSectionNames(const UStreamableRenderAsset* Mesh, const int32 LodIdx, bool bAllowClothSections);
		static TMap<int32, UMaterialInterface*> GetAllMaterialsUsedbyLOD(const UStreamableRenderAsset* Mesh, const int32 LodIdx);

		template <typename TMesh>
		static void MergeSections_TextureBins
		(
			TMesh* InMesh
			, FMeshMergingSettings& InSettings
			, const TMap<FString, TObjectPtr<UMagicMergeTextureBinsLodMergeConfig>>& LodMergeConfigs
			, const EMagicMergeResolution DefaultTextureResolution
			, const bool bRemoveAllUnusedMaterials
		)
		{
			static_assert(std::is_same_v<TMesh, UStaticMesh> || std::is_same_v<TMesh, USkeletalMesh>, "invalid InMesh type");
			return MergeSections_TextureBins(CastChecked<UStreamableRenderAsset>(InMesh), InSettings, LodMergeConfigs, DefaultTextureResolution, bRemoveAllUnusedMaterials);
		}

		template <typename TMesh>
		static void MergeSections_BakedMaterials
		(
			TMesh* InMesh
			, FMeshMergingSettings& InSettings
			, const TMap<FString, TObjectPtr<UMagicMergeBakedMaterialsLodMergeConfig>>& LodMergeConfigs
			, const bool bMaintainOriginalUVLayouts
			, const TMap<EMagicMergeTextureType, bool>& TexturesToExport
			, const bool bRemoveAllUnusedMaterials
			, const EMagicMergeResolution DefaultTextureResolution
			, const bool bReplaceContantTextures
		)
		{
			static_assert(std::is_same_v<TMesh, UStaticMesh> || std::is_same_v<TMesh, USkeletalMesh>, "invalid InMesh type");
			return MergeSections_BakedMaterials(CastChecked<UStreamableRenderAsset>(InMesh), InSettings, LodMergeConfigs, bMaintainOriginalUVLayouts, TexturesToExport, bRemoveAllUnusedMaterials, DefaultTextureResolution, bReplaceContantTextures);
		}

		static void MergeIdenticalMaterialSlots(USkeletalMesh* Mesh);
		static void MergeIdenticalMaterialSlots(UStaticMesh* Mesh);

	protected:
		static TMap<EMagicMergeTextureType, UTexture2D*> BakeUDIMSection_Impl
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
		);

		static EMaterialShadingModel TryDetermineBestShadingModel(const FSectionToMergeInfo& Info);
		static EBlendMode TryDetermineBestBlendMode(const FSectionToMergeInfo& Info);

		static void MergeSections_BakedMaterials
		(
			UStreamableRenderAsset* Mesh
			, FMeshMergingSettings& InSettings
			, const TMap<FString, TObjectPtr<UMagicMergeBakedMaterialsLodMergeConfig>>& LodMergeConfigs
			, const bool bMaintainOriginalUVLayouts
			, const TMap<EMagicMergeTextureType, bool>& TexturesToExport
			, const bool bRemoveAllUnusedMaterials
			, const EMagicMergeResolution DefaultTextureResolution
			, const bool bReplaceContantTextures
		);

		static void MergeSections_TextureBins
		(
			UStreamableRenderAsset* InMesh
			, FMeshMergingSettings& InSettings
			, const TMap<FString, TObjectPtr<UMagicMergeTextureBinsLodMergeConfig>>& LodMergeConfigs
			, const EMagicMergeResolution DefaultTextureResolution
			, const bool bRemoveAllUnusedMaterials
		);

		static FLodMergeResult MergeSections_TextureBins_Impl
		(
			UStreamableRenderAsset* InMesh
			, const FMeshMergingSettings& InSettings
			, FSectionToMergeInfo& Info
			, const int32 LodIdx
			, TArray<UObject*>& AssetsToSync
		);

		static FLodMergeResult MergeSections_BakedMaterials_Impl
		(
			UStreamableRenderAsset* Mesh
			, const FMeshMergingSettings& InSettings
			, FSectionToMergeInfo& Info
			, const bool bMaintainOriginalUVLayouts
			, const TMap<EMagicMergeTextureType, bool>& TexturesToExport
			, const int32 LodIdx
			, const bool bReplaceContantTextures
			, TArray<UObject*>& AssetsToSync
		);


		/** Creates a proxy material instance at givne path and name */
		static UMaterialInstanceConstant* CreateProxyMaterial
		(
			const FString& MergedAssetPackageName
			, const FMeshMergingSettings& InSettings
			, const FFlattenMaterial& OutMaterial
			, TArray<UObject*>& OutAssetsToSync
			, FMaterialUpdateContext* InMaterialUpdateContext
			, const FString& MeshPathName
			, const int32 LodIdx
		);
		/** Merges flattened material into binned textures */
		static void FlattenBinnedMaterials
		(
			TArray<struct FFlattenMaterial>& InMaterialList
			, const TArray<FBox2D>& InMaterialBoxes
			, int32 InGutter
			, bool bCopyOnlyMaskedPixels
			, FFlattenMaterial& OutMergedMaterial
			, TArray<FUVOffsetScalePair>& OutUVTransforms
		);
		static void FlattenAndSaveTextures
		(
			const TMap<int32, TArray<UTexture2D*>>& Textures
			, const TMap<int32, FBox2D>& InSectionBoxes
			, int32 InGutter
			, bool bCopyOnlyMaskedPixels
			, const FIntPoint& OutTextureSize
			, const FString& PathName
			, TMap<int32, FUVOffsetScalePair>& OutUVTransformsPerSection
		);

		static void MergeFlattenedMaterials(TArray<struct FFlattenMaterial>& InMaterialList, int32 InGutter, FFlattenMaterial& OutMergedMaterial, TArray<FUVOffsetScalePair>& OutUVTransforms);

		template <bool bSkeletal>
		static void CreateMergedMaterial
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
		);

		template <bool bSkeletal>
		static void RemapPolygonGroupsImpl
		(
			FCustomMeshMergeDataTracker& InDataTracker
			, const TSet<int32>& SectionsToMerge
			, const PolygonGroupMap& InRemapPolygonGroups
			, const int32 LodIdx
			, FMeshDescription& OutMergedRawMesh
		);

		static void UpdateFinalMaterials
		(
			UStreamableRenderAsset* Mesh
			, const TArray<UMaterialInterface*>& UniqueMaterials
			, const FCustomMeshMergeDataTracker& DataTracker
			, const TArray<UMaterialInterface*>& LodMaterialsToKeep
			, const TMap<int32, TMap<int32, UMaterialInterface*>>& SectionToMaterialBackupPerLOD
			, const int32 ForLodIdx
			, const int32 GeneratedFromLod
		);

		static void CommitStaticMeshLOD
		(
			UStaticMesh* TargetMesh
			, const FCustomMeshMergeDataTracker& DataTracker
			, const FMeshDescription& MergedRawMesh
			, const FMeshMergingSettings& InSettings
			, const TArray<UMaterialInterface*>& UniqueMaterials
			, const int32 LodIdx
			, FMeshSectionInfoMap& OutStaticMeshSectionInfoMapForLod
		);

		static void CommitSkeletalMeshLOD
		(
			USkeletalMesh* TargetMesh
			, const FCustomMeshMergeDataTracker& DataTracker
			, const FMeshDescription& MergedRawMesh
			, const FMeshMergingSettings& InSettings
			, const TArray<UMaterialInterface*>& UniqueMaterials
			, const int32 LodIdx
			, const FSkeletalMeshImportData& LODBackupImportData
			, FMeshSectionInfoMap& OutStaticMeshSectionInfoMapForLod
		);

		/** Flattens out emissive scale across all flatten material instances */
		static float FlattenEmissivescale(TArray<struct FFlattenMaterial>& InMaterialList);
		/** Populates material options object from legacy material proxy settings  */
		static UMaterialOptions* PopulateMaterialOptions(const FMaterialProxySettings& MaterialSettings);
		/** Populates a single property entry with correct material baking settings */
		static void PopulatePropertyEntry(const FMaterialProxySettings& MaterialSettings, EMaterialProperty MaterialProperty, struct FPropertyEntry& InOutPropertyEntry);
		/** Copies part (box) from a texture to another texture */
		static void CopyTextureRect(const FColor* Src, const FIntPoint& SrcSize, FColor* Dst, const FIntPoint& DstSize, const FIntPoint& DstPos, bool bCopyOnlyMaskedPixels = false);
		/** Sets a part (box) on a texture to ColorValue */
		static void SetTextureRect(const FColor& ColorValue, const FIntPoint& SrcSize, FColor* Dst, const FIntPoint& DstSize, const FIntPoint& DstPos);
		/** Conditionally resizes the source data into OutImage */
		static FIntPoint ConditionalImageResize(const FIntPoint& SrcSize, const FIntPoint& DesiredSize, TArray<FColor>& InOutImage, bool bLinearSpace);

		/** Transfer bake output structure data to flatten material format.
		  * @warning This is a destructive operation for InOutBakeOutputs
		  */
		static void TransferOutputToFlatMaterials(const TArray<FMaterialData>& InMaterialData, TArray<FBakeOutput>& InOutBakeOutputs, TArray<FFlattenMaterial>& OutFlattenedMaterials);

		static TextureCompressionSettings GetCompressionSetting(EMaterialProperty Prop);
		/** Converts material property enum value to flatten material property */
		static EFlattenMaterialProperties ToFlattenProperty(EMaterialProperty MaterialProperty);
		static EMaterialProperty ToMaterialProperty(EFlattenMaterialProperties FlattenProperty);

		static PolygonGroupMap GetPolygonRemapMap(UStaticMesh* Mesh, FCustomMeshMergeDataTracker& DataTracker, int32 LodIdx)
		{
			const FMeshLODKey Key(0, LodIdx, Mesh);
			TArray<SectionRemapPair> Mappings;
			DataTracker.GetMappingsForMeshLOD(Key, Mappings);
			PolygonGroupMap RemapPolygonGroups;
			for (const SectionRemapPair& Map : Mappings)
			{
				RemapPolygonGroups.Add(FPolygonGroupID(Map.Key), FPolygonGroupID(Map.Value));
			}
			return RemapPolygonGroups;
		}
};
#endif
