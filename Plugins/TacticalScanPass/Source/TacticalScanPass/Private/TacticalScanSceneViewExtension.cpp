// Copyright (c) 2026 Huang Jian. MIT License.

#include "TacticalScanSceneViewExtension.h"

#include "Containers/StridedView.h"
#include "FXRenderingUtils.h"
#include "HAL/IConsoleManager.h"
#include "PostProcess/PostProcessMaterialInputs.h"
#include "RHIStaticStates.h"
#include "RenderGraphBuilder.h"
#include "RenderGraphUtils.h"
#include "SceneView.h"
#include "ScreenPass.h"
#include "TacticalScanShaders.h"

static TAutoConsoleVariable<int32> CVarTacticalScanPassLocation(
	TEXT("r.TacticalScan.PassLocation"),
	0,
	TEXT("Post-processing hook point for TacticalScanPass RDG pass:\n")
	TEXT("  0 = MotionBlur (BL_SceneColorBeforeBloom: Post-TSR, Pre-Bloom HDR linear) [Default]\n")
	TEXT("  1 = AfterDOF (Pre-TSR HDR linear, for temporal aliasing/bloom A/B comparison)\n")
	TEXT("  2 = Tonemap (AfterTonemapping LDR, for bloom-loss comparison)"),
	ECVF_RenderThreadSafe);

FTacticalScanSceneViewExtension::FTacticalScanSceneViewExtension(const FAutoRegister& AutoRegister, UWorld* InTargetWorld)
	: FSceneViewExtensionBase(AutoRegister)
	, TargetWorld(InTargetWorld)
{
}

void FTacticalScanSceneViewExtension::UpdateSnapshot_GameThread(const FTacticalScanRenderSnapshot& NewSnapshot)
{
	FScopeLock Lock(&SnapshotMutex);
	RenderSnapshot = NewSnapshot;
}

void FTacticalScanSceneViewExtension::MarkInactive_GameThread()
{
	bAlive = false;
	FScopeLock Lock(&SnapshotMutex);
	RenderSnapshot.bEnabled = false;
}

bool FTacticalScanSceneViewExtension::IsActiveThisFrame_Internal(const FSceneViewExtensionContext& Context) const
{
	if (!bAlive)
	{
		return false;
	}
	UWorld* ContextWorld = Context.GetWorld();
	if (!ContextWorld || ContextWorld != TargetWorld.Get())
	{
		return false;
	}
	return ContextWorld->IsGameWorld();
}

void FTacticalScanSceneViewExtension::SubscribeToPostProcessingPass(
	EPostProcessingPass Pass,
	const FSceneView& InView,
	FPostProcessingPassDelegateArray& InOutPassCallbacks,
	bool /*bIsPassEnabled*/)
{
	const int32 PassLocation = CVarTacticalScanPassLocation.GetValueOnRenderThread();
	EPostProcessingPass DesiredPass = EPostProcessingPass::MotionBlur;
	if (PassLocation == 1)
	{
		DesiredPass = EPostProcessingPass::AfterDOF;
	}
	else if (PassLocation == 2)
	{
		DesiredPass = EPostProcessingPass::Tonemap;
	}

	if (Pass != DesiredPass)
	{
		return;
	}

	InOutPassCallbacks.Add(FPostProcessingPassDelegate::CreateRaw(
		this, &FTacticalScanSceneViewExtension::RenderTacticalScan_RenderThread));
}

FScreenPassTexture FTacticalScanSceneViewExtension::RenderTacticalScan_RenderThread(
	FRDGBuilder& GraphBuilder,
	const FSceneView& View,
	const FPostProcessMaterialInputs& Inputs)
{
	FTacticalScanRenderSnapshot Snap;
	{
		FScopeLock Lock(&SnapshotMutex);
		Snap = RenderSnapshot;
	}

	// Zero-cost bypass when disabled or when PostProcess Material A/B mode is active
	if (!bAlive || !Snap.bEnabled || Snap.Mode != ETacticalScanMode::RDG_SVE || Snap.CurrentRadius <= 1.0f)
	{
		return Inputs.ReturnUntouchedSceneColorForPostProcessing(GraphBuilder);
	}

	if (!Inputs.SceneTextures.SceneTextures)
	{
		return Inputs.ReturnUntouchedSceneColorForPostProcessing(GraphBuilder);
	}

	RDG_EVENT_SCOPE(GraphBuilder, "TacticalScanPass");

	// Safe unwrap for TSR Texture2DArray SceneColor slice
	const FScreenPassTexture SceneColor = FScreenPassTexture::CopyFromSlice(
		GraphBuilder, Inputs.GetInput(EPostProcessMaterialInput::SceneColor));

	if (!SceneColor.IsValid())
	{
		return Inputs.ReturnUntouchedSceneColorForPostProcessing(GraphBuilder);
	}

	FScreenPassRenderTarget Output = Inputs.OverrideOutput;
	if (!Output.IsValid())
	{
		Output = FScreenPassRenderTarget::CreateFromInput(
			GraphBuilder, SceneColor, ERenderTargetLoadAction::ENoAction, TEXT("TacticalScan.Output"));
	}

	const FScreenPassTextureViewport InputViewport(SceneColor);
	const FScreenPassTextureViewport OutputViewport(Output);

	FTacticalScanPS::FParameters* PassParameters = GraphBuilder.AllocParameters<FTacticalScanPS::FParameters>();
	PassParameters->View = View.ViewUniformBuffer;
	PassParameters->SceneTextures = Inputs.SceneTextures;

	const TConstStridedView<FSceneView> Views = MakeConstStridedView((int32)sizeof(FSceneView), &View, 1);
	PassParameters->SubstratePublic = UE::FXRenderingUtils::GetSubstratePublicGlobalUniformBuffer(GraphBuilder, Views);

	PassParameters->Input = GetScreenPassTextureViewportParameters(InputViewport);
	PassParameters->Output = GetScreenPassTextureViewportParameters(OutputViewport);

	PassParameters->SceneColorTexture = SceneColor.Texture;
	PassParameters->SceneColorSampler = TStaticSamplerState<SF_Bilinear, AM_Clamp, AM_Clamp, AM_Clamp>::GetRHI();

	const FVector OriginTranslated = Snap.OriginWS + View.ViewMatrices.GetPreViewTranslation();
	PassParameters->ScanOriginTranslatedWS = FVector3f(OriginTranslated);

	const double Grid = FMath::Max(static_cast<double>(Snap.GridSpacingCm), 10.0);
	PassParameters->ScanOriginWSModGrid = FVector3f(
		static_cast<float>(FMath::Fmod(Snap.OriginWS.X, Grid)),
		static_cast<float>(FMath::Fmod(Snap.OriginWS.Y, Grid)),
		static_cast<float>(FMath::Fmod(Snap.OriginWS.Z, Grid)));

	PassParameters->WaveColor = FVector4f(Snap.WaveColor);
	PassParameters->EdgeColor = FVector4f(Snap.EdgeColor);
	PassParameters->StencilColor1 = FVector4f(Snap.StencilColors[1]);
	PassParameters->StencilColor2 = FVector4f(Snap.StencilColors[2]);
	PassParameters->StencilColor3 = FVector4f(Snap.StencilColors[3]);

	PassParameters->CurrentRadius = Snap.CurrentRadius;
	PassParameters->MaxRadius = Snap.MaxRadius;
	PassParameters->BandWidth = Snap.BandWidth;
	PassParameters->TrailWidth = Snap.TrailWidth;

	PassParameters->EdgeIntensity = Snap.EdgeIntensity;
	PassParameters->DepthEdgeThreshold = Snap.DepthEdgeThreshold;
	PassParameters->NormalEdgeThreshold = Snap.NormalEdgeThreshold;

	PassParameters->GridSpacingCm = Snap.GridSpacingCm;
	PassParameters->GridIntensity = Snap.GridIntensity;
	PassParameters->MaxEdgeFadeDistance = Snap.MaxEdgeFadeDistance;
	PassParameters->WaveHDRIntensity = Snap.WaveHDRIntensity;

	PassParameters->DebugMode = static_cast<uint32>(Snap.DebugMode);
	PassParameters->RenderTargets[0] = Output.GetRenderTargetBinding();

	FGlobalShaderMap* GlobalShaderMap = GetGlobalShaderMap(View.FeatureLevel);
	TShaderMapRef<FTacticalScanPS> PixelShader(GlobalShaderMap);

	AddDrawScreenPass(
		GraphBuilder,
		RDG_EVENT_NAME("TacticalScanPass.Composite"),
		View,
		OutputViewport,
		InputViewport,
		PixelShader,
		PassParameters);

	return MoveTemp(Output);
}
