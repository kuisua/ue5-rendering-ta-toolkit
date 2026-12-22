// Copyright (c) 2026 Huang Jian. MIT License.

#include "Work3PerfGateSubsystem.h"

#include "Camera/CameraActor.h"
#include "Components/HierarchicalInstancedStaticMeshComponent.h"
#include "Components/PointLightComponent.h"
#include "Engine/GameViewportClient.h"
#include "Engine/PointLight.h"
#include "Engine/PostProcessVolume.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "GameFramework/Pawn.h"
#include "GameFramework/PlayerController.h"
#include "HAL/FileManager.h"
#include "HAL/IConsoleManager.h"
#include "HAL/PlatformMisc.h"
#include "Kismet/KismetMaterialLibrary.h"
#include "Materials/MaterialParameterCollection.h"
#include "Misc/CommandLine.h"
#include "Misc/FileHelper.h"
#include "Misc/Parse.h"
#include "Misc/Paths.h"
#include "RHI.h"
#include "RHIStats.h"
#include "Serialization/JsonSerializer.h"
#include "Serialization/JsonWriter.h"
#include "TacticalScanSubsystem.h"
#include "UnrealClient.h"
#include "WeatherSystemSubsystem.h"

DEFINE_LOG_CATEGORY_STATIC(LogWork3PerfGate, Log, All);

static TAutoConsoleVariable<int32> CVarWork3PerfTier(
	TEXT("r.Work3.PerfTier"),
	-1,
	TEXT("Runtime Work 3 scalability preset override (-1=disabled, 0=Baseline_Unoptimized, 1=High, 2=Mid, 3=Low)."),
	ECVF_Default);

void UWork3PerfGateSubsystem::Initialize(FSubsystemCollectionBase& Collection)
{
	Super::Initialize(Collection);
	bDualGateEnabled = FParse::Param(FCommandLine::Get(), TEXT("Work3DualGate"));
	Work3OutputDir = FPaths::ConvertRelativePathToFull(FPaths::ProjectDir() / TEXT("Docs/Work3"));
	WeatherMPC = LoadObject<UMaterialParameterCollection>(
		nullptr, TEXT("/Game/MyRenderTech/Materials/MPC_Weather.MPC_Weather"));

	if (bDualGateEnabled)
	{
		IFileManager::Get().MakeDirectory(*(Work3OutputDir / TEXT("Captures/Baseline_Unoptimized")), true);
		IFileManager::Get().MakeDirectory(*(Work3OutputDir / TEXT("Captures/High")), true);
		IFileManager::Get().MakeDirectory(*(Work3OutputDir / TEXT("Captures/Mid")), true);
		IFileManager::Get().MakeDirectory(*(Work3OutputDir / TEXT("Captures/Low")), true);
		IFileManager::Get().MakeDirectory(*(Work3OutputDir / TEXT("Special")), true);
		UE_LOG(LogWork3PerfGate, Display, TEXT("Work3DualGate automation enabled -> %s"), *Work3OutputDir);
	}
}

void UWork3PerfGateSubsystem::OnWorldBeginPlay(UWorld& InWorld)
{
	Super::OnWorldBeginPlay(InWorld);
	if (!InWorld.IsGameWorld())
	{
		return;
	}

	DiscoverSceneResources();
	if (bDualGateEnabled)
	{
		BuildCaptureSchedule();
		CurrentItemIdx = -1;
		SubStep = 0;
		WaitFrames = 35;
	}
}

void UWork3PerfGateSubsystem::Deinitialize()
{
	if (bResourcesDiscovered)
	{
		RestoreSceneDefaults();
	}
	Super::Deinitialize();
}

TStatId UWork3PerfGateSubsystem::GetStatId() const
{
	RETURN_QUICK_DECLARE_CYCLE_STAT(UWork3PerfGateSubsystem, STATGROUP_Tickables);
}

void UWork3PerfGateSubsystem::DiscoverSceneResources()
{
	if (bResourcesDiscovered)
	{
		return;
	}
	UWorld* World = GetWorld();
	if (!World)
	{
		return;
	}
	bResourcesDiscovered = true;

	ShowcaseCameras.SetNum(6);
	BasePointLights.Reset();
	OrigLightCastShadow.Reset();
	OrigLightAttenRadius.Reset();
	FoliageHISMs.Reset();
	OrigHISMWPODisable.Reset();
	OrigHISMCastShadow.Reset();

	for (TActorIterator<AActor> It(World); It; ++It)
	{
		AActor* Actor = *It;
		if (!Actor)
		{
			continue;
		}
		if (ACameraActor* Cam = Cast<ACameraActor>(Actor))
		{
			const FString Label = Cam->GetActorNameOrLabel();
			for (int32 i = 1; i <= 6; ++i)
			{
				if (Label.Contains(FString::Printf(TEXT("ShowcaseCam_%02d"), i)))
				{
					ShowcaseCameras[i - 1] = Cam;
				}
			}
		}
		else if (APointLight* PL = Cast<APointLight>(Actor))
		{
			if (UPointLightComponent* C = PL->PointLightComponent)
			{
				BasePointLights.Add(PL);
				OrigLightCastShadow.Add(C->CastShadows);
				OrigLightAttenRadius.Add(C->AttenuationRadius);
			}
		}
		else if (APostProcessVolume* PPV = Cast<APostProcessVolume>(Actor))
		{
			if (PPV->bUnbound)
			{
				UnboundPPV = PPV;
			}
		}
		else
		{
			TInlineComponentArray<UHierarchicalInstancedStaticMeshComponent*> Comps;
			Actor->GetComponents(Comps);
			for (UHierarchicalInstancedStaticMeshComponent* HISM : Comps)
			{
				if (HISM)
				{
					FoliageHISMs.Add(HISM);
					OrigHISMWPODisable.Add(HISM->WorldPositionOffsetDisableDistance);
					OrigHISMCastShadow.Add(HISM->CastShadow);
				}
			}
		}
	}

	UE_LOG(LogWork3PerfGate, Display,
		TEXT("Discovered BasePointLights=%d, FoliageHISMs=%d, UnboundPPV=%d"),
		BasePointLights.Num(), FoliageHISMs.Num(), UnboundPPV.IsValid() ? 1 : 0);
}

void UWork3PerfGateSubsystem::BuildCaptureSchedule()
{
	Schedule.Reset();

	const EWork3PerfTier Tiers[] = {
		EWork3PerfTier::Baseline_Unoptimized,
		EWork3PerfTier::High,
		EWork3PerfTier::Mid,
		EWork3PerfTier::Low
	};

	for (EWork3PerfTier Tier : Tiers)
	{
		const FString TName = GetTierName(Tier);
		for (int32 CamIdx = 1; CamIdx <= 6; ++CamIdx)
		{
			FCaptureItem Item;
			Item.TierName = TName;
			Item.CamIndex = CamIdx;
			Item.Key = FString::Printf(TEXT("%s:ShowcaseCam_%02d"), *TName, CamIdx);
			Item.RelativeImagePath = FString::Printf(TEXT("Captures/%s/ShowcaseCam_%02d.png"), *TName, CamIdx);
			Item.Mode = 0;
			Item.bEnableScan = (CamIdx == 5);
			Schedule.Add(Item);
		}
	}

	// Special Experiment A: UE 5.9 MegaLights vs VSM (15 overlapping shadow-casting lights @ Cam06)
	{
		FCaptureItem VSM;
		VSM.Key = TEXT("Special:Stress15_VSM");
		VSM.TierName = TEXT("Stress15_VSM");
		VSM.CamIndex = 6;
		VSM.RelativeImagePath = TEXT("Special/01_Cam06_Stress15_VSM.png");
		VSM.Mode = 1;
		Schedule.Add(VSM);

		FCaptureItem ML;
		ML.Key = TEXT("Special:Stress15_MegaLights");
		ML.TierName = TEXT("Stress15_MegaLights");
		ML.CamIndex = 6;
		ML.RelativeImagePath = TEXT("Special/02_Cam06_Stress15_MegaLights.png");
		ML.Mode = 2;
		Schedule.Add(ML);
	}

	// Special Experiment B: VSM Cached Pages Visualization (WPO disable 0 vs 1800 @ Cam04)
	{
		FCaptureItem Uncached;
		Uncached.Key = TEXT("Special:VSM_Uncached_Baseline");
		Uncached.TierName = TEXT("VSM_Uncached");
		Uncached.CamIndex = 4;
		Uncached.RelativeImagePath = TEXT("Special/03_VSM_Uncached_Baseline.png");
		Uncached.Mode = 3;
		Schedule.Add(Uncached);

		FCaptureItem Cached;
		Cached.Key = TEXT("Special:VSM_Cached_Optimized");
		Cached.TierName = TEXT("VSM_Cached");
		Cached.CamIndex = 4;
		Cached.RelativeImagePath = TEXT("Special/04_VSM_Cached_Optimized.png");
		Cached.Mode = 4;
		Schedule.Add(Cached);
	}
}

void UWork3PerfGateSubsystem::SpawnStressLights(bool bEnable)
{
	UWorld* World = GetWorld();
	if (!World)
	{
		return;
	}

	for (TWeakObjectPtr<APointLight>& LP : StressLights)
	{
		if (APointLight* L = LP.Get())
		{
			L->Destroy();
		}
	}
	StressLights.Reset();

	if (!bEnable)
	{
		return;
	}

	// 8 overlapping warm shadow-casting point lights around ShowcaseCam_06 courtyard stress zone
	const FVector StressPositions[] = {
		FVector(420.0f, -120.0f, 210.0f),
		FVector(520.0f,  110.0f, 220.0f),
		FVector(640.0f, -160.0f, 240.0f),
		FVector(740.0f,  130.0f, 250.0f),
		FVector(820.0f,  -40.0f, 260.0f),
		FVector(920.0f,   95.0f, 270.0f),
		FVector(1020.0f,-100.0f, 285.0f),
		FVector(1140.0f,  60.0f, 300.0f)
	};

	FActorSpawnParameters Params;
	Params.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
	for (int32 i = 0; i < UE_ARRAY_COUNT(StressPositions); ++i)
	{
		APointLight* PL = World->SpawnActor<APointLight>(StressPositions[i], FRotator::ZeroRotator, Params);
		if (PL && PL->PointLightComponent)
		{
#if WITH_EDITOR
			PL->SetActorLabel(*FString::Printf(TEXT("Work3_StressLight_%02d"), i + 1));
#endif
			PL->Tags.Add(*FString::Printf(TEXT("Work3_StressLight_%02d"), i + 1));
			UPointLightComponent* C = PL->PointLightComponent;
			C->SetMobility(EComponentMobility::Movable);
			C->SetIntensityUnits(ELightUnits::Candelas);
			C->SetIntensity(22.0f);
			C->SetAttenuationRadius(780.0f);
			C->SetSourceRadius(16.0f);
			C->SetLightColor(FLinearColor(1.0f, 0.58f + (i % 3) * 0.08f, 0.24f));
			C->SetCastShadows(true);
			C->SetCastVolumetricShadow(true);
			StressLights.Add(PL);
		}
	}
}

void UWork3PerfGateSubsystem::SetRippleFadeEnd(float Value)
{
	if (WeatherMPC && GetWorld())
	{
		UKismetMaterialLibrary::SetScalarParameterValue(GetWorld(), WeatherMPC, TEXT("RippleDistanceFadeEnd"), Value);
	}
}

void UWork3PerfGateSubsystem::ApplyPerfTier(EWork3PerfTier Tier)
{
	DiscoverSceneResources();
	ApplyStandardTierInternal(Tier);
}

void UWork3PerfGateSubsystem::ApplyStress15Mode(bool bMegaLights)
{
	DiscoverSceneResources();
	ApplySpecialModeInternal(bMegaLights ? 2 : 1);
}

void UWork3PerfGateSubsystem::RestoreToHighDefaults()
{
	DiscoverSceneResources();
	ApplyStandardTierInternal(EWork3PerfTier::High);
}

void UWork3PerfGateSubsystem::ApplyStandardTierInternal(EWork3PerfTier Tier)
{
	UWorld* World = GetWorld();
	APlayerController* PC = World ? World->GetFirstPlayerController() : nullptr;
	UWeatherSystemSubsystem* WeatherSub = World ? World->GetSubsystem<UWeatherSystemSubsystem>() : nullptr;
	if (!PC)
	{
		return;
	}

	auto Exec = [PC](const TCHAR* Cmd)
	{
		PC->ConsoleCommand(Cmd);
	};

	// Always clear VSM visualization & MegaLights override before applying standard tier
	if (UGameViewportClient* GVC = World->GetGameViewport())
	{
		GVC->EngineShowFlags.SetVisualizeVirtualShadowMap(false);
		GVC->SetCurrentVirtualShadowMapVisualizationMode(NAME_None);
	}
	Exec(TEXT("r.Shadow.Virtual.Visualize.ShowCachedPagesOnly 0"));
	Exec(TEXT("r.MegaLights.Allowed 0"));
	Exec(TEXT("r.MegaLights.EnableForProject 0"));
	if (UnboundPPV.IsValid())
	{
		UnboundPPV->Settings.bOverride_bMegaLights = true;
		UnboundPPV->Settings.bMegaLights = false;
	}

	if (Tier == EWork3PerfTier::Baseline_Unoptimized)
	{
		// Deliberate unoptimized artist-first baseline:
		// 100% res, WPO disable=0, all ferns cast VSM shadows, 15 shadow-casting overlapping lights, 8x dense VolumetricFog
		SpawnStressLights(true);
		for (int32 i = 0; i < BasePointLights.Num(); ++i)
		{
			if (APointLight* PL = BasePointLights[i].Get())
			{
				if (UPointLightComponent* C = PL->PointLightComponent)
				{
					C->SetCastShadows(true);
					C->SetAttenuationRadius(OrigLightAttenRadius[i] * 1.45f);
				}
			}
		}
		for (TWeakObjectPtr<UHierarchicalInstancedStaticMeshComponent>& HP : FoliageHISMs)
		{
			if (UHierarchicalInstancedStaticMeshComponent* HISM = HP.Get())
			{
				HISM->SetWorldPositionOffsetDisableDistance(0);
				HISM->SetCastShadow(true);
				HISM->MarkRenderStateDirty();
			}
		}
		SetRippleFadeEnd(99999.0f);
		if (WeatherSub) WeatherSub->SetMaterialQualityLevel(2);
		Exec(TEXT("r.ScreenPercentage 100"));
		Exec(TEXT("r.DynamicGlobalIlluminationMethod 1"));
		Exec(TEXT("r.ReflectionMethod 1"));
		Exec(TEXT("r.Lumen.ScreenProbeGather.DownsampleFactor 16"));
		Exec(TEXT("r.Lumen.Reflections.DownsampleFactor 1"));
		Exec(TEXT("r.Shadow.Virtual.ResolutionLodBiasLocal -1.0"));
		Exec(TEXT("r.Shadow.Virtual.ResolutionLodBiasDirectional -0.5"));
		Exec(TEXT("r.Shadow.Virtual.SMRT.RayCountLocal 8"));
		Exec(TEXT("r.Shadow.Virtual.SMRT.RayCountDirectional 8"));
		Exec(TEXT("r.Shadow.Virtual.MaxPhysicalPages 4096"));
		Exec(TEXT("r.VolumetricFog 1"));
		Exec(TEXT("r.VolumetricFog.GridPixelSize 8"));
		Exec(TEXT("r.VolumetricFog.GridSizeZ 128"));
	}
	else if (Tier == EWork3PerfTier::High)
	{
		// Optimized High (Main Showcase Tier, target <= 16.67 ms / >= 60 FPS)
		RestoreSceneDefaults();
		SetRippleFadeEnd(1800.0f);
		if (WeatherSub) WeatherSub->SetMaterialQualityLevel(2);
		Exec(TEXT("r.ScreenPercentage 75"));
		Exec(TEXT("r.DynamicGlobalIlluminationMethod 1"));
		Exec(TEXT("r.ReflectionMethod 1"));
		Exec(TEXT("r.Lumen.ScreenProbeGather.DownsampleFactor 16"));
		Exec(TEXT("r.Lumen.Reflections.DownsampleFactor 2"));
		Exec(TEXT("r.Shadow.Virtual.ResolutionLodBiasLocal 0.5"));
		Exec(TEXT("r.Shadow.Virtual.ResolutionLodBiasDirectional 0.0"));
		Exec(TEXT("r.Shadow.Virtual.SMRT.RayCountLocal 4"));
		Exec(TEXT("r.Shadow.Virtual.SMRT.RayCountDirectional 6"));
		Exec(TEXT("r.Shadow.Virtual.MaxPhysicalPages 2048"));
		Exec(TEXT("r.VolumetricFog 1"));
		Exec(TEXT("r.VolumetricFog.GridPixelSize 16"));
		Exec(TEXT("r.VolumetricFog.GridSizeZ 64"));
	}
	else if (Tier == EWork3PerfTier::Mid)
	{
		// Smooth Mid Tier (target <= 11.11 ms / >= 90 FPS)
		RestoreSceneDefaults();
		SetRippleFadeEnd(1200.0f);
		if (WeatherSub) WeatherSub->SetMaterialQualityLevel(1);
		Exec(TEXT("r.ScreenPercentage 67"));
		Exec(TEXT("r.DynamicGlobalIlluminationMethod 1"));
		Exec(TEXT("r.ReflectionMethod 2"));
		Exec(TEXT("r.Lumen.ScreenProbeGather.DownsampleFactor 32"));
		Exec(TEXT("r.Shadow.Virtual.ResolutionLodBiasLocal 1.5"));
		Exec(TEXT("r.Shadow.Virtual.ResolutionLodBiasDirectional 0.75"));
		Exec(TEXT("r.Shadow.Virtual.SMRT.RayCountLocal 2"));
		Exec(TEXT("r.Shadow.Virtual.SMRT.RayCountDirectional 4"));
		Exec(TEXT("r.Shadow.Virtual.MaxPhysicalPages 1536"));
		Exec(TEXT("r.VolumetricFog 1"));
		Exec(TEXT("r.VolumetricFog.GridPixelSize 24"));
		Exec(TEXT("r.VolumetricFog.GridSizeZ 48"));
	}
	else // Low
	{
		// Low Reference Tier (target <= 8.33 ms / >= 120 FPS)
		RestoreSceneDefaults();
		SetRippleFadeEnd(600.0f);
		if (WeatherSub) WeatherSub->SetMaterialQualityLevel(0);
		Exec(TEXT("r.ScreenPercentage 58"));
		Exec(TEXT("r.DynamicGlobalIlluminationMethod 0"));
		Exec(TEXT("r.ReflectionMethod 2"));
		Exec(TEXT("r.Shadow.Virtual.ResolutionLodBiasLocal 2.5"));
		Exec(TEXT("r.Shadow.Virtual.ResolutionLodBiasDirectional 1.5"));
		Exec(TEXT("r.Shadow.Virtual.SMRT.RayCountLocal 1"));
		Exec(TEXT("r.Shadow.Virtual.SMRT.RayCountDirectional 2"));
		Exec(TEXT("r.Shadow.Virtual.MaxPhysicalPages 1024"));
		Exec(TEXT("r.VolumetricFog 0"));
	}

	UE_LOG(LogWork3PerfGate, Display, TEXT("[Work3Tier] Applied %s"), *GetTierName(Tier));
}

void UWork3PerfGateSubsystem::ApplySpecialModeInternal(int32 SpecialMode)
{
	UWorld* World = GetWorld();
	APlayerController* PC = World ? World->GetFirstPlayerController() : nullptr;
	UWeatherSystemSubsystem* WeatherSub = World ? World->GetSubsystem<UWeatherSystemSubsystem>() : nullptr;
	if (!PC)
	{
		return;
	}
	auto Exec = [PC](const TCHAR* Cmd) { PC->ConsoleCommand(Cmd); };

	if (SpecialMode == 1 || SpecialMode == 2)
	{
		// Experiment A: 15 shadow-casting lights @ Cam06 (VSM vs UE 5.9 MegaLights)
		RestoreSceneDefaults();
		SpawnStressLights(true);
		for (int32 i = 0; i < BasePointLights.Num(); ++i)
		{
			if (APointLight* PL = BasePointLights[i].Get())
			{
				if (UPointLightComponent* C = PL->PointLightComponent)
				{
					C->SetCastShadows(true);
					C->SetAttenuationRadius(OrigLightAttenRadius[i] * 1.25f);
				}
			}
		}
		if (WeatherSub) WeatherSub->SetMaterialQualityLevel(2);
		Exec(TEXT("r.ScreenPercentage 100"));
		Exec(TEXT("r.DynamicGlobalIlluminationMethod 1"));
		Exec(TEXT("r.ReflectionMethod 1"));
		Exec(TEXT("r.VolumetricFog 1"));
		Exec(TEXT("r.VolumetricFog.GridPixelSize 16"));
		Exec(TEXT("r.VolumetricFog.GridSizeZ 64"));
		if (UGameViewportClient* GVC = World->GetGameViewport())
		{
			GVC->EngineShowFlags.SetVisualizeVirtualShadowMap(false);
			GVC->SetCurrentVirtualShadowMapVisualizationMode(NAME_None);
		}
		Exec(TEXT("r.Shadow.Virtual.Visualize.ShowCachedPagesOnly 0"));

		const bool bMegaLights = (SpecialMode == 2);
		Exec(bMegaLights ? TEXT("r.MegaLights.EnableForProject 1") : TEXT("r.MegaLights.EnableForProject 0"));
		Exec(bMegaLights ? TEXT("r.MegaLights.Allowed 1") : TEXT("r.MegaLights.Allowed 0"));
		if (bMegaLights)
		{
			Exec(TEXT("r.MegaLights.NumSamplesPerPixel 4"));
			Exec(TEXT("r.MegaLights.DownsampleMode 2"));
		}
		if (UnboundPPV.IsValid())
		{
			UnboundPPV->Settings.bOverride_bMegaLights = true;
			UnboundPPV->Settings.bMegaLights = bMegaLights;
		}
		UE_LOG(LogWork3PerfGate, Display, TEXT("[Work3Special] Stress15 %s"), bMegaLights ? TEXT("MegaLights=ON") : TEXT("VSM_Traditional"));
	}
	else if (SpecialMode == 3 || SpecialMode == 4)
	{
		// Experiment B: VSM Cached Pages Visualization (WPO disable 0 + fern shadows vs 1800 + no fern shadow)
		RestoreSceneDefaults();
		if (WeatherSub) WeatherSub->SetMaterialQualityLevel(2);
		Exec(TEXT("r.MegaLights.Allowed 0"));
		Exec(TEXT("r.MegaLights.EnableForProject 0"));
		if (UnboundPPV.IsValid())
		{
			UnboundPPV->Settings.bOverride_bMegaLights = true;
			UnboundPPV->Settings.bMegaLights = false;
		}
		Exec(TEXT("r.ScreenPercentage 100"));
		Exec(TEXT("r.Shadow.Virtual.ResolutionLodBiasLocal 0.5"));

		const bool bUncached = (SpecialMode == 3);
		for (int32 i = 0; i < FoliageHISMs.Num(); ++i)
		{
			if (UHierarchicalInstancedStaticMeshComponent* HISM = FoliageHISMs[i].Get())
			{
				HISM->SetWorldPositionOffsetDisableDistance(bUncached ? 0 : 1800);
				HISM->SetCastShadow(bUncached ? true : OrigHISMCastShadow[i]);
				HISM->MarkRenderStateDirty();
			}
		}
		Exec(TEXT("r.Shadow.Virtual.Visualize.Layout 0"));
		Exec(TEXT("r.Shadow.Virtual.Visualize.LightName Light_MoonKey"));
		Exec(TEXT("r.Shadow.Virtual.Visualize.ShowCachedPagesOnly 0"));
		if (UGameViewportClient* GVC = World->GetGameViewport())
		{
			GVC->EngineShowFlags.SetVisualizeVirtualShadowMap(true);
			GVC->SetCurrentVirtualShadowMapVisualizationMode(FName(TEXT("cache")));
		}
		UE_LOG(LogWork3PerfGate, Display, TEXT("[Work3Special] VSM Cache Visualize %s"), bUncached ? TEXT("Uncached_Baseline") : TEXT("Cached_Optimized"));
	}
}

void UWork3PerfGateSubsystem::RestoreSceneDefaults()
{
	SpawnStressLights(false);
	for (int32 i = 0; i < BasePointLights.Num(); ++i)
	{
		if (APointLight* PL = BasePointLights[i].Get())
		{
			if (UPointLightComponent* C = PL->PointLightComponent)
			{
				C->SetCastShadows(OrigLightCastShadow[i]);
				C->SetAttenuationRadius(OrigLightAttenRadius[i]);
			}
		}
	}
	for (int32 i = 0; i < FoliageHISMs.Num(); ++i)
	{
		if (UHierarchicalInstancedStaticMeshComponent* HISM = FoliageHISMs[i].Get())
		{
			HISM->SetWorldPositionOffsetDisableDistance(OrigHISMWPODisable[i]);
			HISM->SetCastShadow(OrigHISMCastShadow[i]);
			HISM->MarkRenderStateDirty();
		}
	}
	SetRippleFadeEnd(1800.0f);
	if (UnboundPPV.IsValid())
	{
		UnboundPPV->Settings.bOverride_bMegaLights = true;
		UnboundPPV->Settings.bMegaLights = false;
	}
}

void UWork3PerfGateSubsystem::RecordTelemetrySample(const FCaptureItem& Item)
{
	FTelemetrySample S;
	S.Key = Item.Key;
	S.TierName = Item.TierName;
	S.CamIndex = Item.CamIndex;
	S.SmoothedGPUMs = SmoothedGPUMs;
	S.SmoothedFrameMs = SmoothedFrameMs;
	S.SmoothedFPS = SmoothedFPS;
	S.bScanEnabled = Item.bEnableScan;

	if (GDynamicRHI)
	{
		FTextureMemoryStats MemStats;
		RHIGetTextureMemoryStats(MemStats);
		constexpr double ToMB = 1.0 / (1024.0 * 1024.0);
		S.StreamingVRAM_MB = static_cast<float>(MemStats.StreamingMemorySize * ToMB);
		S.NonStreamingVRAM_MB = static_cast<float>(MemStats.NonStreamingMemorySize * ToMB);
		S.TexturePool_MB = static_cast<float>(MemStats.TexturePoolSize * ToMB);
		S.DedicatedVRAM_MB = static_cast<float>(MemStats.DedicatedVideoMemory * ToMB);
	}
	RecordedSamples.Add(S);
}

void UWork3PerfGateSubsystem::WriteRawTelemetryJson()
{
	TSharedRef<FJsonObject> Root = MakeShared<FJsonObject>();
	Root->SetStringField(TEXT("engine_version"), TEXT("5.9.0"));
	Root->SetStringField(TEXT("gpu_adapter"), GRHIAdapterName);
	Root->SetStringField(TEXT("output_resolution"), TEXT("1920x1080"));
	Root->SetNumberField(TEXT("base_point_lights"), BasePointLights.Num());
	Root->SetNumberField(TEXT("foliage_hism_count"), FoliageHISMs.Num());

	TArray<TSharedPtr<FJsonValue>> Arr;
	for (const FTelemetrySample& S : RecordedSamples)
	{
		TSharedRef<FJsonObject> Obj = MakeShared<FJsonObject>();
		Obj->SetStringField(TEXT("key"), S.Key);
		Obj->SetStringField(TEXT("tier"), S.TierName);
		Obj->SetNumberField(TEXT("cam_index"), S.CamIndex);
		Obj->SetNumberField(TEXT("smoothed_gpu_ms"), S.SmoothedGPUMs);
		Obj->SetNumberField(TEXT("smoothed_frame_ms"), S.SmoothedFrameMs);
		Obj->SetNumberField(TEXT("smoothed_fps"), S.SmoothedFPS);
		Obj->SetNumberField(TEXT("streaming_vram_mb"), S.StreamingVRAM_MB);
		Obj->SetNumberField(TEXT("non_streaming_vram_mb"), S.NonStreamingVRAM_MB);
		Obj->SetNumberField(TEXT("texture_pool_mb"), S.TexturePool_MB);
		Obj->SetNumberField(TEXT("dedicated_vram_mb"), S.DedicatedVRAM_MB);
		Obj->SetBoolField(TEXT("scan_enabled"), S.bScanEnabled);
		Arr.Add(MakeShared<FJsonValueObject>(Obj));
	}
	Root->SetArrayField(TEXT("samples"), Arr);

	FString JsonStr;
	TSharedRef<TJsonWriter<>> Writer = TJsonWriterFactory<>::Create(&JsonStr);
	FJsonSerializer::Serialize(Root, Writer);
	const FString OutPath = Work3OutputDir / TEXT("work3_raw_telemetry.json");
	FFileHelper::SaveStringToFile(JsonStr, *OutPath, FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM);
	UE_LOG(LogWork3PerfGate, Display, TEXT("Saved work3_raw_telemetry.json -> %s (%d samples)"), *OutPath, RecordedSamples.Num());
}

void UWork3PerfGateSubsystem::Tick(float DeltaTime)
{
	if (DeltaTime > SMALL_NUMBER)
	{
		const float InstFrameMs = DeltaTime * 1000.0f;
		SmoothedFrameMs = FMath::Lerp(SmoothedFrameMs, InstFrameMs, 0.12f);
		SmoothedFPS = 1000.0f / FMath::Max(SmoothedFrameMs, 0.1f);
	}
	const uint32 GPUCycles = RHIGetGPUFrameCycles();
	if (GPUCycles > 0)
	{
		const float InstGPUMs = FPlatformTime::ToMilliseconds(GPUCycles);
		if (InstGPUMs > 0.1f && InstGPUMs < 250.0f)
		{
			SmoothedGPUMs = FMath::Lerp(SmoothedGPUMs, InstGPUMs, 0.15f);
		}
	}

	// Support manual runtime tier switching via CVar r.Work3.PerfTier
	const int32 DesiredCVar = CVarWork3PerfTier.GetValueOnGameThread();
	if (!bDualGateEnabled && DesiredCVar != LastManualTierCVar && DesiredCVar >= 0 && DesiredCVar <= 3)
	{
		LastManualTierCVar = DesiredCVar;
		ApplyPerfTier(static_cast<EWork3PerfTier>(DesiredCVar));
	}

	if (bDualGateEnabled && !bFinished)
	{
		UpdateAutomation();
	}
}

void UWork3PerfGateSubsystem::UpdateAutomation()
{
	if (WaitFrames > 0)
	{
		--WaitFrames;
		return;
	}

	UWorld* World = GetWorld();
	APlayerController* PC = World ? World->GetFirstPlayerController() : nullptr;
	UWeatherSystemSubsystem* WeatherSub = World ? World->GetSubsystem<UWeatherSystemSubsystem>() : nullptr;
	UTacticalScanSubsystem* ScanSub = World ? World->GetSubsystem<UTacticalScanSubsystem>() : nullptr;
	if (!PC || !WeatherSub)
	{
		return;
	}

	// One-time global setup
	if (CurrentItemIdx == -1)
	{
		PC->ConsoleCommand(TEXT("r.MotionBlurQuality 0"));
		PC->ConsoleCommand(TEXT("r.Shadow.Virtual.AllowScreenOverflowMessages 0"));
		PC->ConsoleCommand(TEXT("DisableAllScreenMessages"));
		PC->ConsoleCommand(TEXT("r.EyeAdaptation.MethodOverride 2"));
		PC->ConsoleCommand(TEXT("r.ExposureOffset 0.15"));
		if (APawn* Pawn = PC->GetPawn())
		{
			Pawn->SetActorLocation(FVector(-780.0f, 0.0f, 92.0f), false, nullptr, ETeleportType::TeleportPhysics);
		}
		WeatherSub->ApplyPreset(EWeatherPreset::Storm, true);
		WeatherSub->SetDebugView(EWeatherDebugView::FinalLit);
		WeatherSub->SetHUDVisible(false);
		CurrentItemIdx = 0;
		SubStep = 0;
		WaitFrames = 20;
		return;
	}

	if (CurrentItemIdx >= Schedule.Num())
	{
		if (UGameViewportClient* GVC = World->GetGameViewport())
		{
			GVC->EngineShowFlags.SetVisualizeVirtualShadowMap(false);
			GVC->SetCurrentVirtualShadowMapVisualizationMode(NAME_None);
		}
		PC->ConsoleCommand(TEXT("r.Shadow.Virtual.Visualize.ShowCachedPagesOnly 0"));
		PC->ConsoleCommand(TEXT("r.MegaLights.Allowed 0"));
		PC->ConsoleCommand(TEXT("r.MegaLights.EnableForProject 0"));
		RestoreSceneDefaults();
		if (ScanSub) ScanSub->StopScan();
		WriteRawTelemetryJson();
		bFinished = true;
		UE_LOG(LogWork3PerfGate, Display, TEXT("[Work3DualGate] Completed all %d captures. Exiting cleanly."), Schedule.Num());
		FPlatformMisc::RequestExit(false);
		return;
	}

	const FCaptureItem& Item = Schedule[CurrentItemIdx];

	if (SubStep == 0)
	{
		// Apply tier or special mode + camera + optional TacticalScanPass
		if (Item.Mode == 0)
		{
			EWork3PerfTier Tier = EWork3PerfTier::High;
			if (Item.TierName == TEXT("Baseline_Unoptimized")) Tier = EWork3PerfTier::Baseline_Unoptimized;
			else if (Item.TierName == TEXT("Mid")) Tier = EWork3PerfTier::Mid;
			else if (Item.TierName == TEXT("Low")) Tier = EWork3PerfTier::Low;
			ApplyStandardTierInternal(Tier);
		}
		else
		{
			ApplySpecialModeInternal(Item.Mode);
		}

		WeatherSub->SwitchToCameraIndex(Item.CamIndex);
		WeatherSub->SetHUDVisible(false);

		if (ScanSub)
		{
			if (Item.bEnableScan)
			{
				ScanSub->SetScanFrozenState(FVector(210.0f, 0.0f, 20.0f), 1180.0f, ETacticalScanMode::RDG_SVE, ETacticalScanDebugMode::Composite);
			}
			else
			{
				ScanSub->StopScan();
			}
		}

		SubStep = 1;
		WaitFrames = (Item.Mode == 2) ? 45 : 32; // extra warmup frames for MegaLights history accumulation
	}
	else if (SubStep == 1)
	{
		// Shoot clean screenshot & record pre-readback steady GPU ms + VRAM
		RecordTelemetrySample(Item);
		const FString FullPath = Work3OutputDir / Item.RelativeImagePath;
		FScreenshotRequest::RequestScreenshot(FullPath, false, false);
		UE_LOG(LogWork3PerfGate, Display, TEXT("[Work3DualGate] (%d/%d) Shot %s (GPU=%.2f ms, FPS=%.1f)"),
			CurrentItemIdx + 1, Schedule.Num(), *Item.Key, SmoothedGPUMs, SmoothedFPS);
		SubStep = 2;
		WaitFrames = 10;
	}
	else if (SubStep == 2)
	{
		UE_LOG(LogWork3PerfGate, Display, TEXT("=== WORK3_PROFILEGPU:%s ==="), *Item.Key);
		PC->ConsoleCommand(TEXT("r.ProfileGPU.ShowLeafEvents 1"));
		PC->ConsoleCommand(TEXT("ProfileGPU"));
		UE_LOG(LogWork3PerfGate, Display, TEXT("=== WORK3_PROFILEGPU_END:%s ==="), *Item.Key);
		SubStep = 0;
		++CurrentItemIdx;
		WaitFrames = 24;
	}
}

FString UWork3PerfGateSubsystem::GetTierName(EWork3PerfTier Tier)
{
	switch (Tier)
	{
	case EWork3PerfTier::Baseline_Unoptimized: return TEXT("Baseline_Unoptimized");
	case EWork3PerfTier::High: return TEXT("High");
	case EWork3PerfTier::Mid: return TEXT("Mid");
	case EWork3PerfTier::Low: return TEXT("Low");
	default: return TEXT("Unknown");
	}
}
