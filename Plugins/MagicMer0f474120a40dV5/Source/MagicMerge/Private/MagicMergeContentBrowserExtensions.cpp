// Copyright 2025 Jacob Kostenick, All rights reserved.

#include "MagicMergeContentBrowserExtensions.h"
#include "Modules/ModuleManager.h"
#include "Misc/PackageName.h"
#include "Textures/SlateIcon.h"
#include "Framework/Commands/UIAction.h"
#include "Framework/MultiBox/MultiBoxExtender.h"
#include "Framework/MultiBox/MultiBoxBuilder.h"
#include "AssetRegistry/AssetData.h"
#include "ContentBrowserModule.h"
#include "MagicSectionMergeLibrary.h"
#include "Algo/AllOf.h"
#include "Engine/SkeletalMesh.h"
#include "PhysicsEngine/PhysicsAsset.h"
#include "DetailsViewDialogHelper.h"
#include "IContentBrowserSingleton.h"
#include "LODUtilities.h"
#include "MagicMergeBPLibrary.h"
#include "MagicMergeEditorUtils.h"
#include "MagicMergeMeshMergePreset.h"
#include "MagicMergeMorphData.h"
#if ENGINE_MINOR_VERSION > 4
	#include "MeshMerge/MeshMergingSettings.h"
#endif
namespace MAGICMERGE
{
	static FContentBrowserMenuExtender_SelectedAssets ContentBrowserExtenderDelegate;
	static FDelegateHandle ContentBrowserExtenderDelegateHandle;

	struct FContentBrowserSelectedAssetExtensionBase
	{
		public:
			TArray<struct FAssetData> SelectedAssets;

		public:
			virtual void Execute()
			{
			}

			virtual ~FContentBrowserSelectedAssetExtensionBase()
			{
			}
	};
}


#define LOCTEXT_NAMESPACE "MagicMerge"

struct FMagicMergeRegnerateMorphDataExtension : public MAGICMERGE::FContentBrowserSelectedAssetExtensionBase
{
	FMagicMergeRegnerateMorphDataExtension()
	{
	}

	void RegneratedRuntimeData(TArray<UMagicMergeMorphData*>& RuntimeDatas) const
	{
		for (UMagicMergeMorphData* Data : RuntimeDatas)
		{
			Data->Regenerate();
		}
	}

	virtual void Execute() override
	{
		TArray<UMagicMergeMorphData*> Datas;
		for (auto AssetIt = SelectedAssets.CreateConstIterator(); AssetIt; ++AssetIt)
		{
			const FAssetData& AssetData = *AssetIt;
			if (UMagicMergeMorphData* Data = Cast<UMagicMergeMorphData>(AssetData.GetAsset()))
			{
				Datas.Add(Data);
			}
		}

		RegneratedRuntimeData(Datas);
	}
};

struct FMagicMergeFixMaterialSlotOrderExtension : public MAGICMERGE::FContentBrowserSelectedAssetExtensionBase
{
	FMagicMergeFixMaterialSlotOrderExtension()
	{
	}

	void FixSlots(TArray<USkeletalMesh*>& SkelMeshes) const
	{
		for (USkeletalMesh* Mesh : SkelMeshes)
		{
			FLODUtilities::ReorderMaterialSlotToBaseLod(Mesh);
			Mesh->MarkPackageDirty();
		}
	}

	virtual void Execute() override
	{
		TArray<USkeletalMesh*> Meshes;
		for (auto AssetIt = SelectedAssets.CreateConstIterator(); AssetIt; ++AssetIt)
		{
			const FAssetData& AssetData = *AssetIt;
			if (USkeletalMesh* Mesh = Cast<USkeletalMesh>(AssetData.GetAsset()))
			{
				Meshes.Add(Mesh);
			}
		}

		FixSlots(Meshes);
	}
};


struct FMagicMeshSectionMergerContentBrowserExtension : public MAGICMERGE::FContentBrowserSelectedAssetExtensionBase
{
	bool bTextureMerge = false;

	FMagicMeshSectionMergerContentBrowserExtension(bool bTexture)
	{
		bTextureMerge = bTexture;
	}

	virtual void Execute() override
	{
		if (bTextureMerge)
		{
			UMagicMergeMeshSectionMergeOptions_Textures* Options = NewObject<UMagicMergeMeshSectionMergeOptions_Textures>();
			Options->AddToRoot();
			if (UStaticMesh* StaticMesh = Cast<UStaticMesh>(SelectedAssets[0].GetAsset()))
			{
				Options->StaticMesh = TStrongObjectPtr(StaticMesh);
			}
			else if (USkeletalMesh* SkeletalMesh = Cast<USkeletalMesh>(SelectedAssets[0].GetAsset()))
			{
				Options->SkeletalMesh = TStrongObjectPtr(SkeletalMesh);
			}
			else
			{
				return;
			}

			auto CanSubmit = [](UMagicMergeMeshSectionMergeOptions_Textures* O)
			{
				if (O == nullptr || (O->StaticMesh.Get() == nullptr && O->SkeletalMesh.Get() == nullptr)) return false;

				for (const auto& Conf : O->LodMergeConfigs)
				{
					const int32 LodIdx = Conf.Key.IsNumeric() ? FCString::Atoi(*Conf.Key) : INDEX_NONE;
					if (LodIdx < 0) return false;
					if (!(Conf.Key.IsNumeric() && Conf.Value && Conf.Value->LodIdx == FCString::Atoi(*Conf.Key) && Conf.Value->Sections.Num() > 1))
					{
						return false;
					}
					TArray<FString> ValidSectionForLod = O->GetAllMaterialSelectionOptions(LodIdx);
					int32 PrevArrLenth = INDEX_NONE;
					if (!Algo::AllOf
						(
							Conf.Value->Sections
							, [ValidSectionForLod, &PrevArrLenth](const FMagicMergeTextureArray& Arr)
							{
								if (PrevArrLenth == INDEX_NONE) { PrevArrLenth = Arr.Textures.Num(); }

								return ValidSectionForLod.Contains(Arr.SectionName) && Arr.Textures.Num() > 0 && Arr.Textures.Num() == PrevArrLenth;
							}
						))
					{
						return false;
					}
				}
				return true;
			};

			const TSharedRef<SMagicMergeDetailsViewDialog<UMagicMergeMeshSectionMergeOptions_Textures>> OptionsModal = SNew
			(
				SMagicMergeDetailsViewDialog<UMagicMergeMeshSectionMergeOptions_Textures>
				, LOCTEXT("MergeOptions", "Section Merge Options - Texture Binning")
				, Options
				, MoveTemp(CanSubmit)
			).MaxHeight(600.f);

			auto OnWindowClosed = [this](FMagicMergeDetailsViewDialogResult<UMagicMergeMeshSectionMergeOptions_Textures> ModalResult)-> void
			{
				if (ModalResult.Details)
				{
					ModalResult.Details->RemoveFromRoot();
					if (ModalResult.RetType != EAppReturnType::Continue) return;
					FMeshMergingSettings MergingSettings;
					MergingSettings.bMergeMaterials = true;
					MergingSettings.bMergeEquivalentMaterials = false;
					MergingSettings.LODSelectionType = EMeshLODSelectionType::SpecificLOD;
					MergingSettings.SpecificLOD = 0;
					MergingSettings.MaterialSettings.TextureSizingType = TextureSizingType_UseSingleTextureSize;
					MergingSettings.MaterialSettings.TextureSize = MagicMergeResolutionMap.FindChecked(ModalResult.Details->TextureResolution);
					MergingSettings.bReuseMeshLightmapUVs = false;

					if (ModalResult.Details->StaticMesh)
					{
						UStaticMesh* MeshToUse = ModalResult.Details->bDuplicateMesh ? UMagicMergeBPLibrary::DuplicateAsset(ModalResult.Details->StaticMesh.Get(), "_SectionMerge") : ModalResult.Details->StaticMesh.Get();
						FMagicMeshSectionMergerLibrary::MergeSections_TextureBins<UStaticMesh>(MeshToUse, MergingSettings, ModalResult.Details->LodMergeConfigs, ModalResult.Details->TextureResolution, true);
					}
					else if (ModalResult.Details->SkeletalMesh)
					{
						USkeletalMesh* MeshToUse = ModalResult.Details->bDuplicateMesh ? UMagicMergeBPLibrary::DuplicateAsset(ModalResult.Details->SkeletalMesh.Get(), "_SectionMerge") : ModalResult.Details->SkeletalMesh.Get();
						FMagicMeshSectionMergerLibrary::MergeSections_TextureBins<USkeletalMesh>(MeshToUse, MergingSettings, ModalResult.Details->LodMergeConfigs, ModalResult.Details->TextureResolution, true);
					}
				}
			};

			OptionsModal->ShowNonBlockingWindow(MoveTemp(OnWindowClosed));
		}
		else
		{
			if (SelectedAssets.Num() == 1)
			{
				UMagicMergeMeshSectionMergeOptions_BakedMaterials* Options = NewObject<UMagicMergeMeshSectionMergeOptions_BakedMaterials>();
				if (UStaticMesh* StaticMesh = Cast<UStaticMesh>(SelectedAssets[0].GetAsset()))
				{
					Options->StaticMesh = TStrongObjectPtr(StaticMesh);
				}
				else if (USkeletalMesh* SkeletalMesh = Cast<USkeletalMesh>(SelectedAssets[0].GetAsset()))
				{
					Options->SkeletalMesh = TStrongObjectPtr(SkeletalMesh);
				}
				else
				{
					return;
				}

				// always pre populate with lod 0
				UMagicMergeBakedMaterialsLodMergeConfig* Lod0 = NewObject<UMagicMergeBakedMaterialsLodMergeConfig>(Options);
				Lod0->LodIdx = 0;
				Options->LodMergeConfigs.Add("0", Lod0);

				auto CanSubmit = [](UMagicMergeMeshSectionMergeOptions_BakedMaterials* O)
				{
					if (O == nullptr || (O->StaticMesh.Get() == nullptr && O->SkeletalMesh.Get() == nullptr) || O->LodMergeConfigs.Num() < 1) { return false; }

					for (const auto& Conf : O->LodMergeConfigs)
					{
						const int32 LodIdx = Conf.Key.IsNumeric() ? FCString::Atoi(*Conf.Key) : INDEX_NONE;
						if (LodIdx < 0) return false;
						if (!(Conf.Key.IsNumeric() && Conf.Value && Conf.Value->LodIdx == FCString::Atoi(*Conf.Key) && Conf.Value->Sections.Num() > 1))
						{
							return false;
						}
						TArray<FString> ValidSectionForLod = O->GetAllMaterialSelectionOptions(LodIdx);
						if (!Algo::AllOf(Conf.Value->Sections, [ValidSectionForLod](const FString& SecName) { return ValidSectionForLod.Contains(SecName); }))
						{
							return false;
						}
					}
					return true;
				};

				const TSharedRef<SMagicMergeDetailsViewDialog<UMagicMergeMeshSectionMergeOptions_BakedMaterials>> OptionsModal = SNew
				(
					SMagicMergeDetailsViewDialog<UMagicMergeMeshSectionMergeOptions_BakedMaterials>
					, LOCTEXT("MergeOptions", "Section Merge Options - Baked Materials")
					, Options
					, MoveTemp(CanSubmit)
				).MaxHeight(600.f);
				const auto ModalResult = OptionsModal->ShowModal();
				if (ModalResult.RetType != EAppReturnType::Continue) return;

				UMagicMergeBPLibrary::MergeSections_BakedMaterials(ModalResult.Details);
			}
		}
	}
};

struct FMagicMeshSectionMergerContentBrowserExtensionMakeLodsEditable : public MAGICMERGE::FContentBrowserSelectedAssetExtensionBase
{
	FMagicMeshSectionMergerContentBrowserExtensionMakeLodsEditable()
	{
	}

	virtual void Execute() override
	{
		if (UStaticMesh* StaticMesh = Cast<UStaticMesh>(SelectedAssets[0].GetAsset()))
		{
			FMagicMergeEditorUtils::MakeLodsEditable(StaticMesh);
		}
		else if (USkeletalMesh* SkeletalMesh = Cast<USkeletalMesh>(SelectedAssets[0].GetAsset()))
		{
			FMagicMergeEditorUtils::MakeLodsEditable(SkeletalMesh);
		}
	}
};

struct FMagicMeshSectionMergerContentBrowserExtensionMergeIdenticalSection : public MAGICMERGE::FContentBrowserSelectedAssetExtensionBase
{
	FMagicMeshSectionMergerContentBrowserExtensionMergeIdenticalSection()
	{
	}

	virtual void Execute() override
	{
		const FText DuplicateMessage = LOCTEXT("DuplcateMeshMessage", "Duplicate the mesh first?");
		const EAppReturnType::Type Ret = FMessageDialog::Open(EAppMsgType::YesNoCancel, DuplicateMessage);
		if (Ret == EAppReturnType::Cancel) return;
		const bool bMakeCopy = Ret == EAppReturnType::Yes;

		if (UStaticMesh* StaticMesh = Cast<UStaticMesh>(SelectedAssets[0].GetAsset()))
		{
			UStaticMesh* Mesh = bMakeCopy ? UMagicMergeBPLibrary::DuplicateAsset(StaticMesh) : StaticMesh;
			FMagicMeshSectionMergerLibrary::MergeIdenticalMaterialSlots(Mesh);
		}
		else if (USkeletalMesh* SkeletalMesh = Cast<USkeletalMesh>(SelectedAssets[0].GetAsset()))
		{
			USkeletalMesh* Mesh = bMakeCopy ? UMagicMergeBPLibrary::DuplicateAsset(SkeletalMesh) : SkeletalMesh;
			FMagicMeshSectionMergerLibrary::MergeIdenticalMaterialSlots(Mesh);
		}
	}
};

struct FMagicMergeMergeMeshesExtension : public MAGICMERGE::FContentBrowserSelectedAssetExtensionBase
{
	FMagicMergeMergeMeshesExtension()
	{
	}

	virtual void Execute() override
	{
		UMagicMeshMergeOptions* Options = NewObject<UMagicMeshMergeOptions>();

		TArray<USkeletalMesh*> Meshes;
		for (const FAssetData& Asset : SelectedAssets)
		{
			if (Asset.AssetClassPath == USkeletalMesh::StaticClass()->GetClassPathName())
			{
				const int32 Index = Options->Options.MeshesToMerge.AddUnique(FMagicMergeSkeletalMeshToMerge(CastChecked<USkeletalMesh>(Asset.GetAsset()), nullptr, nullptr));
				if (Options->Options.MeshesToMerge.IsValidIndex(Index))
				{
					Options->Options.MeshesToMerge[Index].bIsEditorMerge = true;
				}
			}
			else if(Asset.AssetClassPath == UStaticMesh::StaticClass()->GetClassPathName())
			{
				Options->Options.StaticMeshes.Add(FMagicStaticMeshToMerge(CastChecked<UStaticMesh>(Asset.GetAsset())));
			}
		}

		auto CanSubmit = [](UMagicMeshMergeOptions* O)
		{
			if (!O) return false;

			const TArray<FMagicMergeSkeletalMeshToMerge> SkMeshes = O->Options.MeshesToMerge.FilterByPredicate([](const FMagicMergeSkeletalMeshToMerge& M) { return M.Mesh != nullptr; });
			const TArray<FMagicStaticMeshToMerge> StaticMeshes = O->Options.StaticMeshes.FilterByPredicate([](const FMagicStaticMeshToMerge& M) { return M.Mesh != nullptr && M.BoneName != NAME_None; });
			if (SkMeshes.Num() < 1) return false;
			if (SkMeshes.Num() < 2 && StaticMeshes.Num() < 1) return false;

			return true;
		};

		Options->AddToRoot();

		const TSharedRef<SMagicMergeDetailsViewDialog<UMagicMeshMergeOptions>> OptionsModal = SNew
		(
			SMagicMergeDetailsViewDialog<UMagicMeshMergeOptions>
			, LOCTEXT("MergeOptions", "Mesh Merge Options")
			, Options
			, MoveTemp(CanSubmit)
		).MaxHeight(600.f);

		auto OnWindowClosed = [](FMagicMergeDetailsViewDialogResult<UMagicMeshMergeOptions> ModalResult)-> void
		{
			if (ModalResult.Details)
			{
				ModalResult.Details->RemoveFromRoot();
				if (ModalResult.RetType != EAppReturnType::Continue) return;

				UMagicMergeBPLibrary::MergeSkeletalMeshes_EditorOnly(ModalResult.Details->Options);
			}
		};

		OptionsModal->ShowNonBlockingWindow(MoveTemp(OnWindowClosed));
	}
};

struct FMagicMergeContentBrowserExtensionBakeUDIM : public MAGICMERGE::FContentBrowserSelectedAssetExtensionBase
{
	FMagicMergeContentBrowserExtensionBakeUDIM()
	{
	}

	virtual void Execute() override
	{
		UMagicMergeUDIMBakeOptions* Options = NewObject<UMagicMergeUDIMBakeOptions>();
		if (UStaticMesh* StaticMesh = Cast<UStaticMesh>(SelectedAssets[0].GetAsset()))
		{
			Options->StaticMesh = TStrongObjectPtr(StaticMesh);
		}
		else if (USkeletalMesh* SkeletalMesh = Cast<USkeletalMesh>(SelectedAssets[0].GetAsset()))
		{
			Options->SkeletalMesh = TStrongObjectPtr(SkeletalMesh);
		}
		else
		{
			return;
		}

		auto CanSubmit = [](UMagicMergeUDIMBakeOptions* O)
		{
			if (O == nullptr || (O->StaticMesh.Get() == nullptr && O->SkeletalMesh.Get() == nullptr) || O->NumUDIMTiles < 2) { return false; }
			const TArray<FString> ValidSectionForLod = O->GetALLMaterialSlotOptions();
			if (!ValidSectionForLod.Contains(O->TargetSection))
			{
				return false;
			}

			return true;
		};

		const TSharedRef<SMagicMergeDetailsViewDialog<UMagicMergeUDIMBakeOptions>> OptionsModal = SNew
		(
			SMagicMergeDetailsViewDialog<UMagicMergeUDIMBakeOptions>
			, LOCTEXT("BakeUDIMOptions", "Bake UDIM Options")
			, Options
			, MoveTemp(CanSubmit)
		).MaxHeight(600.f);
		const auto ModalResult = OptionsModal->ShowModal();
		if (ModalResult.RetType != EAppReturnType::Continue) return;
		ModalResult.Details->AddToRoot();
		UMagicMergeBPLibrary::BakeUDIMSection(ModalResult.Details);
		ModalResult.Details->RemoveFromRoot();
	}
};

struct FMagicMergeContentBrowserExtensionMergePhysicsAssets : public MAGICMERGE::FContentBrowserSelectedAssetExtensionBase
{
	FMagicMergeContentBrowserExtensionMergePhysicsAssets()
	{
	}

	virtual void Execute() override
	{
		TArray<UPhysicsAsset*> Phats;
		for (const FAssetData& AssetData : SelectedAssets)
		{
			if (AssetData.AssetClassPath == UPhysicsAsset::StaticClass()->GetClassPathName())
			{
				if (UPhysicsAsset* Phat = Cast<UPhysicsAsset>(AssetData.GetAsset()))
				{
					Phats.AddUnique(Phat);
				}
			}
		}

		if (Phats.Num() > 1)
		{
			if (UPhysicsAsset* MergedAsset = UMagicMergeBPLibrary::MergePhysicsAssets(Phats, {}, nullptr))
			{
				const FContentBrowserModule& ContentBrowserModule = FModuleManager::LoadModuleChecked<FContentBrowserModule>(TEXT("ContentBrowser"));
				ContentBrowserModule.Get().SyncBrowserToAssets(TArray<UObject*>{MergedAsset});
			}
		}
	}
};

struct FMagicMergeCreateMorphDataExtension : public MAGICMERGE::FContentBrowserSelectedAssetExtensionBase
{
	FMagicMergeCreateMorphDataExtension()
	{
	}

	void CreateRuntimeData(TArray<USkeletalMesh*>& SkelMeshes) const
	{
		for (USkeletalMesh* Mesh : SkelMeshes)
		{
			UMagicMergeMorphData::CreateAssetFromMesh(Mesh);
		}
	}

	virtual void Execute() override
	{
		TArray<USkeletalMesh*> Meshes;
		for (auto AssetIt = SelectedAssets.CreateConstIterator(); AssetIt; ++AssetIt)
		{
			const FAssetData& AssetData = *AssetIt;
			if (USkeletalMesh* Mesh = Cast<USkeletalMesh>(AssetData.GetAsset()))
			{
				Meshes.Add(Mesh);
			}
		}

		CreateRuntimeData(Meshes);
	}
};

struct FMagicMergeCreatePresetExtension : public MAGICMERGE::FContentBrowserSelectedAssetExtensionBase
{
	FMagicMergeCreatePresetExtension()
	{
	}

	void CreatePreset(const TArray<USkeletalMesh*>& SkelMeshes) const
	{
		const TSharedRef<SMagicMergeDetailsViewDialog<UMagicMergeCreateMergePresetOptions>> OptionsModal = SNew
		(
			SMagicMergeDetailsViewDialog<UMagicMergeCreateMergePresetOptions>
			, LOCTEXT("MagicMergeCreateMergePresetOptions", "Options")
		).MaxHeight(600.f);

		const auto Result = OptionsModal->ShowModal();

		UMagicMergeMeshMergePreset::CreateAssetFromMeshes(SkelMeshes, Result.Details->bCreateMorphData, Result.Details->PresetAssetName);
	}

	virtual void Execute() override
	{
		TArray<USkeletalMesh*> Meshes;
		for (auto AssetIt = SelectedAssets.CreateConstIterator(); AssetIt; ++AssetIt)
		{
			const FAssetData& AssetData = *AssetIt;
			if (USkeletalMesh* Mesh = Cast<USkeletalMesh>(AssetData.GetAsset()))
			{
				Meshes.Add(Mesh);
			}
		}
		if (Meshes.Num() > 0)
		{
			CreatePreset(Meshes);
		}
	}
};

struct FMagicMergeBuildPresetExtension : public MAGICMERGE::FContentBrowserSelectedAssetExtensionBase
{
	FMagicMergeBuildPresetExtension()
	{
	}

	void BuildPresets(const TArray<UMagicMergeMeshMergePreset*>& Presets) const
	{
		TArray<UMagicMergeMeshMergePreset*> PresetToBuild;
		for (UMagicMergeMeshMergePreset* P : Presets)
		{
			if (P)
			{
				const TArray<FMagicMergeSkeletalMeshToMerge> SkMeshes = P->Params.MeshesToMerge.FilterByPredicate([](const FMagicMergeSkeletalMeshToMerge& M) { return M.Mesh != nullptr; });

				// we need at least 1 skeletal mesh
				if(!SkMeshes.Num()) continue;
				
				const TArray<FMagicStaticMeshToMerge> Statics = P->Params.StaticMeshes.FilterByPredicate([](const FMagicStaticMeshToMerge& M){ return M.Mesh != nullptr && M.BoneName != NAME_None; });
				if (SkMeshes.Num() + Statics.Num() > 1)
				{
					PresetToBuild.Add(P);
				}
			}
		}

		TArray<USkeletalMesh*> BuiltMeshes;

		for (const UMagicMergeMeshMergePreset* P : Presets)
		{
			if (USkeletalMesh* Mesh = UMagicMergeBPLibrary::MergeSkeletalMeshes_EditorOnly(P->Params))
			{
				BuiltMeshes.Add(Mesh);
			}
		}

		const FContentBrowserModule& ContentBrowserModule = FModuleManager::LoadModuleChecked<FContentBrowserModule>(TEXT("ContentBrowser"));
		ContentBrowserModule.Get().SyncBrowserToAssets(TArray<UObject*>{BuiltMeshes});
	}

	virtual void Execute() override
	{
		TArray<UMagicMergeMeshMergePreset*> Presets;
		for (auto AssetIt = SelectedAssets.CreateConstIterator(); AssetIt; ++AssetIt)
		{
			const FAssetData& AssetData = *AssetIt;
			if (UMagicMergeMeshMergePreset* Mesh = Cast<UMagicMergeMeshMergePreset>(AssetData.GetAsset()))
			{
				Presets.Add(Mesh);
			}
		}

		BuildPresets(Presets);
	}
};


class FMagicMeshSectionMergerContentBrowserExtensions_Impl
{
	public:
		static void ExecuteSelectedContentFunctor(TSharedPtr<MAGICMERGE::FContentBrowserSelectedAssetExtensionBase> SelectedAssetFunctor)
		{
			SelectedAssetFunctor->Execute();
		}

		static void CreateActionsSubMenu(FMenuBuilder& MenuBuilder, TArray<FAssetData> SelectedAssets)
		{
			MenuBuilder.AddSubMenu
			(
				LOCTEXT("MagicMergeActionsSubmenuLabel", "Magic Merge")
				, LOCTEXT("MagicMergeActionsSubMenuToolTip", "Magic Merge")
				, FNewMenuDelegate::CreateStatic(&FMagicMeshSectionMergerContentBrowserExtensions_Impl::PopulateActionsMenu, SelectedAssets)
				, false
				, FSlateIcon(FAppStyle::GetAppStyleSetName(), "ContentBrowser.SizeMap")
			);
		}

		static void PopulateActionsMenu(FMenuBuilder& MenuBuilder, TArray<FAssetData> SelectedAssets)
		{
			{
				int32 NumSkeletalMeshes = 0;
				int32 NumStaticMeshes = 0;
				int32 NumPhysicsAssets = 0;
				int32 NumPresets = 0;
				int32 NumMorphDatas = 0;
				for (const FAssetData& Asset : SelectedAssets)
				{
					if (Asset.AssetClassPath == USkeletalMesh::StaticClass()->GetClassPathName())
					{
						NumSkeletalMeshes++;
					}
					else if (Asset.AssetClassPath == UStaticMesh::StaticClass()->GetClassPathName())
					{
						NumStaticMeshes++;
					}
					else if (Asset.AssetClassPath == UPhysicsAsset::StaticClass()->GetClassPathName())
					{
						NumPhysicsAssets++;
					}
					else if (Asset.AssetClassPath == UMagicMergeMeshMergePreset::StaticClass()->GetClassPathName())
					{
						NumPresets++;
					}
					else if (Asset.AssetClassPath == UMagicMergeMorphData::StaticClass()->GetClassPathName())
					{
						NumMorphDatas++;
					}
				}

				TSharedPtr<FMagicMeshSectionMergerContentBrowserExtension> MeshSectionMergerFunctor = MakeShareable(new FMagicMeshSectionMergerContentBrowserExtension(false));
				MeshSectionMergerFunctor->SelectedAssets = SelectedAssets;

				TSharedPtr<FMagicMeshSectionMergerContentBrowserExtension> MeshSectionMergerFunctorSimple = MakeShareable(new FMagicMeshSectionMergerContentBrowserExtension(true));
				MeshSectionMergerFunctorSimple->SelectedAssets = SelectedAssets;

				TSharedPtr<FMagicMeshSectionMergerContentBrowserExtensionMakeLodsEditable> MeshSectionMergerFunctorMakeLodsEditable = MakeShareable(new FMagicMeshSectionMergerContentBrowserExtensionMakeLodsEditable());
				MeshSectionMergerFunctorMakeLodsEditable->SelectedAssets = SelectedAssets;

				TSharedPtr<FMagicMeshSectionMergerContentBrowserExtensionMergeIdenticalSection> MeshSectionMergerFunctorMergeIdenticalSection = MakeShareable(new FMagicMeshSectionMergerContentBrowserExtensionMergeIdenticalSection());
				MeshSectionMergerFunctorMergeIdenticalSection->SelectedAssets = SelectedAssets;

				TSharedPtr<FMagicMergeContentBrowserExtensionBakeUDIM> MagicMergeBakeUDIMFunctor = MakeShareable(new FMagicMergeContentBrowserExtensionBakeUDIM());
				MagicMergeBakeUDIMFunctor->SelectedAssets = SelectedAssets;

				TSharedPtr<FMagicMergeCreateMorphDataExtension> MagicMergeMakeMorphDataFunctor = MakeShareable(new FMagicMergeCreateMorphDataExtension());
				MagicMergeMakeMorphDataFunctor->SelectedAssets = SelectedAssets;

				TSharedPtr<FMagicMergeCreatePresetExtension> MagicMergeMakePresetFunctor = MakeShareable(new FMagicMergeCreatePresetExtension());
				MagicMergeMakePresetFunctor->SelectedAssets = SelectedAssets;

				TSharedPtr<FMagicMergeBuildPresetExtension> MagicMergBuildFromPresetFunctor = MakeShareable(new FMagicMergeBuildPresetExtension());
				MagicMergBuildFromPresetFunctor->SelectedAssets = SelectedAssets;

				FUIAction Action_MergeMeshSections
				(
					FExecuteAction::CreateStatic
					(
						&FMagicMeshSectionMergerContentBrowserExtensions_Impl::ExecuteSelectedContentFunctor
						, StaticCastSharedPtr<MAGICMERGE::FContentBrowserSelectedAssetExtensionBase>(MeshSectionMergerFunctor)
					)
				);
				FUIAction Action_MergeMeshSections_Textures
				(
					FExecuteAction::CreateStatic
					(
						&FMagicMeshSectionMergerContentBrowserExtensions_Impl::ExecuteSelectedContentFunctor
						, StaticCastSharedPtr<MAGICMERGE::FContentBrowserSelectedAssetExtensionBase>(MeshSectionMergerFunctorSimple)
					)
				);
				FUIAction Action_MergeMeshSections_MakeLodsEditable
				(
					FExecuteAction::CreateStatic
					(
						&FMagicMeshSectionMergerContentBrowserExtensions_Impl::ExecuteSelectedContentFunctor
						, StaticCastSharedPtr<MAGICMERGE::FContentBrowserSelectedAssetExtensionBase>(MeshSectionMergerFunctorMakeLodsEditable)
					)
				);

				FUIAction Action_MergeMeshSections_MergeIdenticalSections
				(
					FExecuteAction::CreateStatic
					(
						&FMagicMeshSectionMergerContentBrowserExtensions_Impl::ExecuteSelectedContentFunctor
						, StaticCastSharedPtr<MAGICMERGE::FContentBrowserSelectedAssetExtensionBase>(MeshSectionMergerFunctorMergeIdenticalSection)
					)
				);

				FUIAction Action_MagicMergeBakeUDIM
				(
					FExecuteAction::CreateStatic
					(
						&FMagicMeshSectionMergerContentBrowserExtensions_Impl::ExecuteSelectedContentFunctor
						, StaticCastSharedPtr<MAGICMERGE::FContentBrowserSelectedAssetExtensionBase>(MagicMergeBakeUDIMFunctor)
					)
				);

				FUIAction Action_MagicMakeMorphData
				(
					FExecuteAction::CreateStatic
					(
						&FMagicMeshSectionMergerContentBrowserExtensions_Impl::ExecuteSelectedContentFunctor
						, StaticCastSharedPtr<MAGICMERGE::FContentBrowserSelectedAssetExtensionBase>(MagicMergeMakeMorphDataFunctor)
					)
				);

				FUIAction Action_GenerateMergePreset
				(
					FExecuteAction::CreateStatic
					(
						&FMagicMeshSectionMergerContentBrowserExtensions_Impl::ExecuteSelectedContentFunctor
						, StaticCastSharedPtr<MAGICMERGE::FContentBrowserSelectedAssetExtensionBase>(MagicMergeMakePresetFunctor)
					)
				);

				FUIAction Action_BuildFromPreset
				(
					FExecuteAction::CreateStatic
					(
						&FMagicMeshSectionMergerContentBrowserExtensions_Impl::ExecuteSelectedContentFunctor
						, StaticCastSharedPtr<MAGICMERGE::FContentBrowserSelectedAssetExtensionBase>(MagicMergBuildFromPresetFunctor)
					)
				);

				auto AddGenerateMorphData = [&]()
				{
					MenuBuilder.AddMenuEntry
					(
						LOCTEXT("CB_Extension_Mesh_MagicMergeMakeMorphData", "Generate Morph Data Asset")
						, LOCTEXT("CB_Extension_Mesh_MagicMergeMakeMorphDataToolTip", "Generate Morph Data Asset - Required for runtime merging of Morph Targets")
						, FSlateIcon(FAppStyle::GetAppStyleSetName(), "ClassIcon.SkeletalMeshActor")
						, Action_MagicMakeMorphData
						, NAME_None
						, EUserInterfaceActionType::Button
					);
				};

				auto AddGeneratePreset = [&]()
				{
					MenuBuilder.AddMenuEntry
					(
						LOCTEXT("CB_Extension_Mesh_MagicMergeGenerateMergePreset", "Create Merge Preset")
						, LOCTEXT("CB_Extension_Mesh_MagicMergeGenerateMergePresetToolTip", "Create Merge Preset from the selected mesh(es)")
						, FSlateIcon(FAppStyle::GetAppStyleSetName(), "ClassIcon.SkeletalMeshActor")
						, Action_GenerateMergePreset
						, NAME_None
						, EUserInterfaceActionType::Button
					);
				};

				auto AddBuildFromPreset = [&]()
				{
					MenuBuilder.AddMenuEntry
					(
						LOCTEXT("CB_Extension_Mesh_BuildFromPreset", "Build Preset")
						, LOCTEXT("CB_Extension_Mesh_BuildFromPresetToolTip", "Build a merged mesh from the selected preset(s)")
						, FSlateIcon(FAppStyle::GetAppStyleSetName(), "ClassIcon.SkeletalMeshActor")
						, Action_BuildFromPreset
						, NAME_None
						, EUserInterfaceActionType::Button
					);
				};

				if (NumMorphDatas > 0)
				{
					TSharedPtr<FMagicMergeRegnerateMorphDataExtension> RegenMorphDataFunctor = MakeShareable(new FMagicMergeRegnerateMorphDataExtension());
					RegenMorphDataFunctor->SelectedAssets = SelectedAssets;
					FUIAction Action_RegenerateMorphData
					(
						FExecuteAction::CreateStatic
						(
							&FMagicMeshSectionMergerContentBrowserExtensions_Impl::ExecuteSelectedContentFunctor
							, StaticCastSharedPtr<MAGICMERGE::FContentBrowserSelectedAssetExtensionBase>(RegenMorphDataFunctor)
						)
					);
					MenuBuilder.AddMenuEntry
					(
						LOCTEXT("CB_Extension_RegenMorphData", "Regenerate")
						, LOCTEXT("CB_Extension_RegenMorphDataToolTip", "Regenerate Morph Data. This is required if you mesh changes!")
						, FSlateIcon(FAppStyle::GetAppStyleSetName(), "ClassIcon.SkeletalMeshActor")
						, Action_RegenerateMorphData
						, NAME_None
						, EUserInterfaceActionType::Button
					);
				}
				// one skeletal mesh or static mesh is selected
				else if (NumPresets >= 1)
				{
					AddBuildFromPreset();
				}
				else if ((NumSkeletalMeshes == 1 && NumStaticMeshes == 0) || (NumStaticMeshes == 1 && NumSkeletalMeshes == 0))
				{
					if (NumSkeletalMeshes > 0)
					{
						AddGenerateMorphData();
						AddGeneratePreset();
					}

					MenuBuilder.AddMenuEntry
					(
						LOCTEXT("CB_Extension_Mesh_MergeMeshSections", "Merge Mesh Sections - Baked Materials")
						, LOCTEXT("CB_Extension_Mesh_MergeMeshSections", "Opens up a dialog with options for merging mesh sections and generating the associated textures and baked material.")
						, FSlateIcon(FAppStyle::GetAppStyleSetName(), "ContentBrowser.SizeMap")
						, Action_MergeMeshSections
						, NAME_None
						, EUserInterfaceActionType::Button
					);

					MenuBuilder.AddMenuEntry
					(
						LOCTEXT("CB_Extension_Mesh_MergeMeshSectionsSimple", "Merge Mesh Sections - Texture Bins")
						, LOCTEXT("CB_Extension_Mesh_MergeMeshSectionsSimple", "Opens up a dialog with options for merging mesh sections and generating the associated textures.")
						, FSlateIcon(FAppStyle::GetAppStyleSetName(), "ContentBrowser.SizeMap")
						, Action_MergeMeshSections_Textures
						, NAME_None
						, EUserInterfaceActionType::Button
					);

					MenuBuilder.AddMenuEntry
					(
						LOCTEXT("CB_Extension_Mesh_MergeMeshIdenticalSections", "Merge Identical Material Sections")
						, LOCTEXT("CB_Extension_Mesh_MergeMeshIdenticalSectionsTT", "Merges All Sections Together that use the same material")
						, FSlateIcon(FAppStyle::GetAppStyleSetName(), "Icons.Merge")
						, Action_MergeMeshSections_MergeIdenticalSections
						, NAME_None
						, EUserInterfaceActionType::Button
					);

					MenuBuilder.AddMenuEntry
					(
						LOCTEXT("CB_Extension_Mesh_MergeMeshSectionsMakeLodsEditable", "Make LODS editable")
						, LOCTEXT("CB_Extension_Mesh_MergeMeshSectionsMakeLodsEditableToolTip", "Baked auto generated LODS so that they can be merged with custom configs. This is a destructive action that works by tricking the editor into thinking auto generated LODs were actually imported LODS.")
						, FSlateIcon(FAppStyle::GetAppStyleSetName(), "Icons.Import")
						, Action_MergeMeshSections_MakeLodsEditable
						, NAME_None
						, EUserInterfaceActionType::Button
					);

					MenuBuilder.AddMenuEntry
					(
						LOCTEXT("CB_Extension_Mesh_MagicMergeBakeUDIM", "Bake UDIM Material (Experimental)")
						, LOCTEXT("CB_Extension_Mesh_MagicMergeBakeUDIMToolTip", "Bake Down a UDIM material")
						, FSlateIcon(FAppStyle::GetAppStyleSetName(), "Icons.Merge")
						, Action_MagicMergeBakeUDIM
						, NAME_None
						, EUserInterfaceActionType::Button
					);

					TSharedPtr<FMagicMergeFixMaterialSlotOrderExtension> MagixMergeFixSlotOrderFunctor = MakeShareable(new FMagicMergeFixMaterialSlotOrderExtension());
					MagixMergeFixSlotOrderFunctor->SelectedAssets = SelectedAssets;
					FUIAction Action_FixSlots
					(
						FExecuteAction::CreateStatic
						(
							&FMagicMeshSectionMergerContentBrowserExtensions_Impl::ExecuteSelectedContentFunctor
							, StaticCastSharedPtr<MAGICMERGE::FContentBrowserSelectedAssetExtensionBase>(MagixMergeFixSlotOrderFunctor)
						)
					);

					MenuBuilder.AddMenuEntry
					(
						LOCTEXT("CB_Extension_Mesh_MagicMergeFixSlots", "Fix Material Slots Ordering")
						, LOCTEXT("CB_Extension_Mesh_MagicMergeFixSlots_Tooltip", "Re order material slots based on the import data.")
						, FSlateIcon(FAppStyle::GetAppStyleSetName(), "ClassIcon.SkeletalMeshActor")
						, Action_FixSlots
						, NAME_None
						, EUserInterfaceActionType::Button
					);
				}
				else if (NumSkeletalMeshes > 1 || (NumSkeletalMeshes > 0 && NumStaticMeshes > 0))
				{
					TSharedPtr<FMagicMergeMergeMeshesExtension> MagicMergeMergeSkeletalMeshesFunctor = MakeShareable(new FMagicMergeMergeMeshesExtension());
					MagicMergeMergeSkeletalMeshesFunctor->SelectedAssets = SelectedAssets;
					FUIAction Action_MagicMergeMergeSkeletalMeshes
					(
						FExecuteAction::CreateStatic
						(
							&FMagicMeshSectionMergerContentBrowserExtensions_Impl::ExecuteSelectedContentFunctor
							, StaticCastSharedPtr<MAGICMERGE::FContentBrowserSelectedAssetExtensionBase>(MagicMergeMergeSkeletalMeshesFunctor)
						)
					);

					MenuBuilder.AddMenuEntry
					(
						LOCTEXT("CB_Extension_Mesh_MagicMergeMergeSkeletalMeshes", "Merge Skeletal Meshes (Experimental)")
						, LOCTEXT("CB_Extension_Mesh_MagicMergeMergeSkeletalMeshesToolTip", "Merge Skeletal Meshes (Experimental) - Morph Targets will be preserved if possible")
						, FSlateIcon(FAppStyle::GetAppStyleSetName(), "Icons.Merge")
						, Action_MagicMergeMergeSkeletalMeshes
						, NAME_None
						, EUserInterfaceActionType::Button
					);

					AddGenerateMorphData();
					AddGeneratePreset();
				}
				else if (NumPhysicsAssets > 1 && NumSkeletalMeshes == 0 && NumStaticMeshes == 0)
				{
					TSharedPtr<FMagicMergeContentBrowserExtensionMergePhysicsAssets> PhysicsAssetMergeFunctor = MakeShareable(new FMagicMergeContentBrowserExtensionMergePhysicsAssets());
					PhysicsAssetMergeFunctor->SelectedAssets = SelectedAssets;
					FUIAction Action_MagicMergeMergePhysicsAssets
					(
						FExecuteAction::CreateStatic
						(
							&FMagicMeshSectionMergerContentBrowserExtensions_Impl::ExecuteSelectedContentFunctor
							, StaticCastSharedPtr<MAGICMERGE::FContentBrowserSelectedAssetExtensionBase>(PhysicsAssetMergeFunctor)
						)
					);
					MenuBuilder.AddMenuEntry
					(
						LOCTEXT("CB_Extension_Mesh_MagicMergeMergePhysicsAssets", "Merge Physics Assets (Experimental)")
						, LOCTEXT("CB_Extension_Mesh_MagicMergeMergeSkeletalMeshesToolTip", "Merge Physics Assets (Experimental) - All selected physics assets will be merged into a new Physics Asset")
						, FSlateIcon(FAppStyle::GetAppStyleSetName(), "Icons.Merge")
						, Action_MagicMergeMergePhysicsAssets
						, NAME_None
						, EUserInterfaceActionType::Button
					);
				}
			}
		}

		static TSharedRef<FExtender> OnExtendContentBrowserAssetSelectionMenu(const TArray<FAssetData>& SelectedAssets)
		{
			TSharedRef<FExtender> Extender(new FExtender());

			// Run thru the assets to determine if any meet our criteria
			bool bAnyValidAssets = false;

			for (auto AssetIt = SelectedAssets.CreateConstIterator(); AssetIt; ++AssetIt)
			{
				const FAssetData& Asset = *AssetIt;
				bAnyValidAssets = bAnyValidAssets || (
					Asset.AssetClassPath == USkeletalMesh::StaticClass()->GetClassPathName() ||
					Asset.AssetClassPath == UStaticMesh::StaticClass()->GetClassPathName() ||
					Asset.AssetClassPath == UPhysicsAsset::StaticClass()->GetClassPathName() ||
					Asset.AssetClassPath == UMagicMergeMeshMergePreset::StaticClass()->GetClassPathName() ||
					Asset.AssetClassPath == UMagicMergeMorphData::StaticClass()->GetClassPathName()
				);
			}

			if (bAnyValidAssets)
			{
				Extender->AddMenuExtension
				(
					"GetAssetActions"
					, EExtensionHook::After
					, nullptr
					, FMenuExtensionDelegate::CreateStatic(&FMagicMeshSectionMergerContentBrowserExtensions_Impl::CreateActionsSubMenu, SelectedAssets)
				);
			}

			return Extender;
		}

		static TArray<FContentBrowserMenuExtender_SelectedAssets>& GetExtenderDelegates()
		{
			FContentBrowserModule& ContentBrowserModule = FModuleManager::LoadModuleChecked<FContentBrowserModule>(TEXT("ContentBrowser"));
			return ContentBrowserModule.GetAllAssetViewContextMenuExtenders();
		}
};


void FMagicMergeContentBrowserExtension::InstallHooks()
{
	MAGICMERGE::ContentBrowserExtenderDelegate = FContentBrowserMenuExtender_SelectedAssets::CreateStatic(&FMagicMeshSectionMergerContentBrowserExtensions_Impl::OnExtendContentBrowserAssetSelectionMenu);

	TArray<FContentBrowserMenuExtender_SelectedAssets>& CBMenuExtenderDelegates = FMagicMeshSectionMergerContentBrowserExtensions_Impl::GetExtenderDelegates();
	CBMenuExtenderDelegates.Add(MAGICMERGE::ContentBrowserExtenderDelegate);
	MAGICMERGE::ContentBrowserExtenderDelegateHandle = CBMenuExtenderDelegates.Last().GetHandle();
}

void FMagicMergeContentBrowserExtension::RemoveHooks()
{
	TArray<FContentBrowserMenuExtender_SelectedAssets>& CBMenuExtenderDelegates = FMagicMeshSectionMergerContentBrowserExtensions_Impl::GetExtenderDelegates();
	CBMenuExtenderDelegates.RemoveAll([](const FContentBrowserMenuExtender_SelectedAssets& Delegate) { return Delegate.GetHandle() == MAGICMERGE::ContentBrowserExtenderDelegateHandle; });
}
#undef LOCTEXT_NAMESPACE
