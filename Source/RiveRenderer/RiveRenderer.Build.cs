// Copyright 2024-2026 Rive, Inc. All rights reserved.

using System.IO;
#if UE_5_0_OR_LATER
using EpicGames.Core;
#else
using Tools.DotNETCommon;
#endif
using UnrealBuildTool;

public class RiveRenderer : ModuleRules
{

	public RiveRenderer(ReadOnlyTargetRules Target) : base(Target)
	{
		PCHUsage = ModuleRules.PCHUsageMode.UseExplicitOrSharedPCHs;

		PublicIncludePaths.AddRange(
			new string[] {
				// ... add public include paths required here ...
			}
		);

		PrivateIncludePaths.AddRange(
			new string[] {
				// ... add other private include paths required here ...
			}
		);


		PublicDependencyModuleNames.AddRange(
			new string[]
			{
				"Core", "RiveLibrary",
				"RiveShaders",
				"Projects"
			}
		);


		PrivateDependencyModuleNames.AddRange(
			new string[]
			{
				"CoreUObject",
				"DeveloperSettings",
				"Engine",
				"RHI",
				"RenderCore",
				"Renderer",
				"RiveLibrary",
				"ImageWrapper",
				"RiveStats",
				"SlateCore" // FFontData, used by RiveFontUtils
			}
		);

		// Editor/cook-only: TargetPlatform provides the IShaderFormat used to
		// compile Ore shaders to bytecode. It doesn't exist in a packaged game,
		// where Ore shaders are loaded as precooked bytecode instead.
		if (Target.bBuildEditor)
		{
			PrivateDependencyModuleNames.Add("TargetPlatform");

#if UE_5_7_OR_LATER
			// Deliberately uses RenderCore/Internal, which Epic may change between
			// versions (WriteTasks gained a parameter in 5.8): FShaderCompileWorkerUtil
			// reads and writes the ShaderCompileWorker job files for Ore shaders.
			PrivateIncludePaths.Add(Path.Combine(EngineDirectory, "Source", "Runtime", "RenderCore", "Internal"));
#endif
		}

#if UE_5_0_OR_LATER
		PublicDependencyModuleNames.Add("RHICore");
#else
#endif
		
		if (Target.Platform.IsInGroup(UnrealPlatformGroup.Windows))
		{
			PublicDependencyModuleNames.Add("D3D11RHI");

			AddEngineThirdPartyPrivateStaticDependencies(Target, "DX11");

			// Adding the path needed to include the private file D3D11RHIPrivate.h
			string enginePath = Path.GetFullPath(Target.RelativeEnginePath);
			string sourcePath = Path.Combine(enginePath, "Source", "Runtime");
			PrivateIncludePaths.Add(Path.Combine(sourcePath, "Windows", "D3D11RHI", "Private"));
			PublicIncludePaths.Add(Path.Combine(sourcePath, "Windows", "D3D11RHI", "Private"));

			// Copied from D3D11RHI.build.cs, needed to include the private file D3D11RHIPrivate.h
			AddEngineThirdPartyPrivateStaticDependencies(Target, "IntelExtensionsFramework");
			AddEngineThirdPartyPrivateStaticDependencies(Target, "NVAftermath");
			if (Target.Version.MajorVersion == 5 && Target.Version.MinorVersion < 4)
			{
				AddEngineThirdPartyPrivateStaticDependencies(Target, "IntelMetricsDiscovery");
			}
		}
		else if (Target.Platform.IsInGroup(UnrealPlatformGroup.Android))
		{
			PublicDependencyModuleNames.Add("OpenGLDrv");
			PublicDependencyModuleNames.Add("OpenGL");

			AddEngineThirdPartyPrivateStaticDependencies(Target, "OpenGL");

			// The below is needed to include private headers from OpenGLDrv, allowing us to call directly some OpenGL functions
			string enginePath = Path.GetFullPath(Target.RelativeEnginePath);
			string sourcePath = Path.Combine(enginePath, "Source", "Runtime", "OpenGLDrv", "Private");

			PrivateIncludePaths.Add(Path.Combine(sourcePath));
			PrivateIncludePaths.Add(Path.Combine(sourcePath, "Android"));
			PublicIncludePaths.Add(Path.Combine(sourcePath));
			PublicIncludePaths.Add(Path.Combine(sourcePath, "Android"));
		}
		else if (Target.Platform.IsInGroup(UnrealPlatformGroup.Apple))
		{
			PublicDependencyModuleNames.Add("MetalRHI");
		}
	}
}
