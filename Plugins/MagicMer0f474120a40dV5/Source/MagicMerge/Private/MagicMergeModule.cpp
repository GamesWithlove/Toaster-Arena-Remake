// Copyright 2025 Jacob Kostenick, All rights reserved.

#include "MagicMergeModule.h"
#include "MagicMergeContentBrowserExtensions.h"
#include "MagicMergeStyle.h"
#include "MagicSectionMergerCustomization.h"

#define LOCTEXT_NAMESPACE "MagicMergeModule"

void FMagicMergeModule::StartupModule()
{
	FMagicMergeStyle::Initialize();
	FCoreDelegates::OnPostEngineInit.AddRaw(this, &FMagicMergeModule::OnPostEngineInit);
	if (!IsRunningCommandlet())
	{
		FMagicMergeContentBrowserExtension::InstallHooks();
	}
}

void FMagicMergeModule::ShutdownModule()
{
	FCoreDelegates::OnPostEngineInit.RemoveAll(this);
	if (UObjectInitialized())
	{
		FMagicMergeContentBrowserExtension::RemoveHooks();
	}
	if (FModuleManager::Get().IsModuleLoaded("PropertyEditor"))
	{
		FPropertyEditorModule& PropertyModule = FModuleManager::LoadModuleChecked<FPropertyEditorModule>("PropertyEditor");
		for (const FName Layout : this->RegisteredClassLayouts)
		{
			PropertyModule.UnregisterCustomClassLayout(Layout);
		}
	}
	FMagicMergeStyle::Shutdown();
}

void FMagicMergeModule::OnPostEngineInit()
{
	// Register details view customizations

	this->RegisteredClassLayouts = {
		UMagicMergeMeshSectionMergeOptions_BakedMaterials::StaticClass()->GetFName(),
		UMagicMergeMeshSectionMergeOptions_Textures::StaticClass()->GetFName(),
		UMagicMergeUDIMBakeOptions::StaticClass()->GetFName()
	};

	FPropertyEditorModule& PropertyModule = FModuleManager::LoadModuleChecked<FPropertyEditorModule>("PropertyEditor");
	PropertyModule.RegisterCustomClassLayout(UMagicMergeMeshSectionMergeOptions_BakedMaterials::StaticClass()->GetFName(), FOnGetDetailCustomizationInstance::CreateStatic(&FMagicSectionMergeBakedMaterialsOptionsCustomization::MakeInstance));
	PropertyModule.RegisterCustomClassLayout(UMagicMergeMeshSectionMergeOptions_Textures::StaticClass()->GetFName(), FOnGetDetailCustomizationInstance::CreateStatic(&FMagicSectionMergeTextureBinsOptionsCustomization::MakeInstance));
	PropertyModule.RegisterCustomClassLayout(UMagicMergeUDIMBakeOptions::StaticClass()->GetFName(), FOnGetDetailCustomizationInstance::CreateStatic(&FMagicMergeUDIMBakeCustomization::MakeInstance));
}
#undef LOCTEXT_NAMESPACE

IMPLEMENT_MODULE(FMagicMergeModule, MagicMerge)
