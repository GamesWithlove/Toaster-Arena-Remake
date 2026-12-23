// Copyright 2025 Jacob Kostenick, All rights reserved.
#include "MagicMergeMorphData.h"

#include "MagicMergeBPLibrary.h"
#include "Rendering/SkeletalMeshModel.h"
#include "Rendering/SkeletalMeshRenderData.h"
#include "Serialization/ArchiveLoadCompressedProxy.h"
#include "Serialization/ArchiveSaveCompressedProxy.h"
#include "Serialization/BufferArchive.h"

#if WITH_EDITOR
#include "AssetToolsModule.h"
#include "AssetRegistry/AssetRegistryModule.h"
#include "ContentBrowserModule.h"
#include "IContentBrowserSingleton.h"
#include "Rendering/SkeletalMeshLODModel.h"
#endif

FMagicMergeMorphDelta::FMagicMergeMorphDelta(const FMorphTargetDelta& D)
{
	PositionDelta = D.PositionDelta;
	TangentZDelta = D.TangentZDelta;
	SourceIdx = D.SourceIdx;
}

FMorphTargetDelta FMagicMergeMorphDelta::ToDelta() const
{
	FMorphTargetDelta Delta;
	Delta.PositionDelta = PositionDelta;
	Delta.SourceIdx = SourceIdx;
	Delta.TangentZDelta = TangentZDelta;
	return Delta;
}

FMagicMergeMorphLodModel::FMagicMergeMorphLodModel(const FMorphTargetLODModel& LodModel)
{
	NumVertices = LodModel.NumVertices;
	SectionIndices = LodModel.SectionIndices;
	NumBaseMeshVerts = LodModel.NumBaseMeshVerts;
	Vertices.AddUninitialized(LodModel.Vertices.Num());

	for (int32 VertIdx = 0; VertIdx < LodModel.Vertices.Num(); VertIdx++)
	{
		Vertices[VertIdx] = FMagicMergeMorphDelta(LodModel.Vertices[VertIdx]);
	}
}

FMagicMergeMorphLodModel::FMagicMergeMorphLodModel(const TArray<FMorphTargetDelta>& Verts, const int32 BaseMeshVerts, const TArray<int32>& Sections)
{
	this->Vertices.AddUninitialized(Verts.Num());
	for (int32 VertIdx = 0; VertIdx < Verts.Num(); VertIdx++)
	{
		Vertices[VertIdx] = FMagicMergeMorphDelta(Verts[VertIdx]);
	}
	this->SectionIndices = Sections;
	this->NumVertices = Vertices.Num();
	this->NumBaseMeshVerts = BaseMeshVerts;
}

FMorphTargetLODModel FMagicMergeMorphLodModel::ToLodModel() const
{
	FMorphTargetLODModel LodModel;
	LodModel.NumVertices = this->NumVertices;
	LodModel.SectionIndices = this->SectionIndices;
	LodModel.NumBaseMeshVerts = this->NumBaseMeshVerts;

	LodModel.Vertices.AddUninitialized(this->Vertices.Num());
	for (int32 VertIdx = 0; VertIdx < LodModel.Vertices.Num(); VertIdx++)
	{
		LodModel.Vertices[VertIdx] = this->Vertices[VertIdx].ToDelta();
	}
	return LodModel;
}

FMagicMergeMorphTarget::FMagicMergeMorphTarget(const TObjectPtr<UMorphTarget>& Target)
{
	MorphName = Target->GetFName();
	for (const FMorphTargetLODModel& LM : Target->GetMorphLODModels())
	{
		FMagicMergeMorphLodModel MTLodModel(LM);
		this->LodModels.Add(MTLodModel);
	}
}

UMorphTarget* FMagicMergeMorphTarget::ToMorphTarget(USkeletalMesh* Mesh) const
{
	check(IsInGameThread());
	check(!IsGarbageCollectingAndLockingUObjectHashTables());

	UMorphTarget* Target = NewObject<UMorphTarget>(Mesh, this->MorphName);
	int32 LodIdx = 0;
	for (const FMagicMergeMorphLodModel& Model : this->LodModels)
	{
		FMorphTargetLODModel LodModel = Model.ToLodModel();
		LodModel.bGeneratedByEngine = false;
		Target->GetMorphLODModels().Add(LodModel);
		LodIdx++;
	}
	Target->BaseSkelMesh = Mesh;
	return Target;
}

void FMagicMergeMorphTarget::ToMorphTarget(UMorphTarget* EmptyTarget, USkeletalMesh* Mesh) const
{
	check(EmptyTarget);
	check(Mesh);
	check(EmptyTarget->GetOuter() == Mesh);

	EmptyTarget->Rename(*this->MorphName.ToString(), Mesh, REN_ForceNoResetLoaders);

	int32 LodIdx = 0;
	for (const FMagicMergeMorphLodModel& Model : this->LodModels)
	{
		FMorphTargetLODModel LodModel = Model.ToLodModel();
		LodModel.bGeneratedByEngine = false;
		EmptyTarget->GetMorphLODModels().Add(LodModel);
		LodIdx++;
	}

	EmptyTarget->BaseSkelMesh = Mesh;
}

TMap<int32, const FMagicMergeMorphDelta*> FMagicMergeMorphTarget::GetSourceIndexToDelta(const int32 LodIdx) const
{
	TMap<int32, const FMagicMergeMorphDelta*> SrcVertexToDelta;
	if (this->LodModels.IsValidIndex(LodIdx))
	{
		SrcVertexToDelta.Reserve(this->LodModels[LodIdx].Vertices.Num());
		int32 DeltaIndex = 0;
		for (const FMagicMergeMorphDelta& D : this->LodModels[LodIdx].Vertices)
		{
			SrcVertexToDelta.Add(D.SourceIdx, &D);
			DeltaIndex++;
		}
	}
	return SrcVertexToDelta;
}

const FMagicMergeMorphDelta* FMagicMergeMorphTarget::GetMorphTargetDelta(int32 LODIndex, int32& OutNumDeltas) const
{
	if (LODIndex < LodModels.Num())
	{
		const FMagicMergeMorphLodModel& MorphModel = LodModels[LODIndex];
		OutNumDeltas = MorphModel.Vertices.Num();
		return MorphModel.Vertices.GetData();
	}

	OutNumDeltas = 0;
	return NULL;
}

#if WITH_EDITOR

UMagicMergeMorphData* UMagicMergeMorphData::CreateAssetFromMesh(USkeletalMesh* Mesh)
{
	const FString PackagePath = FPaths::GetPath(Mesh->GetPathName()) + "/" + Mesh->GetName() + "_MagicMergeMorphData";
	UMagicMergeMorphData* Data = nullptr;

	UObject* ExistingObj = StaticLoadObject(UMagicMergeMorphData::StaticClass(), nullptr, *PackagePath);
	if (ExistingObj && ExistingObj->IsA(UMagicMergeMorphData::StaticClass()))
	{
		Data = Cast<UMagicMergeMorphData>(ExistingObj);
	}
	else
	{
		const FAssetToolsModule& AssetToolsModule = FModuleManager::GetModuleChecked<FAssetToolsModule>("AssetTools");

		FString SaveName;
		FString PackageNameStr;
		AssetToolsModule.Get().CreateUniqueAssetName(PackagePath, TEXT(""), PackageNameStr /*out*/, SaveName /*out*/);

		UPackage* Package = CreatePackage(*PackageNameStr);
		Data = NewObject<UMagicMergeMorphData>
		(
			Package
			, UMagicMergeMorphData::StaticClass()
			, *SaveName
			, EObjectFlags::RF_Public | EObjectFlags::RF_Standalone
		);
	}
	check(Data);
	Init(Data, Mesh);

	if (!ExistingObj)
	{
		FAssetRegistryModule::AssetCreated(Data);
	}

	Data->GetOutermost()->MarkPackageDirty();
	const FContentBrowserModule& ContentBrowserModule = FModuleManager::LoadModuleChecked<FContentBrowserModule>("ContentBrowser");
	TArray<UObject*> Highlight;
	Highlight.Add(Data);
	ContentBrowserModule.Get().SyncBrowserToAssets(Highlight);

	return Data;
}

void UMagicMergeMorphData::Regenerate()
{
	if (!this->SourceMesh.IsNull())
	{
		this->Data.Empty();
		this->Morphs.Empty();
		Init(this, this->SourceMesh.LoadSynchronous());
		this->MarkPackageDirty();
	}
}

void UMagicMergeMorphData::Init(UMagicMergeMorphData* Data, USkeletalMesh* Mesh)
{
	///// morphs section /////	
	Data->Morphs.Empty();
	Data->Data.Empty();
	const TArray<TObjectPtr<UMorphTarget>>& MorphTargets = Mesh->GetMorphTargets();
	for (const TObjectPtr<UMorphTarget>& Target : MorphTargets)
	{
		FMagicMergeMorphTarget MTTarget(Target);
		Data->Morphs.Add(MTTarget.MorphName, MTTarget);
	}

	FMagicMergeSerializer::SerializeThing(Data->Data, Data->Morphs);
	Data->SourceMesh = Mesh;

}

#endif

TMap<FName, FMagicMergeMorphTarget>& UMagicMergeMorphData::GetMorphs()
{
	if (!this->Morphs.Num())
	{
		if (IsInGameThread())
		{
			FMagicMergeSerializer::DeserializeThing(this->Data, this->Morphs);
		}
		else
		{
			UMagicMergeBPLibrary::PrintOnScreenMessage("UMagicMergeRuntimeData::GetMorphs() Cannot deserialize outside of the game thread!", ELogVerbosity::Error);
		}
	}
	return this->Morphs;
}


void UMagicMergeMorphData::EnsureDataLoaded()
{
	if (IsInGameThread())
	{
		GetMorphs();
	}
	else
	{
		UMagicMergeBPLibrary::PrintOnScreenMessage("UMagicMergeRuntimeData::EnsureDataLoaded() called from non game thread!!!. this is not allowed! You must call this BEFORE you start doing async work", ELogVerbosity::Error);
	}
}
