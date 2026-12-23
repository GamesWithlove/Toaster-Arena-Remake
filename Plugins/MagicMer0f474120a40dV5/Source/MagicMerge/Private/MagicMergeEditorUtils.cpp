// Copyright 2025 Jacob Kostenick, All rights reserved.

#include "MagicMergeEditorUtils.h"
#include "FbxExporter.h"
#include "MeshMergeHelpers.h"
#include "FbxMeshUtils.h"
#include "SkinnedAssetCompiler.h"
#include "Rendering/SkeletalMeshModel.h"

#define LOCTEXT_NAMESPACE "MagicMerge"

// copied from EditorExporters.cpp since its not exported
struct FScopedFbxExporterInstance
{
	FScopedFbxExporterInstance()
	{
		Exporter = UnFbx::FFbxExporter::GetInstance();
	}

	~FScopedFbxExporterInstance()
	{
		UnFbx::FFbxExporter::DeleteInstance();
		Exporter = nullptr;
	}

	UnFbx::FFbxExporter* GetExporter() { return Exporter; }

	private:
		UnFbx::FFbxExporter* Exporter = nullptr;
};


void FMagicMergeEditorUtils::MakeLodsEditable(UStaticMesh* StaticMesh)
{
	StaticMesh->WaitForPendingInitOrStreaming();
	const int32 NumLods = StaticMesh->GetNumLODs();

	const FString BackupMeshFileDir = FPaths::ConvertRelativePathToFull(FPaths::ProjectSavedDir() / TEXT("SectionMergerTemp"));
	const FString BackupMeshFilePath = BackupMeshFileDir + "/" + StaticMesh->GetName() + ".FBX";

	bool bExported = false;

	auto ExportBackUpMesh = [&]()
	{
		bExported = true;
		if (!IFileManager::Get().DirectoryExists(*BackupMeshFileDir))
		{
			IFileManager::Get().MakeDirectory(*BackupMeshFileDir);
		}
		FScopedFbxExporterInstance ScopedExporterInstance;
		UMagicMergeDummyFbxExportOption* Options = NewObject<UMagicMergeDummyFbxExportOption>();
		Options->bASCII = false;
		Options->FbxExportCompatibility = EFbxExportCompatibility::FBX_2013;
		Options->bForceFrontXAxis = false;
		Options->VertexColor = true;
		Options->LevelOfDetail = true;
		Options->Collision = true;
		Options->bExportSourceMesh = false;
		Options->bExportMorphTargets = true;
		Options->MapSkeletalMotionToRoot = false;
		ScopedExporterInstance.GetExporter()->SetExportOptionsOverride(Options);
		ScopedExporterInstance.GetExporter()->CreateDocument();
		ScopedExporterInstance.GetExporter()->ExportStaticMesh(StaticMesh);
		ScopedExporterInstance.GetExporter()->WriteToFile(*BackupMeshFilePath);
		ScopedExporterInstance.GetExporter()->SetExportOptionsOverride(nullptr);
	};

	for (int32 LodIdx = 0; LodIdx < NumLods; LodIdx++)
	{
		if (StaticMesh->IsReductionActive(LodIdx))
		{
			FStaticMeshSourceModel& SrcModel = StaticMesh->GetSourceModel(LodIdx);
			FMeshDescription Description;

			if (!SrcModel.CloneMeshDescription(Description))
			{
				FMeshMergeHelpers::RetrieveMesh(StaticMesh, LodIdx, Description);
			}

			if (!Description.IsEmpty())
			{
				SrcModel.ResetReductionSetting();
				FMeshDescription* MeshDescription = StaticMesh->CreateMeshDescription(LodIdx, MoveTemp(Description));
				UStaticMesh::FCommitMeshDescriptionParams CommitParams;
				CommitParams.bUseHashAsGuid = false;
				StaticMesh->CommitMeshDescription(LodIdx, CommitParams);
			}
			else
			{
				if (!bExported) ExportBackUpMesh();
#if ENGINE_MINOR_VERSION > 4
				FbxMeshUtils::ImportStaticMeshLOD(StaticMesh, BackupMeshFilePath, LodIdx, false);
#else
				FbxMeshUtils::ImportStaticMeshLOD(StaticMesh, BackupMeshFilePath, LodIdx);
#endif
			}
		}
	}
	StaticMesh->MarkPackageDirty();
}

void FMagicMergeEditorUtils::MakeLodsEditable(USkeletalMesh* SkeletalMesh)
{
	// this basically just tricks the engine into thinking the generated lods were actually imported

	// NOTE: this cannot work if the mesh is using a LODSettings asset file.
	// im not going to change this because LODSettings can be used across assets and i dont want to modify that file and then potentially ruin other assets that use it
	// a work around for users is to simply unassign the lod settings ptr before doing any magic merge operations
	SkeletalMesh->WaitForPendingInitOrStreaming();
	const int32 NumLods = SkeletalMesh->GetLODNum();
	FSkeletalMeshModel* ImportedModel = SkeletalMesh->GetImportedModel();

	if (USkeletalMeshLODSettings* LodSettings = SkeletalMesh->GetLODSettings())
	{
		const FText Message = LOCTEXT("LodSettingsFoundMessage", "Warning: A Lod Settings asset file is being used for this asset, in order to make LODS editable this must be removed. Would you like to remove it and continue? You can add it back manually to the asset after doing Magic Merge operations.");
		const EAppReturnType::Type RetVal = FMessageDialog::Open(EAppMsgCategory::Warning, EAppMsgType::YesNo, Message);

		if (RetVal == EAppReturnType::Yes)
		{
			SkeletalMesh->SetLODSettings(nullptr);
		}
		else
		{
			return;
		}
	}

	for (int32 LodIdx = 0; LodIdx < NumLods; LodIdx++)
	{
		if (SkeletalMesh->IsReductionActive(LodIdx))
		{
			FSkeletalMeshLODInfo* LodInfo = SkeletalMesh->GetLODInfo(LodIdx);
			LodInfo->bHasBeenSimplified = false;
			if (ImportedModel->LODModels.IsValidIndex(LodIdx))
			{
				SkeletalMesh->GetImportedModel()->InlineReductionCacheDatas[LodIdx].SetCacheGeometryInfo(ImportedModel->LODModels[LodIdx]);
			}
			//Remove the reduction settings
			LodInfo->ReductionSettings.NumOfTrianglesPercentage = 1.0f;
			LodInfo->ReductionSettings.NumOfVertPercentage = 1.0f;
			LodInfo->ReductionSettings.MaxNumOfTrianglesPercentage = MAX_uint32;
			LodInfo->ReductionSettings.MaxNumOfVertsPercentage = MAX_uint32;
			LodInfo->ReductionSettings.TerminationCriterion = SMTC_NumOfTriangles;
			LodInfo->bHasBeenSimplified = false;
		}
	}
	SkeletalMesh->MarkPackageDirty();
	SkeletalMesh->Build();
	FSkinnedAssetCompilingManager::Get().FinishCompilation({SkeletalMesh});
	SkeletalMesh->PostLoad();
}

#undef LOCTEXT_NAMESPACE
