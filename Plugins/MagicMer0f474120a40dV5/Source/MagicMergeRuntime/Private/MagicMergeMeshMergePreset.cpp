// Copyright 2025 Jacob Kostenick, All rights reserved.

#include "MagicMergeMeshMergePreset.h"

#include "MagicMergeMorphData.h"


#if WITH_EDITOR
#include "AssetRegistry/AssetRegistryModule.h"
#include "IContentBrowserSingleton.h"
#include "ContentBrowserModule.h"
#include "ObjectTools.h"
#include "AssetToolsModule.h"
#endif

#if WITH_EDITOR
UMagicMergeMeshMergePreset* UMagicMergeMeshMergePreset::CreateAssetFromMeshes(const TArray<USkeletalMesh*>& Meshes, const bool bCreateMorphData, const FString& PresetAssetName)
{
	if (!Meshes.Num() || !Meshes[0])
	{
		return nullptr;
	}

	FString BaseName = "MagicMergePreset";
	if (!PresetAssetName.IsEmpty())
	{
		FString CleanName = ObjectTools::SanitizeObjectName(PresetAssetName);
		FText Reason;
		if(!CleanName.IsEmpty() && FName(*CleanName).IsValidObjectName(Reason))
		{
			BaseName = CleanName;
		}
	}

	const FString PackagePath = FPaths::GetPath(Meshes[0]->GetPathName()) + "/" + BaseName;

	const FAssetToolsModule& AssetToolsModule = FModuleManager::GetModuleChecked<FAssetToolsModule>("AssetTools");

	FString SaveName;
	FString PackageNameStr;
	AssetToolsModule.Get().CreateUniqueAssetName(PackagePath, TEXT(""), PackageNameStr /*out*/, SaveName /*out*/);

	UPackage* Package = CreatePackage(*PackageNameStr);
	UMagicMergeMeshMergePreset* Data = NewObject<UMagicMergeMeshMergePreset>
	(
		Package
		, UMagicMergeMeshMergePreset::StaticClass()
		, *SaveName
		, EObjectFlags::RF_Public | EObjectFlags::RF_Standalone
	);

	check(Data);

	for (USkeletalMesh* Mesh : Meshes)
	{
		UMagicMergeMorphData* MorphData = nullptr;
		if (bCreateMorphData)
		{
			MorphData = UMagicMergeMorphData::CreateAssetFromMesh(Mesh);
		}
		Data->Params.MeshesToMerge.Add(FMagicMergeSkeletalMeshToMerge(Mesh, MorphData, nullptr));
	}

	FAssetRegistryModule::AssetCreated(Data);

	Data->GetOutermost()->MarkPackageDirty();
	const FContentBrowserModule& ContentBrowserModule = FModuleManager::LoadModuleChecked<FContentBrowserModule>("ContentBrowser");
	TArray<UObject*> Highlight;
	Highlight.Add(Data);
	ContentBrowserModule.Get().SyncBrowserToAssets(Highlight);

	return Data;
}
#endif
