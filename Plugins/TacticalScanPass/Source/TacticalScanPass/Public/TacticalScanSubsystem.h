// Copyright (c) 2026 Huang Jian. MIT License.

#pragma once

#include "CoreMinimal.h"
#include "Subsystems/WorldSubsystem.h"
#include "TacticalScanTypes.h"
#include "TacticalScanSubsystem.generated.h"

class FTacticalScanSceneViewExtension;
class UMaterialParameterCollection;
class UMaterialInterface;
class APostProcessVolume;

UCLASS()
class TACTICALSCANPASS_API UTacticalScanSubsystem : public UTickableWorldSubsystem
{
	GENERATED_BODY()

public:
	virtual void Initialize(FSubsystemCollectionBase& Collection) override;
	virtual void Deinitialize() override;
	virtual void OnWorldBeginPlay(UWorld& InWorld) override;
	virtual void Tick(float DeltaTime) override;
	virtual TStatId GetStatId() const override;
	virtual bool IsTickableInEditor() const override { return false; }

	UFUNCTION(BlueprintCallable, Category = "TacticalScan")
	void TriggerScanPulseFromActiveView(float DurationSec = 2.6f);

	UFUNCTION(BlueprintCallable, Category = "TacticalScan")
	void TriggerScanPulse(const FVector& OriginWS, float DurationSec = 2.6f);

	UFUNCTION(BlueprintCallable, Category = "TacticalScan")
	void SetScanFrozenState(const FVector& OriginWS, float FixedRadiusCm, ETacticalScanMode InMode, ETacticalScanDebugMode InDebugMode = ETacticalScanDebugMode::Composite);

	UFUNCTION(BlueprintCallable, Category = "TacticalScan")
	void StopScan();

	UFUNCTION(BlueprintCallable, Category = "TacticalScan")
	void SetScanMode(ETacticalScanMode NewMode);

	UFUNCTION(BlueprintCallable, Category = "TacticalScan")
	void CycleScanMode();

	UFUNCTION(BlueprintCallable, Category = "TacticalScan")
	void SetDebugMode(ETacticalScanDebugMode NewDebugMode);

	UFUNCTION(BlueprintCallable, Category = "TacticalScan")
	void CycleDebugMode();

	UFUNCTION(BlueprintCallable, Category = "TacticalScan")
	void ToggleFreeze();

	ETacticalScanMode GetScanMode() const { return Snapshot.Mode; }
	ETacticalScanDebugMode GetDebugMode() const { return Snapshot.DebugMode; }
	bool IsScanEnabled() const { return Snapshot.bEnabled; }
	bool IsFrozen() const { return Snapshot.bFrozen; }
	float GetCurrentRadius() const { return Snapshot.CurrentRadius; }
	float GetMaxRadius() const { return Snapshot.MaxRadius; }
	const FTacticalScanRenderSnapshot& GetSnapshot() const { return Snapshot; }

	static FString GetModeName(ETacticalScanMode Mode);
	static FString GetDebugModeName(ETacticalScanDebugMode DebugMode);

	/** Verifies whether the plugin global pixel shader is compiled in the active shader map. */
	static bool IsGlobalShaderCompiled();

private:
	void PushSnapshotToRendererAndPPM();
	void FindPPMResources();
	void SetPPMBlendableWeight(float Weight);
	FVector ComputeDefaultOriginWS() const;

	TSharedPtr<FTacticalScanSceneViewExtension, ESPMode::ThreadSafe> ViewExtension;
	FTacticalScanRenderSnapshot Snapshot;

	float PulseElapsed = 0.0f;
	float PulseDuration = 2.6f;

	UPROPERTY(Transient)
	TObjectPtr<UMaterialParameterCollection> ScanMPC = nullptr;

	UPROPERTY(Transient)
	TObjectPtr<UMaterialInterface> ScanPPMaterial = nullptr;

	UPROPERTY(Transient)
	TWeakObjectPtr<APostProcessVolume> TargetPPV = nullptr;

	bool bPPMResourcesSearched = false;
	float LastPPMWeight = -1.0f;
};
