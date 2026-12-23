using System;
using UnrealBuildTool;
using System.IO;
using EpicGames.Core;

public class MagicMergeRuntime : ModuleRules
{
	public bool TryFindMorphTools(
		ReadOnlyTargetRules Target
	)
	{
		try
		{
			JsonObject RawObject;
			if (JsonObject.TryRead(Target.ProjectFile, out RawObject))
			{
				JsonObject[] pluginObjects;
				if (RawObject.TryGetObjectArrayField("Plugins", out pluginObjects))
				{
					foreach (JsonObject pluginObject in pluginObjects)
					{
						string pluginName;
						pluginObject.TryGetStringField("Name", out pluginName);

						bool pluginEnabled;
						pluginObject.TryGetBoolField("Enabled", out pluginEnabled);

						if (pluginName == "MorphTools" && pluginEnabled)
						{
							try
							{
								var EngineMorphToolsDir = Path.Combine(this.EngineDirectory
									, "Plugins"
									, "Marketplace"
									, "MorphToolsPluginV2");
								if (Directory.Exists(EngineMorphToolsDir))
								{
									string SourceFilesPath = Path.Combine(EngineMorphToolsDir, "Private");
									if (Directory.GetFiles(SourceFilesPath).Length > 0)
									{
										Console.WriteLine("Found morph tools source in DIR: " + SourceFilesPath);
										return true;
									}
								}
							}
							catch (Exception)
							{
							}

							try
							{
								string ProjectMorphToolsDir =
									Path.Combine(this.ModuleDirectory, "../../../", "MorphTools");
								if (Directory.Exists(ProjectMorphToolsDir))
								{
									string SourceFilesPath = Path.Combine(ProjectMorphToolsDir, "Private");
									if (Directory.GetFiles(SourceFilesPath).Length > 0)
									{
										Console.WriteLine("Found morph tools source in DIR: " + SourceFilesPath);
										return true;
									}
								}
							}
							catch (Exception)
							{
							}

							try
							{
								var MorphToolsModuledir = this.GetModuleDirectory("MorphToolsRuntime");
								string SourceFilesPath = Path.Combine(MorphToolsModuledir, "Private");
								if (Directory.GetFiles(SourceFilesPath).Length > 0)
								{
									Console.WriteLine("Found morph tools source in DIR: " + SourceFilesPath);
									return true;
								}
							}
							catch (Exception)
							{
								
							}

							return false;
						}
					}
				}
			}
		}
		catch (Exception)
		{
		}

		return false;
	}
	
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
	public MagicMergeRuntime(
		ReadOnlyTargetRules Target
	) : base(Target)
	{
		
		bUsePrecompiled = !bHasSource;
		PCHUsage = ModuleRules.PCHUsageMode.UseExplicitOrSharedPCHs;
		var EngineDir = Path.GetFullPath(Target.RelativeEnginePath);
		CppStandard = CppStandardVersion.Cpp20;

		PublicIncludePaths.Add(Path.Combine(ModuleDirectory, "Public"));
		PublicIncludePaths.Add(Path.Combine(ModuleDirectory, "Private"));

		if (TryFindMorphTools(Target))
		{
			this.PublicDefinitions.Add("WITH_MORPH_TOOLS_SOURCE=1");
			PublicDependencyModuleNames.Add("MorphToolsRuntime");
			Console.WriteLine("MAGIC MERGE BUILD: found MorphTools!");
		}
		else
		{
			this.PublicDefinitions.Add("WITH_MORPH_TOOLS_SOURCE=0");
			Console.WriteLine("MAGIC MERGE BUILD: morph tools NOT found.");
		}
		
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

		PrivateIncludePaths.AddRange(
			new string[]
			{
				Path.Combine(EngineDir, @"Source/Runtime/Engine/Private")
				, Path.Combine(EngineDir, @"Source/Runtime/Engine/Classes")
				, Path.Combine(EngineDir, @"Source/Runtime/Renderer/Private")
				, Path.Combine(EngineDir, @"Source/Runtime/Core/Private")
			}
		);

		PrivateIncludePaths.AddRange(
			new string[]
			{
				// ... add other private include paths required here ...
				Path.Combine(ModuleDirectory, "Private")
				,
			}
		);
		PublicIncludePaths.AddRange(
			new string[]
			{
				// ... add other private include paths required here ...
				Path.Combine(ModuleDirectory, "Public")
				,
			}
		);

		PublicDependencyModuleNames.AddRange(
			new string[]
			{
				"Core"
				, "CoreUObject"
				, "ClothingSystemRuntimeCommon"
				, "Engine"
				, "RenderCore"
				, "RHI"
				// ... add other public dependencies that you statically link with here ...
			}
		);


		PrivateDependencyModuleNames.AddRange(
			new string[]
			{
				"CoreUObject"
				, "Engine"
				, "Slate"
				, "SlateCore"
				, "SkeletalMerging"
				,
				// ... add private dependencies that you statically link with here ...	
			}
		);
		PublicIncludePathModuleNames.AddRange(
			new string[]
			{
			}
		);

		if (Target.Type == TargetType.Editor)
		{
			PrivateIncludePaths.AddRange(
				new string[]
				{
					Path.Combine(EngineDir, @"Source/Editor/ContentBrowser/Private")
					, Path.Combine(EngineDir, @"Source/Developer/AssetTools/Private")
					, Path.Combine(EngineDir, @"Source/Editor/UnrealEd/Private")
					, Path.Combine(EngineDir, @"Source/Editor/PropertyEditor/Private")
					, Path.Combine(EngineDir, @"Source/Developer/MeshMergeUtilities/Private")
				}
			);

			PrivateIncludePathModuleNames.AddRange(
				new string[]
				{
					"AssetRegistry"
					, "Engine"
					, "AssetTools"
					, "ContentBrowser"
					, "UnrealEd"
					, "PropertyEditor"
					, "MeshMergeUtilities"
					, "AssetTools"
					, "ContentBrowser"
				}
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
					, "MeshMergeUtilities"
					, "UnrealEd"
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
					, "MeshMergeUtilities"
				}
			);
		}
	}
}