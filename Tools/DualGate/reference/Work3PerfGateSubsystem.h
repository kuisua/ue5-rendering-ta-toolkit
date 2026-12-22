// Copyright (c) 2026 Huang Jian. MIT License.

#pragma once

#include "CoreMinimal.h"
#include "Subsystems/WorldSubsystem.h"
#include "Work3PerfGateSubsystem.generated.h"

class ACameraActor;
class APointLight;
class APostProcessVolume;
class UHierarchicalInstancedStaticMeshComponent;
class UMaterialParameterCollection;

UENUM(BlueprintType)
enum class EWork3PerfTier : uint8
{
	Baseline_Unoptimized UMETA(DisplayName = "未优化基线"),
	High UMETA(DisplayName = "High 高画质(60+)"),
	Mid UMETA(DisplayName = "Mid 流畅(90+)"),
	Low UMETA(DisplayName = "Low 低配(120+)")
};

/**
 * Zero-coupling UE 5.9 GPU profiling & dual-gate capture subsystem (Work 3).
 * Activated via command-line flag `-Work3DualGate` or runtime CVar `r.Work3.PerfTier`.
 */
UCLASS()
class WORK1_API UWork3PerfGateSubsystem : public UTickableWorldSubsystem
{
	GENERATED_BODY()

public:
	virtual void Initialize(FSubsystemCollectionBase& Collection) override;
	virtual void Deinitialize() override;
	virtual void OnWorldBeginPlay(UWorld& InWorld) override;
	virtual void Tick(float DeltaTime) override;
	virtual TStatId GetStatId() const override;
	virtual bool IsTickableInEditor() const override { return false; }

	UFUNCTION(BlueprintCallable, Category = "Work3PerfGate")
	void ApplyPerfTier(EWork3PerfTier Tier);

	UFUNCTION(BlueprintCallable, Category = "Work3PerfGate")
	void ApplyStress15Mode(bool bMegaLights);

	UFUNCTION(BlueprintCallable, Category = "Work3PerfGate")
	void RestoreToHighDefaults();

	static FString GetTierName(EWork3PerfTier Tier);

private:
	struct FCaptureItem
	{
		FString Key;
		FString TierName;
		int32 CamIndex = 1;
		FString RelativeImagePath;
		int32 Mode = 0; // 0=StandardTier, 1=Stress15_VSM, 2=Stress15_MegaLights, 3=VSM_Uncached, 4=VSM_Cached
		bool bEnableScan = false;
	};

	struct FTelemetrySample
	{
		FString Key;
		FString TierName;
		int32 CamIndex = 1;
		float SmoothedGPUMs = 0.0f;
		float SmoothedFrameMs = 0.0f;
		float SmoothedFPS = 0.0f;
		float StreamingVRAM_MB = 0.0f;
		float NonStreamingVRAM_MB = 0.0f;
		float TexturePool_MB = 0.0f;
		float DedicatedVRAM_MB = 0.0f;
		bool bScanEnabled = false;
	};

	void DiscoverSceneResources();
	void BuildCaptureSchedule();
	void SpawnStressLights(bool bEnable);
	void ApplyStandardTierInternal(EWork3PerfTier Tier);
	void ApplySpecialModeInternal(int32 SpecialMode);
	void RestoreSceneDefaults();
	void SetRippleFadeEnd(float Value);
	void RecordTelemetrySample(const FCaptureItem& Item);
	void WriteRawTelemetryJson();
	void UpdateAutomation();

	UPROPERTY(Transient)
	TArray<TWeakObjectPtr<ACameraActor>> ShowcaseCameras;

	UPROPERTY(Transient)
	TArray<TWeakObjectPtr<APointLight>> BasePointLights;

	TArray<bool> OrigLightCastShadow;
	TArray<float> OrigLightAttenRadius;

	UPROPERTY(Transient)
	TArray<TWeakObjectPtr<APointLight>> StressLights;

	UPROPERTY(Transient)
	TArray<TWeakObjectPtr<UHierarchicalInstancedStaticMeshComponent>> FoliageHISMs;

	TArray<int32> OrigHISMWPODisable;
	TArray<bool> OrigHISMCastShadow;

	UPROPERTY(Transient)
	TWeakObjectPtr<APostProcessVolume> UnboundPPV = nullptr;

	UPROPERTY(Transient)
	TObjectPtr<UMaterialParameterCollection> WeatherMPC = nullptr;

	bool bDualGateEnabled = false;
	bool bFinished = false;
	bool bResourcesDiscovered = false;

	TArray<FCaptureItem> Schedule;
	TArray<FTelemetrySample> RecordedSamples;
	int32 CurrentItemIdx = -1;
	int32 SubStep = 0; // 0=Setup, 1=Shoot, 2=ProfileGPU, 3=CleanupNext
	int32 WaitFrames = 0;

	float SmoothedGPUMs = 12.0f;
	float SmoothedFrameMs = 16.67f;
	float SmoothedFPS = 60.0f;
	int32 LastManualTierCVar = -1;
	FString Work3OutputDir;
};
