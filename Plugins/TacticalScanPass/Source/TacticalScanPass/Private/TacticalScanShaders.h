// Copyright (c) 2026 Huang Jian. MIT License.

#pragma once

#include "CoreMinimal.h"
#include "GlobalShader.h"
#include "RendererUtils.h"
#include "SceneRenderTargetParameters.h"
#include "SceneTexturesConfig.h"
#include "ScreenPass.h"
#include "ShaderParameterStruct.h"

class FTacticalScanPS : public FGlobalShader
{
public:
	DECLARE_GLOBAL_SHADER(FTacticalScanPS);
	SHADER_USE_PARAMETER_STRUCT(FTacticalScanPS, FGlobalShader);

	BEGIN_SHADER_PARAMETER_STRUCT(FParameters, )
		SHADER_PARAMETER_STRUCT_REF(FViewUniformShaderParameters, View)
		SHADER_PARAMETER_STRUCT_INCLUDE(FSceneTextureShaderParameters, SceneTextures)
		SHADER_PARAMETER_RDG_UNIFORM_BUFFER(FSubstratePublicGlobalUniformParameters, SubstratePublic)

		SHADER_PARAMETER_STRUCT(FScreenPassTextureViewportParameters, Input)
		SHADER_PARAMETER_STRUCT(FScreenPassTextureViewportParameters, Output)

		SHADER_PARAMETER_RDG_TEXTURE(Texture2D, SceneColorTexture)
		SHADER_PARAMETER_SAMPLER(SamplerState, SceneColorSampler)

		SHADER_PARAMETER(FVector3f, ScanOriginTranslatedWS)
		SHADER_PARAMETER(FVector3f, ScanOriginWSModGrid)

		SHADER_PARAMETER(FVector4f, WaveColor)
		SHADER_PARAMETER(FVector4f, EdgeColor)
		SHADER_PARAMETER(FVector4f, StencilColor1)
		SHADER_PARAMETER(FVector4f, StencilColor2)
		SHADER_PARAMETER(FVector4f, StencilColor3)

		SHADER_PARAMETER(float, CurrentRadius)
		SHADER_PARAMETER(float, MaxRadius)
		SHADER_PARAMETER(float, BandWidth)
		SHADER_PARAMETER(float, TrailWidth)

		SHADER_PARAMETER(float, EdgeIntensity)
		SHADER_PARAMETER(float, DepthEdgeThreshold)
		SHADER_PARAMETER(float, NormalEdgeThreshold)

		SHADER_PARAMETER(float, GridSpacingCm)
		SHADER_PARAMETER(float, GridIntensity)
		SHADER_PARAMETER(float, MaxEdgeFadeDistance)
		SHADER_PARAMETER(float, WaveHDRIntensity)

		SHADER_PARAMETER(uint32, DebugMode)

		RENDER_TARGET_BINDING_SLOTS()
	END_SHADER_PARAMETER_STRUCT()

	static bool ShouldCompilePermutation(const FGlobalShaderPermutationParameters& Parameters)
	{
		return IsFeatureLevelSupported(Parameters.Platform, ERHIFeatureLevel::SM5);
	}
};
