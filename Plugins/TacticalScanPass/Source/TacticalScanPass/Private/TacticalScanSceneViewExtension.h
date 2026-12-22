// Copyright (c) 2026 Huang Jian. MIT License.

#pragma once

#include "CoreMinimal.h"
#include "SceneViewExtension.h"
#include "TacticalScanTypes.h"

class UWorld;

class FTacticalScanSceneViewExtension : public FSceneViewExtensionBase
{
public:
	FTacticalScanSceneViewExtension(const FAutoRegister& AutoRegister, UWorld* InTargetWorld);

	void UpdateSnapshot_GameThread(const FTacticalScanRenderSnapshot& NewSnapshot);
	void MarkInactive_GameThread();

	//~ Begin ISceneViewExtension Interface
	virtual void SetupViewFamily(FSceneViewFamily& InViewFamily) override {}
	virtual void SetupView(FSceneViewFamily& InViewFamily, FSceneView& InView) override {}
	virtual void BeginRenderViewFamily(FSceneViewFamily& InViewFamily) override {}
	virtual void SubscribeToPostProcessingPass(
		EPostProcessingPass Pass,
		const FSceneView& InView,
		FPostProcessingPassDelegateArray& InOutPassCallbacks,
		bool bIsPassEnabled) override;
	//~ End ISceneViewExtension Interface

protected:
	virtual bool IsActiveThisFrame_Internal(const FSceneViewExtensionContext& Context) const override;

private:
	FScreenPassTexture RenderTacticalScan_RenderThread(
		FRDGBuilder& GraphBuilder,
		const FSceneView& View,
		const FPostProcessMaterialInputs& Inputs);

	TWeakObjectPtr<UWorld> TargetWorld;

	mutable FCriticalSection SnapshotMutex;
	FTacticalScanRenderSnapshot RenderSnapshot;
	FThreadSafeBool bAlive = true;
};
