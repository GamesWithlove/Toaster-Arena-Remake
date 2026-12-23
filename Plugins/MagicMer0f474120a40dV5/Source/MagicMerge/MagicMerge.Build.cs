// Copyright 2025 Jacob Kostenick, All rights reserved.

using System;
using UnrealBuildTool;
using System.IO;

public class MagicMerge : ModuleRules
{
	
	protected bool bHasSource
	{
		get
		{
			// Check if source is available
			string PrivateDir = Path.Combine(ModuleDirectory, "Private");
			return Directory.Exists(PrivateDir) &&
			       Directory.GetFiles(PrivateDir).Length > 0;
		}
	}
    
	public MagicMerge(
		ReadOnlyTargetRules Target
	) : base(Target)
	{
		
		
		bUsePrecompiled = !bHasSource;
		
		PCHUsage = ModuleRules.PCHUsageMode.UseExplicitOrSharedPCHs;
		var EngineDir = Path.GetFullPath(Target.RelativeEnginePath);
		CppStandard = CppStandardVersion.Cpp20;

		PublicIncludePaths.Add(Path.Combine(ModuleDirectory, "Public"));
		PublicIncludePaths.Add(Path.Combine(ModuleDirectory, "Private"));

		bool bCmdBuild = System.Environment.GetEnvironmentVariable("MAGIC_MERGE_CMD_BUILD")?.Trim() == "true";
		Console.WriteLine("MAGIC_MERGE_CMD_BUILD=" + System.Environment.GetEnvironmentVariable("MAGIC_MERGE_CMD_BUILD"));
		if (bCmdBuild)
		{
			Console.WriteLine("MAGIC MERGE BUILD:: CMD, forcing optimization always");
			OptimizeCode = CodeOptimization.Always;
		}
		else
		{
			Console.WriteLine("MAGIC MERGE BUILD:: NOT CMD, optimizing in shipping builds only");
			OptimizeCode = CodeOptimization.InShippingBuildsOnly;
		}

		PrivateIncludePathModuleNames.AddRange(
			new string[]
			{
				"AssetRegistry"
				, "Engine"
				, "AssetTools"
				, "ContentBrowser"
				, "UnrealEd"
				, "PropertyEditor"
			}
		);

		PublicIncludePaths.AddRange(
			new string[]
			{
				Path.Combine(EngineDir, @"Source/Runtime/Engine/Classes")
			}
		);

		PrivateIncludePaths.AddRange(
			new string[]
			{
				Path.Combine(EngineDir, @"Source/Editor/ContentBrowser/Private")
				, Path.Combine(EngineDir, @"Source/Runtime/Engine/Private")
				, Path.Combine(EngineDir, @"Source/Runtime/Engine/Classes")
				, Path.Combine(EngineDir, @"Source/Developer/AssetTools/Private")
				, Path.Combine(EngineDir, @"Source/Runtime/Renderer/Private")
				, Path.Combine(EngineDir, @"Source/Runtime/Core/Private")
				, Path.Combine(EngineDir, @"Source/Developer/MeshMergeUtilities/Private")
				, Path.Combine(EngineDir, @"Source/Editor/UnrealEd/Private")
				, Path.Combine(EngineDir, @"Source/Editor/PropertyEditor/Private")
			}
		);
		AddEngineThirdPartyPrivateStaticDependencies(Target
			, "FBX"
		);

		PublicDependencyModuleNames.AddRange(
			new string[]
			{
				"Core"
				, "CoreUObject"
				, "Engine"
				, "Slate"
				, "SlateCore"
				, "InputCore"
				, "RenderCore"
				, "MaterialBaking"
				, "RawMesh"
				, "PropertyEditor"
				, "AssetTools"
				, "ToolWidgets"
				, "RHI"
				, "RHICore"
				, "DeveloperSettings"
				, "ApplicationCore"
				, "MagicMergeRuntime"
				, "Projects"
			}
		);

		PrivateDependencyModuleNames.AddRange(
			new string[]
			{
				"Core"
				, "CoreUObject"
				, "Engine"
				, "Slate"
				, "SlateCore"
				, "UnrealEd"
				, "AssetTools"
				, "WorkspaceMenuStructure"
				, "ContentBrowser"
				, "EditorStyle"
				, "SkeletalMeshUtilitiesCommon"
				, "DynamicMesh"
				, "MeshConversion"
				, "MeshUtilities"
				, "MeshDescription"
				, "StaticMeshDescription"
				, "SkeletalMeshDescription"
				, "MeshDescriptionOperations"
				, "PropertyEditor"
				, "DynamicMesh"
				, "MeshPaint"
				, "MaterialBaking"
				, "MaterialUtilities"
				, "MeshMergeUtilities"
				, "ImageCore"
				, "UnrealEd"
				, "ToolWidgets"
				, "TextureUtilitiesCommon"
				, "ClothingSystemRuntimeCommon"
				, "MagicMergeRuntime"
			}
		);
	}
}