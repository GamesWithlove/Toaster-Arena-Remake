#pragma once
#include "CoreMinimal.h"
DECLARE_LOG_CATEGORY_EXTERN(LogMagicMergeBPLibrary, Log, All);

#if WITH_EDITORONLY_DATA && WITH_EDITOR
#include "AssetToolsModule.h"
#endif
#include "Engine/EngineTypes.h"
#include "ReferenceSkeleton.h"
#include "Components.h"
#include "MagicSectionMergeOptions.h"
#include "MagicSkeletalMerger.h"
#include "RenderResource.h"
#include "Animation/MorphTarget.h"
#include "Kismet/BlueprintFunctionLibrary.h"
#include "MagicMergeBPLibrary.generated.h"


UCLASS(Blueprintable, BlueprintType, AutoExpandCategories=("Merge Params","Magic Merge"), Category="Magic Merge")
class MAGICMERGERUNTIME_API UMagicMeshMergeOptions : public UObject
{
	GENERATED_BODY()

	public:
		UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Merge Params")
		FMagicMeshMergeParams Options;
};

UCLASS()
class MAGICMERGERUNTIME_API UMagicMergeBPLibrary : public UBlueprintFunctionLibrary
{
	GENERATED_BODY()

	public:
		// this will do nothing in a packaged game. Editor only
		UFUNCTION(BlueprintCallable, Category="Magic Merge", DisplayName="Magic Merge - Merge Sections - Baked Materials - EDITOR ONLY")
		static UObject* MergeSections_BakedMaterials(const UMagicMergeMeshSectionMergeOptions_BakedMaterials* Options);

		// this will do nothing in a packaged game. Editor only
		UFUNCTION(BlueprintCallable, Category="Magic Merge", DisplayName="Magic Merge - Merge Identical Sections - EDITOR ONLY")
		static UStreamableRenderAsset* MergeIdenticalSections(UStreamableRenderAsset* MeshToMerge, bool bMakeCopy = false);

		// this will do nothing in a packaged game. Editor only
		UFUNCTION(BlueprintCallable, Category="Magic Merge", DisplayName="Magic Merge - Bake UDIM - EDITOR ONLY")
		static TMap<EMagicMergeTextureType, UTexture2D*> BakeUDIMSection(UMagicMergeUDIMBakeOptions* Options);

		UFUNCTION(BlueprintCallable, Category = "Magic Merge", DisplayName="Merge Skeletal Meshes - Runtime", meta = (UnsafeDuringActorConstruction = "true"))
		static USkeletalMesh* MergeSkeletalMeshes_Runtime(const FMagicMeshMergeParams& Params);

		/*UFUNCTION(BlueprintCallable, Category = "Magic Merge")
		static void UpdatePerPolyCollision(USkeletalMeshComponent* SkeletalMeshComponent);*/

		static USkeletalMesh* MergeMeshes_Impl
		(
			FMagicMeshMergeParams& Params
			, USkeletalMesh* BaseMesh = nullptr
			, bool bFromEditorVersion = false
		);

		// this will do nothing in a packaged game. Editor only
		UFUNCTION(BlueprintCallable, Category= "Magic Merge", DisplayName="Merge Skeletal Meshes - EDITOR ONLY", meta = (UnsafeDuringActorConstruction = "true"))
		static USkeletalMesh* MergeSkeletalMeshes_EditorOnly(const FMagicMeshMergeParams& Params);

		UFUNCTION(BlueprintCallable, Category= "Magic Merge", DisplayName="Remove Curves By Name - EDITOR ONLY", meta = (UnsafeDuringActorConstruction = "true"))
		static void RemoveCurvesByName(USkeleton* Skeleton, FString NameContains);

		/**
			  Merges physics assets into a single physics asset.
			  earlier assets in the array will take precedence over later ones if there are constraint conflicts
			  BaseAsset is optional
			  @param BoneBodiesToOmit OPTIONAL list of bones to omit from the generated merged physics asset, it will omit all bodies and constraints associated with the bone name
		*/
		UFUNCTION(BlueprintCallable, Category = "Magic Merge", meta=(AutoCreateRefTerm="BoneBodiesToOmit"))
		static UPhysicsAsset* MergePhysicsAssets
		(
			const TArray<UPhysicsAsset*>& PhysicsAssets
			, const TArray<FName>& BoneBodiesToOmit
			, UPhysicsAsset* BaseAsset = nullptr
		);


#if WITH_EDITORONLY_DATA && WITH_EDITOR
		template <typename ObjectType>
		static ObjectType* DuplicateAsset
		(
			ObjectType* DuplicateMe
			, FString Suffix = "_MagicMerge"
		)
		{
			FString DontCare;
			return DuplicateAsset(DuplicateMe, DontCare, "", Suffix);
		}

		template <typename ObjectType>
		static ObjectType* DuplicateAsset
		(
			ObjectType* DuplicateMe
			, FString& OutSavedPackageName
			, FString SuppliedPath = ""
			, FString Suffix = "_MagicMerge"
		)
		{
			FString PathToSaveTo;
			if (SuppliedPath == "")
			{
				const FString ExistingPath = DuplicateMe->GetOutermost()->GetPathName();
				PathToSaveTo = FPaths::GetPath(ExistingPath);
			}
			else
			{
				PathToSaveTo = SuppliedPath;
			}

			// the suppliedpath could be disgusting, need to fix it up
			const FString PackagePathDontUse = PathToSaveTo + (PathToSaveTo.EndsWith("/") ? "" : "/") + FPaths::GetBaseFilename(DuplicateMe->GetOutermost()->GetName());
			FString FixedPackageName;
			FString FailReason;
			FPackageName::TryConvertFilenameToLongPackageName(PackagePathDontUse, FixedPackageName, &FailReason);

			FString SaveName;
			FString PackageNameStr;
			// generate a unique default name for the duplicated asset
			static FName AssetToolsModuleName = FName("AssetTools");
			const FAssetToolsModule& AssetToolsModule = FModuleManager::GetModuleChecked<FAssetToolsModule>(AssetToolsModuleName);
			AssetToolsModule.Get().CreateUniqueAssetName(FixedPackageName, Suffix, PackageNameStr /*out*/, SaveName /*out*/);

			//do the duplicate
			FString PackagePath = FPaths::GetPath(PackageNameStr);
			if (UObject* Duplicated = AssetToolsModule.Get().DuplicateAsset(SaveName, PackagePath, DuplicateMe))
			{
				Duplicated->GetOutermost()->MarkPackageDirty();
				OutSavedPackageName = PackageNameStr;
				return Cast<ObjectType>(Duplicated);
			}
			else
			{
				return nullptr;
			}
		}
#endif

		static void PrintOnScreenMessage(const FString& Message, ELogVerbosity::Type Verbosity, bool bShowMessageDialog = false);

	protected:
		static USkeletalMesh* MergeMeshes_Editor
		(
			const FMagicMeshMergeParams& Params
			, const FString& PackagePath
			, const FString& AssetName
		);
};
