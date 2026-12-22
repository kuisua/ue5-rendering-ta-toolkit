// Copyright (c) 2026 Huang Jian. MIT License.

#pragma once

#include "CoreMinimal.h"
#include "TacticalScanTypes.generated.h"

UENUM(BlueprintType)
enum class ETacticalScanMode : uint8
{
	Off UMETA(DisplayName = "关闭"),
	RDG_SVE UMETA(DisplayName = "RDG SVE"),
	PostProcessMaterial UMETA(DisplayName = "PP 材质")
};

UENUM(BlueprintType)
enum class ETacticalScanDebugMode : uint8
{
	Composite UMETA(DisplayName = "最终合成"),
	EdgeMaskOnly UMETA(DisplayName = "边缘轮廓"),
	StencilMaskOnly UMETA(DisplayName = "Stencil 目标"),
	WorldPulseOnly UMETA(DisplayName = "世界脉冲")
};

/**
 * Pure value-type snapshot passed safely from GameThread (UTacticalScanSubsystem)
 * to RenderThread (FTacticalScanSceneViewExtension). Zero UObject pointers.
 */
struct TACTICALSCANPASS_API FTacticalScanRenderSnapshot
{
	bool bEnabled = false;
	bool bFrozen = false;
	ETacticalScanMode Mode = ETacticalScanMode::RDG_SVE;
	ETacticalScanDebugMode DebugMode = ETacticalScanDebugMode::Composite;

	FVector OriginWS = FVector::ZeroVector;
	float CurrentRadius = 0.0f;
	float MaxRadius = 2400.0f;
	float BandWidth = 125.0f;
	float TrailWidth = 680.0f;

	float EdgeIntensity = 0.85f;
	float DepthEdgeThreshold = 0.028f;
	float NormalEdgeThreshold = 0.55f;

	float GridSpacingCm = 120.0f;
	float GridIntensity = 0.40f;
	float MaxEdgeFadeDistance = 2600.0f;
	float WaveHDRIntensity = 2.35f;

	FLinearColor WaveColor = FLinearColor(0.12f, 0.88f, 1.0f, 1.0f);
	FLinearColor EdgeColor = FLinearColor(0.38f, 0.90f, 0.96f, 1.0f);

	// CustomStencil ID mapping: 0=unused, 1=Lantern, 2=Chest, 3=Brazier
	FLinearColor StencilColors[4] =
	{
		FLinearColor(0.0f, 0.0f, 0.0f, 0.0f),
		FLinearColor(1.0f, 0.68f, 0.14f, 1.0f),
		FLinearColor(0.14f, 1.0f, 0.56f, 1.0f),
		FLinearColor(1.0f, 0.28f, 0.14f, 1.0f)
	};
};
