// Copyright (c) 2026 Huang Jian. MIT License.

#include "TacticalScanPassModule.h"

#include "Interfaces/IPluginManager.h"
#include "Misc/Paths.h"
#include "ShaderCore.h"

DEFINE_LOG_CATEGORY(LogTacticalScanPass);

#define LOCTEXT_NAMESPACE "FTacticalScanPassModule"

void FTacticalScanPassModule::StartupModule()
{
	const TSharedPtr<IPlugin> Plugin = IPluginManager::Get().FindPlugin(TEXT("TacticalScanPass"));
	if (Plugin.IsValid())
	{
		const FString PluginShaderDir = FPaths::Combine(Plugin->GetBaseDir(), TEXT("Shaders"));
		AddShaderSourceDirectoryMapping(TEXT("/Plugin/TacticalScanPass"), PluginShaderDir);
		UE_LOG(LogTacticalScanPass, Display, TEXT("Mapped /Plugin/TacticalScanPass -> %s"), *PluginShaderDir);
	}
	else
	{
		UE_LOG(LogTacticalScanPass, Error, TEXT("Failed to locate TacticalScanPass plugin for shader directory mapping!"));
	}
}

void FTacticalScanPassModule::ShutdownModule()
{
}

#undef LOCTEXT_NAMESPACE

IMPLEMENT_MODULE(FTacticalScanPassModule, TacticalScanPass)
