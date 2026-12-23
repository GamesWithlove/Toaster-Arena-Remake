// Copyright 2025 Jacob Kostenick, All rights reserved.
#pragma once

#include "CoreMinimal.h"
#include "MeshDescription.h"
#include "SceneTypes.h"
#include "UObject/Interface.h"
#include "UObject/StrongObjectPtr.h"
#include "Engine/SkeletalMesh.h"
#include "Engine/StaticMesh.h"
#include "Engine/Texture2D.h"
#include "MagicSectionMergeOptions.generated.h"


UENUM(BlueprintType, Category= "Magic Merge")
enum class EMagicMergeResolution : uint8
{
	Res_256 UMETA(DisplayName="256x256")
	, Res_512 UMETA(DisplayName="512x512")
	, Res_1024 UMETA(DisplayName="1024x1024")
	, Res_2048 UMETA(DisplayName="2048x2048")
	, Res_4096 UMETA(DisplayName="4096x4096")
	// are you crazy?
	, Res_8192 UMETA(DisplayName="8192x8192")
};


static const TMap<EMagicMergeResolution, FIntPoint> MagicMergeResolutionMap = {
	{EMagicMergeResolution::Res_256, FIntPoint(256, 256)}
	, {EMagicMergeResolution::Res_512, FIntPoint(512, 512)}
	, {EMagicMergeResolution::Res_1024, FIntPoint(1024, 1024)}
	, {EMagicMergeResolution::Res_2048, FIntPoint(2048, 2048)}
	, {EMagicMergeResolution::Res_4096, FIntPoint(4096, 4096)}
	, {EMagicMergeResolution::Res_8192, FIntPoint(8192, 8192)}
};

UENUM(BlueprintType, Category= "Magic Merge")
enum class EMagicMergeTextureType : uint8
{
	EmissiveColor = EMaterialProperty::MP_EmissiveColor
	, Opacity = EMaterialProperty::MP_Opacity
	, OpacityMask = EMaterialProperty::MP_OpacityMask
	, BaseColor = EMaterialProperty::MP_BaseColor
	, Metallic = EMaterialProperty::MP_Metallic
	, Specular = EMaterialProperty::MP_Specular
	, Roughness = EMaterialProperty::MP_Roughness
	, Anisotropy = EMaterialProperty::MP_Anisotropy
	, Normal = EMaterialProperty::MP_Normal
	, Tangent = EMaterialProperty::MP_Tangent
	, AmbientOcclusion = EMaterialProperty::MP_AmbientOcclusion
};


USTRUCT(BlueprintType, Category= "Magic Merge")
struct MAGICMERGERUNTIME_API FMagicMergeTextureArray
{
	GENERATED_BODY()

	//ORDER MATTERS
	UPROPERTY(EditAnywhere, EditFixedSize, BlueprintReadOnly, Category="Section Merging")
	TArray<TObjectPtr<UTexture2D>> Textures;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category="Section Merging")
	FString SectionName;
};

UINTERFACE(meta=( CannotImplementInterfaceInBlueprint ))
class MAGICMERGERUNTIME_API UMagicMergeMeshSectionMergeOptionsInterface : public UInterface
{
	GENERATED_BODY()
};

class MAGICMERGERUNTIME_API IMagicMergeMeshSectionMergeOptionsInterface
{
	GENERATED_BODY()

	public:
		TStrongObjectPtr<UStaticMesh> StaticMesh;
		TStrongObjectPtr<USkeletalMesh> SkeletalMesh;

	protected:
		TMap<int32, TArray<FString>> AllSectionNames;

		TArray<FString> LodIndexOptions;

		TArray<FString> GetLodIndexOptionsImpl(const TArray<FString>& CurrentSelectedLods)
		{
			TArray<FString> Ret;
#if WITH_EDITOR
			if (!LodIndexOptions.Num())
			{
				if (const USkeletalMesh* Skel = SkeletalMesh.Get())
				{
					const int32 NumLods = Skel->GetLODNum();
					for (int32 I = 0; I < NumLods; I++)
					{
						// if reduction is active, they dont need to select it since it will be auto generated after lod 0 is modified
						const bool bAllowSelection = I == 0 || !Skel->IsReductionActive(I);
						if (bAllowSelection)
						{
							LodIndexOptions.Add(FString::FromInt(I));
						}
					}
				}
				else if (const UStaticMesh* Static = StaticMesh.Get())
				{
					const int32 NumLods = Static->GetNumLODs();
					for (int32 I = 0; I < NumLods; I++)
					{
						const bool bAllowSelection = I == 0 || !Static->IsReductionActive(I);
						if (bAllowSelection)
						{
							LodIndexOptions.Add(FString::FromInt(I));
						}
					}
				}
			}


			for (const FString Option : LodIndexOptions)
			{
				if (!CurrentSelectedLods.Contains(Option))
				{
					Ret.Add(Option);
				}
			}
#endif
			return Ret;
		}


		TArray<FString> GetSectionOptionsImpl(const TArray<FString>& CurrentSelected, const int32 LodIdx, bool bAllowClothSections = false);
};


UCLASS(Abstract)
class MAGICMERGERUNTIME_API UMagicMergeSectionMergeOptionsBase : public UObject, public IMagicMergeMeshSectionMergeOptionsInterface
{
	GENERATED_BODY()

	public:
		UPROPERTY(EditAnywhere, Category="Options")
		EMagicMergeResolution TextureResolution = EMagicMergeResolution::Res_2048;

		// do the operation on a copy
		UPROPERTY(EditAnywhere, Category="Options")
		bool bDuplicateMesh = true;

		TArray<FString> GetAllMaterialSelectionOptions(int32 LodIdx, const bool bAllowCloth = false)
		{
			return GetSectionOptionsImpl({}, LodIdx, bAllowCloth);
		}


		// ONLY pass either a skeletal mesh or static mesh. not both
		UFUNCTION(BlueprintCallable, Category="Section Merging")
		void SetMesh(USkeletalMesh* InSkeletalMesh = nullptr, UStaticMesh* InStaticMesh = nullptr)
		{
			if (InSkeletalMesh)
			{
				this->SkeletalMesh = TStrongObjectPtr<USkeletalMesh>(InSkeletalMesh);
			}
			else if (InStaticMesh)
			{
				this->StaticMesh = TStrongObjectPtr<UStaticMesh>(InStaticMesh);
			}
		}
};

UCLASS(Category= "Magic Merge", AutoExpandCategories=("Section Merging", "Options"))
class MAGICMERGERUNTIME_API UMagicMergeMeshSectionMergeOptions_Textures : public UMagicMergeSectionMergeOptionsBase
{
	GENERATED_BODY()

	public:
		UFUNCTION()


		TArray<FString> GetLodIndexOptions()
		{
			TArray<FString> Current;
			this->LodMergeConfigs.GenerateKeyArray(Current);
			return GetLodIndexOptionsImpl(Current);
		}

		TArray<FString> GetAvailableMaterialSelectionOptions(int32 LodIdx);

		UPROPERTY(EditAnywhere, BlueprintReadWrite, Instanced, Category="Section Merging", meta=(GetOptions="GetLodIndexOptions", NoResetToDefault))
		TMap<FString,  TObjectPtr<class UMagicMergeTextureBinsLodMergeConfig>> LodMergeConfigs;
};

UCLASS(BlueprintType, Blueprintable, Category= "Magic Merge", AutoExpandCategories=("Section Merging", "Options"))
class MAGICMERGERUNTIME_API UMagicMergeMeshSectionMergeOptions_BakedMaterials : public UMagicMergeSectionMergeOptionsBase
{
	GENERATED_BODY()

	public:

		UFUNCTION(BlueprintCallable, Category="Section Merging")
		TArray<FString> GetAvailableMaterialSelectionOptions(int32 LodIdx);

		UFUNCTION()
		TArray<FString> GetLodIndexOptions()
		{
			TArray<FString> Current;
			this->LodMergeConfigs.GenerateKeyArray(Current);
			return GetLodIndexOptionsImpl(Current);
		}

		UPROPERTY(EditAnywhere, BlueprintReadWrite, Instanced, Category="Section Merging", meta=(GetOptions="GetLodIndexOptions", NoResetToDefault))
		TMap<FString, TObjectPtr<class UMagicMergeBakedMaterialsLodMergeConfig>> LodMergeConfigs;

		// change this to only the textures your materials need
		UPROPERTY(EditAnywhere, BlueprintReadWrite, EditFixedSize, Category="Section Merging")
		TMap<EMagicMergeTextureType, bool> TexturesToGenerate = {
			{EMagicMergeTextureType::BaseColor, true}
			, {EMagicMergeTextureType::Metallic, true}
			, {EMagicMergeTextureType::Specular, true}
			, {EMagicMergeTextureType::Roughness, true}
			, {EMagicMergeTextureType::Opacity, true}
			, {EMagicMergeTextureType::OpacityMask, true}
			, {EMagicMergeTextureType::Normal, true}
			, {EMagicMergeTextureType::EmissiveColor, false}
			, {EMagicMergeTextureType::Anisotropy, false}
			, {EMagicMergeTextureType::Tangent, false}
			, {EMagicMergeTextureType::AmbientOcclusion, true}
		};

		/**
		 * Experimental: if true it will (attempt to) generate square texture bins that maintains the original UV layout of each section. (recommended for things like hair cards that have overlapping UVs)
		 * If false, a new UV map will be generated that attemps to optimize the UVs.
		 * if set to true its recommended to merge at least 4 sections so that the texture space is optimized
		 */
		UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Section Merging")
		bool bMaintainOriginalUVLayouts = false;

		// Remove all material slots that are not currently being used by a section after the merge
		UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Section Merging")
		bool bRemoveAllUnusedMaterials = true;

		// if set to true, will try tro replace solid color textures with constants where application
		UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Section Merging")
		bool bReplaceConstantTextures = false;
};

UCLASS(Abstract)
class MAGICMERGERUNTIME_API UMagicMergeLodConfigBase : public UObject
{
	GENERATED_BODY()

	public:
		UPROPERTY(BlueprintReadWrite, Category="Section Config")
		int32 LodIdx = -1;

		TArray<FString> GetMaterialSectionOptionsForLod(bool bAll = false) const
		{
			TArray<FString> Ret;
			if (LodIdx > -1)
			{
				if (UMagicMergeMeshSectionMergeOptions_BakedMaterials* BakedMaterialsOwner = Cast<UMagicMergeMeshSectionMergeOptions_BakedMaterials>(this->GetOuter()))
				{
					Ret = bAll ? BakedMaterialsOwner->GetAllMaterialSelectionOptions(LodIdx) : BakedMaterialsOwner->GetAvailableMaterialSelectionOptions(this->LodIdx);
				}
				else if (UMagicMergeMeshSectionMergeOptions_Textures* TextureBinsOwner = Cast<UMagicMergeMeshSectionMergeOptions_Textures>(this->GetOuter()))
				{
					Ret = bAll ? TextureBinsOwner->GetAllMaterialSelectionOptions(LodIdx) : TextureBinsOwner->GetAvailableMaterialSelectionOptions(this->LodIdx);
				}
			}
			return Ret;
		}
};

UCLASS(BlueprintType, Blueprintable, Category= "Section Merging", DisplayName="Merge Config", EditInlineNew, AutoExpandCategories=("Section Config", "Options"))
class MAGICMERGERUNTIME_API UMagicMergeBakedMaterialsLodMergeConfig : public UMagicMergeLodConfigBase
{
	GENERATED_BODY()

	public:
		UFUNCTION()
		TArray<FString> GetMaterialSectionOptions() const
		{
			return GetMaterialSectionOptionsForLod(false);
		}

		// Optional. Set to true to use a custom texture resolution for output textures for this lod
		UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Section Config")
		bool bUseCustomResolution;

		// Optional. Use a custom texture resolution for output textures for this lod
		UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Section Config", meta=(EditCondition="bUseCustomResolution", EditConditionHides))
		EMagicMergeResolution CustomResolutionOverride = EMagicMergeResolution::Res_2048;

		// Sections to merge together for this lod
		UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Section Config", meta=(EditCondition="LodIdx >= 0", GetOptions="GetMaterialSectionOptions"))
		TArray<FString> Sections;
};

UCLASS(BlueprintType, Blueprintable, Category= "Section Merging", DisplayName="Merge Config", EditInlineNew, AutoExpandCategories=("Section Config", "Options"))
class MAGICMERGERUNTIME_API UMagicMergeTextureBinsLodMergeConfig : public UMagicMergeLodConfigBase
{
	GENERATED_BODY()

	public:
		UFUNCTION()
		TArray<FString> GetMaterialSectionOptions() const
		{
			return GetMaterialSectionOptionsForLod(false);
		}

		// Sections to merge together for this lod
		UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Section Config", EditFixedSize, meta=(EditCondition="LodIdx >= 0", EditFixedOrder))
		TArray<FMagicMergeTextureArray> Sections;
};


UCLASS(BlueprintType, Blueprintable, Category= "Magic Merge", AutoExpandCategories=("Options"), AutoCollapseCategories=("Debug"))
class MAGICMERGERUNTIME_API UMagicMergeUDIMBakeOptions : public UMagicMergeSectionMergeOptionsBase
{
	GENERATED_BODY()

	public:
		UFUNCTION()
		TArray<FString> GetMaterialSlotOptions()
		{
			return this->GetSectionOptionsImpl({this->TargetSection}, 0, true);
		}

		TArray<FString> GetALLMaterialSlotOptions()
		{
			return this->GetSectionOptionsImpl({}, 0, true);
		}

		UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Options", meta=(GetOptions="GetMaterialSlotOptions", NoResetToDefault))
		FString TargetSection;

		// Optional material override to bake, if empty it will use whatever is already in the selected material slot
		UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Options")
		TObjectPtr<UMaterialInterface> MaterialOverride = nullptr;

		// how many UDIM tiles are there to bake? more than 1 is required
		UPROPERTY(EditAnywhere, BlueprintReadWrite, DisplayName="Num UDIM Tiles", Category="Options", meta=(ClampMin=2, UIMin=2))
		int32 NumUDIMTiles = 2;

		// change this to only the textures your materials need
		UPROPERTY(EditAnywhere, BlueprintReadWrite, EditFixedSize, Category="Options")
		TMap<EMagicMergeTextureType, bool> TexturesToGenerate = {
			{EMagicMergeTextureType::BaseColor, true}
			, {EMagicMergeTextureType::Metallic, true}
			, {EMagicMergeTextureType::Specular, true}
			, {EMagicMergeTextureType::Roughness, true}
			, {EMagicMergeTextureType::Opacity, true}
			, {EMagicMergeTextureType::OpacityMask, true}
			, {EMagicMergeTextureType::Normal, true}
			, {EMagicMergeTextureType::EmissiveColor, false}
			, {EMagicMergeTextureType::Anisotropy, false}
			, {EMagicMergeTextureType::Tangent, false}
			, {EMagicMergeTextureType::AmbientOcclusion, true}
		};

		// save intermediate textures for debugging
		UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Debug")
		bool bSaveIntermediateTextures = false;

		UPROPERTY()
		FString MeshPathName;
		UPROPERTY()
		FString MeshName;
		UPROPERTY()
		TObjectPtr<UMaterialInterface> MaterialToBake;
		UPROPERTY()
		int32 TargetSectionIndex;
		UPROPERTY()
		FIntPoint OutputSize;
		UPROPERTY()
		TArray<TObjectPtr<UTexture>> UsedTextures;

		FMeshDescription MeshDesc;
};
