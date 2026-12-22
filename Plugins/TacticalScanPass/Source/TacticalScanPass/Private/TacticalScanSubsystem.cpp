// Copyright (c) 2026 Huang Jian. MIT License.

#include "TacticalScanSubsystem.h"

#include "Camera/CameraActor.h"
#include "Engine/PostProcessVolume.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "GameFramework/Pawn.h"
#include "GameFramework/PlayerController.h"
#include "GlobalShader.h"
#include "Kismet/KismetMaterialLibrary.h"
#include "Materials/MaterialInterface.h"
#include "Materials/MaterialParameterCollection.h"
#include "SceneViewExtension.h"
#include "TacticalScanPassModule.h"
#include "TacticalScanSceneViewExtension.h"
#include "TacticalScanShaders.h"

namespace TacticalScanMPCNames
{
	static const FName OriginWS(TEXT("OriginWS"));
	static const FName WaveColor(TEXT("WaveColor"));
	static const FName EdgeColor(TEXT("EdgeColor"));
	static const FName StencilColor1(TEXT("StencilColor1"));
	static const FName StencilColor2(TEXT("StencilColor2"));
	static const FName StencilColor3(TEXT("StencilColor3"));
	static const FName CurrentRadius(TEXT("CurrentRadius"));
	static const FName MaxRadius(TEXT("MaxRadius"));
	static const FName BandWidth(TEXT("BandWidth"));
	static const FName TrailWidth(TEXT("TrailWidth"));
	static const FName EdgeIntensity(TEXT("EdgeIntensity"));
	static const FName DepthEdgeThreshold(TEXT("DepthEdgeThreshold"));
	static const FName NormalEdgeThreshold(TEXT("NormalEdgeThreshold"));
	static const FName GridSpacingCm(TEXT("GridSpacingCm"));
	static const FName GridIntensity(TEXT("GridIntensity"));
	static const FName MaxEdgeFadeDistance(TEXT("MaxEdgeFadeDistance"));
	static const FName WaveHDRIntensity(TEXT("WaveHDRIntensity"));
	static const FName DebugMode(TEXT("DebugMode"));
	static const FName Enabled(TEXT("Enabled"));
}

void UTacticalScanSubsystem::Initialize(FSubsystemCollectionBase& Collection)
{
	Super::Initialize(Collection);
	Snapshot = FTacticalScanRenderSnapshot();
	Snapshot.bEnabled = false;
	Snapshot.Mode = ETacticalScanMode::RDG_SVE;
}

void UTacticalScanSubsystem::OnWorldBeginPlay(UWorld& InWorld)
{
	Super::OnWorldBeginPlay(InWorld);

	if (InWorld.IsGameWorld())
	{
		ViewExtension = FSceneViewExtensions::NewExtension<FTacticalScanSceneViewExtension>(&InWorld);
		FindPPMResources();
		PushSnapshotToRendererAndPPM();
		UE_LOG(LogTacticalScanPass, Display, TEXT("TacticalScanPass SVE registered for world '%s'."), *InWorld.GetName());
	}
}

void UTacticalScanSubsystem::Deinitialize()
{
	SetPPMBlendableWeight(0.0f);
	if (ViewExtension.IsValid())
	{
		ViewExtension->MarkInactive_GameThread();
		ViewExtension.Reset();
	}
	Super::Deinitialize();
}

TStatId UTacticalScanSubsystem::GetStatId() const
{
	RETURN_QUICK_DECLARE_CYCLE_STAT(UTacticalScanSubsystem, STATGROUP_Tickables);
}

void UTacticalScanSubsystem::Tick(float DeltaTime)
{
	if (!Snapshot.bEnabled || Snapshot.Mode == ETacticalScanMode::Off)
	{
		return;
	}

	if (!Snapshot.bFrozen)
	{
		PulseElapsed += DeltaTime;
		const float Alpha = FMath::Clamp(PulseElapsed / FMath::Max(PulseDuration, 0.25f), 0.0f, 1.0f);
		// Ease-out cubic for punchy initial expansion then smooth deceleration
		const float Eased = 1.0f - FMath::Pow(1.0f - Alpha, 2.2f);
		Snapshot.CurrentRadius = Eased * Snapshot.MaxRadius;

		if (Alpha >= 1.0f)
		{
			Snapshot.bEnabled = false;
			Snapshot.CurrentRadius = 0.0f;
		}
		PushSnapshotToRendererAndPPM();
	}
}

FVector UTacticalScanSubsystem::ComputeDefaultOriginWS() const
{
	const UWorld* World = GetWorld();
	if (!World)
	{
		return FVector::ZeroVector;
	}

	if (const APlayerController* PC = World->GetFirstPlayerController())
	{
		AActor* ViewTarget = PC->GetViewTarget();
		if (ViewTarget && Cast<ACameraActor>(ViewTarget))
		{
			// From showcase camera, emit slightly ahead and lower so ground wave is immediately framed
			const FVector Loc = ViewTarget->GetActorLocation();
			const FVector Fwd = ViewTarget->GetActorForwardVector();
			return FVector(Loc.X + Fwd.X * 160.0f, Loc.Y + Fwd.Y * 160.0f, FMath::Max(Loc.Z - 110.0f, 10.0f));
		}
		if (const APawn* Pawn = PC->GetPawn())
		{
			return Pawn->GetActorLocation() + FVector(0.0f, 0.0f, 20.0f);
		}
	}
	return FVector(0.0f, 0.0f, 20.0f);
}

void UTacticalScanSubsystem::TriggerScanPulseFromActiveView(float DurationSec)
{
	TriggerScanPulse(ComputeDefaultOriginWS(), DurationSec);
}

void UTacticalScanSubsystem::TriggerScanPulse(const FVector& OriginWS, float DurationSec)
{
	if (Snapshot.Mode == ETacticalScanMode::Off)
	{
		Snapshot.Mode = ETacticalScanMode::RDG_SVE;
	}
	Snapshot.bEnabled = true;
	Snapshot.bFrozen = false;
	Snapshot.OriginWS = OriginWS;
	Snapshot.CurrentRadius = 40.0f;
	PulseElapsed = 0.0f;
	PulseDuration = FMath::Max(DurationSec, 0.3f);
	PushSnapshotToRendererAndPPM();
	UE_LOG(LogTacticalScanPass, Display, TEXT("Triggered TacticalScan pulse at (%.1f, %.1f, %.1f), Mode=%s"),
		OriginWS.X, OriginWS.Y, OriginWS.Z, *GetModeName(Snapshot.Mode));
}

void UTacticalScanSubsystem::SetScanFrozenState(
	const FVector& OriginWS,
	float FixedRadiusCm,
	ETacticalScanMode InMode,
	ETacticalScanDebugMode InDebugMode)
{
	Snapshot.OriginWS = OriginWS;
	Snapshot.CurrentRadius = FMath::Max(FixedRadiusCm, 0.0f);
	Snapshot.Mode = InMode;
	Snapshot.DebugMode = InDebugMode;
	Snapshot.bFrozen = true;
	Snapshot.bEnabled = (InMode != ETacticalScanMode::Off) && (FixedRadiusCm > 1.0f);
	PushSnapshotToRendererAndPPM();
}

void UTacticalScanSubsystem::StopScan()
{
	Snapshot.bEnabled = false;
	Snapshot.bFrozen = false;
	Snapshot.CurrentRadius = 0.0f;
	PushSnapshotToRendererAndPPM();
}

void UTacticalScanSubsystem::SetScanMode(ETacticalScanMode NewMode)
{
	Snapshot.Mode = NewMode;
	if (NewMode == ETacticalScanMode::Off)
	{
		Snapshot.bEnabled = false;
	}
	else if (Snapshot.CurrentRadius > 1.0f)
	{
		Snapshot.bEnabled = true;
	}
	PushSnapshotToRendererAndPPM();
}

void UTacticalScanSubsystem::CycleScanMode()
{
	const ETacticalScanMode NextMode = (Snapshot.Mode == ETacticalScanMode::RDG_SVE)
		? ETacticalScanMode::PostProcessMaterial
		: ((Snapshot.Mode == ETacticalScanMode::PostProcessMaterial) ? ETacticalScanMode::Off : ETacticalScanMode::RDG_SVE);
	SetScanMode(NextMode);
	UE_LOG(LogTacticalScanPass, Display, TEXT("Switched TacticalScan mode -> %s"), *GetModeName(NextMode));
}

void UTacticalScanSubsystem::SetDebugMode(ETacticalScanDebugMode NewDebugMode)
{
	Snapshot.DebugMode = NewDebugMode;
	PushSnapshotToRendererAndPPM();
}

void UTacticalScanSubsystem::CycleDebugMode()
{
	const uint8 NextIdx = (static_cast<uint8>(Snapshot.DebugMode) + 1) % 4;
	SetDebugMode(static_cast<ETacticalScanDebugMode>(NextIdx));
}

void UTacticalScanSubsystem::ToggleFreeze()
{
	if (!Snapshot.bEnabled && Snapshot.CurrentRadius <= 1.0f)
	{
		SetScanFrozenState(ComputeDefaultOriginWS(), 950.0f,
			(Snapshot.Mode == ETacticalScanMode::Off) ? ETacticalScanMode::RDG_SVE : Snapshot.Mode,
			Snapshot.DebugMode);
		return;
	}
	Snapshot.bFrozen = !Snapshot.bFrozen;
	PushSnapshotToRendererAndPPM();
}

void UTacticalScanSubsystem::FindPPMResources()
{
	if (bPPMResourcesSearched)
	{
		return;
	}
	bPPMResourcesSearched = true;

	ScanMPC = LoadObject<UMaterialParameterCollection>(
		nullptr, TEXT("/Game/MyRenderTech/Materials/MPC_TacticalScan.MPC_TacticalScan"));
	ScanPPMaterial = LoadObject<UMaterialInterface>(
		nullptr, TEXT("/Game/MyRenderTech/Materials/M_PP_TacticalScan.M_PP_TacticalScan"));

	UWorld* World = GetWorld();
	if (World)
	{
		for (TActorIterator<APostProcessVolume> It(World); It; ++It)
		{
			if (It->bUnbound)
			{
				TargetPPV = *It;
				break;
			}
		}
	}

	// Ensure M_PP_TacticalScan is registered in PPV blendables so weight can toggle cleanly at runtime
	if (TargetPPV.IsValid() && ScanPPMaterial)
	{
		bool bFound = false;
		for (const FWeightedBlendable& B : TargetPPV->Settings.WeightedBlendables.Array)
		{
			if (B.Object == ScanPPMaterial)
			{
				bFound = true;
				break;
			}
		}
		if (!bFound)
		{
			TargetPPV->Settings.WeightedBlendables.Array.Add(FWeightedBlendable(0.0f, ScanPPMaterial));
		}
	}
}

void UTacticalScanSubsystem::SetPPMBlendableWeight(float Weight)
{
	if (FMath::IsNearlyEqual(LastPPMWeight, Weight, 1e-4f))
	{
		return;
	}
	if (!TargetPPV.IsValid() || !ScanPPMaterial)
	{
		return;
	}
	for (FWeightedBlendable& B : TargetPPV->Settings.WeightedBlendables.Array)
	{
		if (B.Object == ScanPPMaterial)
		{
			B.Weight = Weight;
			LastPPMWeight = Weight;
			break;
		}
	}
}

void UTacticalScanSubsystem::PushSnapshotToRendererAndPPM()
{
	if (ViewExtension.IsValid())
	{
		ViewExtension->UpdateSnapshot_GameThread(Snapshot);
	}

	UWorld* World = GetWorld();
	if (!World || !World->IsGameWorld())
	{
		return;
	}

	FindPPMResources();

	const bool bUsePPM = Snapshot.bEnabled && Snapshot.Mode == ETacticalScanMode::PostProcessMaterial && Snapshot.CurrentRadius > 1.0f;
	SetPPMBlendableWeight(bUsePPM ? 1.0f : 0.0f);

	if (ScanMPC)
	{
		UKismetMaterialLibrary::SetVectorParameterValue(World, ScanMPC, TacticalScanMPCNames::OriginWS, FLinearColor(Snapshot.OriginWS.X, Snapshot.OriginWS.Y, Snapshot.OriginWS.Z, 1.0f));
		UKismetMaterialLibrary::SetVectorParameterValue(World, ScanMPC, TacticalScanMPCNames::WaveColor, Snapshot.WaveColor);
		UKismetMaterialLibrary::SetVectorParameterValue(World, ScanMPC, TacticalScanMPCNames::EdgeColor, Snapshot.EdgeColor);
		UKismetMaterialLibrary::SetVectorParameterValue(World, ScanMPC, TacticalScanMPCNames::StencilColor1, Snapshot.StencilColors[1]);
		UKismetMaterialLibrary::SetVectorParameterValue(World, ScanMPC, TacticalScanMPCNames::StencilColor2, Snapshot.StencilColors[2]);
		UKismetMaterialLibrary::SetVectorParameterValue(World, ScanMPC, TacticalScanMPCNames::StencilColor3, Snapshot.StencilColors[3]);

		UKismetMaterialLibrary::SetScalarParameterValue(World, ScanMPC, TacticalScanMPCNames::CurrentRadius, Snapshot.CurrentRadius);
		UKismetMaterialLibrary::SetScalarParameterValue(World, ScanMPC, TacticalScanMPCNames::MaxRadius, Snapshot.MaxRadius);
		UKismetMaterialLibrary::SetScalarParameterValue(World, ScanMPC, TacticalScanMPCNames::BandWidth, Snapshot.BandWidth);
		UKismetMaterialLibrary::SetScalarParameterValue(World, ScanMPC, TacticalScanMPCNames::TrailWidth, Snapshot.TrailWidth);
		UKismetMaterialLibrary::SetScalarParameterValue(World, ScanMPC, TacticalScanMPCNames::EdgeIntensity, Snapshot.EdgeIntensity);
		UKismetMaterialLibrary::SetScalarParameterValue(World, ScanMPC, TacticalScanMPCNames::DepthEdgeThreshold, Snapshot.DepthEdgeThreshold);
		UKismetMaterialLibrary::SetScalarParameterValue(World, ScanMPC, TacticalScanMPCNames::NormalEdgeThreshold, Snapshot.NormalEdgeThreshold);
		UKismetMaterialLibrary::SetScalarParameterValue(World, ScanMPC, TacticalScanMPCNames::GridSpacingCm, Snapshot.GridSpacingCm);
		UKismetMaterialLibrary::SetScalarParameterValue(World, ScanMPC, TacticalScanMPCNames::GridIntensity, Snapshot.GridIntensity);
		UKismetMaterialLibrary::SetScalarParameterValue(World, ScanMPC, TacticalScanMPCNames::MaxEdgeFadeDistance, Snapshot.MaxEdgeFadeDistance);
		UKismetMaterialLibrary::SetScalarParameterValue(World, ScanMPC, TacticalScanMPCNames::WaveHDRIntensity, Snapshot.WaveHDRIntensity);
		UKismetMaterialLibrary::SetScalarParameterValue(World, ScanMPC, TacticalScanMPCNames::DebugMode, static_cast<float>(Snapshot.DebugMode));
		UKismetMaterialLibrary::SetScalarParameterValue(World, ScanMPC, TacticalScanMPCNames::Enabled, bUsePPM ? 1.0f : 0.0f);
	}
}

FString UTacticalScanSubsystem::GetModeName(ETacticalScanMode Mode)
{
	switch (Mode)
	{
	case ETacticalScanMode::Off: return TEXT("关闭");
	case ETacticalScanMode::RDG_SVE: return TEXT("RDG SVE");
	case ETacticalScanMode::PostProcessMaterial: return TEXT("PP材质");
	default: return TEXT("未知");
	}
}

FString UTacticalScanSubsystem::GetDebugModeName(ETacticalScanDebugMode DebugMode)
{
	switch (DebugMode)
	{
	case ETacticalScanDebugMode::Composite: return TEXT("最终合成");
	case ETacticalScanDebugMode::EdgeMaskOnly: return TEXT("边缘轮廓");
	case ETacticalScanDebugMode::StencilMaskOnly: return TEXT("Stencil目标");
	case ETacticalScanDebugMode::WorldPulseOnly: return TEXT("世界脉冲");
	default: return TEXT("未知");
	}
}

bool UTacticalScanSubsystem::IsGlobalShaderCompiled()
{
	const FGlobalShaderMap* ShaderMap = GetGlobalShaderMap(GMaxRHIFeatureLevel);
	if (!ShaderMap)
	{
		return false;
	}
	TShaderMapRef<FTacticalScanPS> PS(ShaderMap);
	return PS.IsValid();
}
