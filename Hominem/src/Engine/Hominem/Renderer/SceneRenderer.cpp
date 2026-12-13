#include "hmnpch.h"
#include "Hominem/Renderer/SceneRenderer.h"
#include "Hominem/Core/Profiler.h"
#include "Hominem/Utils/MathUtils.h"

#include <glm/gtc/matrix_transform.hpp>
#include <imgui.h>
#include <backends/imgui_impl_opengl3.h>

#include "Hominem/Renderer/RHI/RenderCommand.h"
#include "Hominem/Renderer/Frame/RenderSettings.h"
#include "Hominem/Renderer/2D/Renderer2D.h"
#include "Hominem/Renderer/ClusteredRenderer.h"
#include "Hominem/Renderer/Lighting/EnvironmentProbe.h"
#include "Hominem/Renderer/PostProcess/Upscaling/TemporalJitter.h"
#include "Hominem/Renderer/PostProcess/Upscaling/UpscalerFactory.h"

namespace Hominem {

    namespace {

        // Shifts proj so the world origin lands on a whole texel. Without it, moving the camera shifts
        // the shadow map by part of a texel each frame, so shadow edges flicker and shimmer
        void SnapToTexels(glm::mat4& proj, const glm::mat4& view, uint32_t mapSize)
        {
            const float     halfSize = mapSize * 0.5f;
            const glm::vec4 origin   = proj * view * glm::vec4(0.f, 0.f, 0.f, 1.f);
            const glm::vec2 scaled   = glm::vec2(origin) * halfSize;
            const glm::vec2 offset   = (glm::round(scaled) - scaled) / halfSize;
            proj[3][0] += offset.x;
            proj[3][1] += offset.y;
        }
    }

void SceneRenderer::SetImGuiCallbacks(std::function<void()> waitFn,
                                      std::function<void()> notifyFn)
{
    m_WaitImGui   = std::move(waitFn);
    m_NotifyImGui = std::move(notifyFn);
}

void SceneRenderer::Init(const UpscalerContext& upscalerContext)
{
    m_AutoExposure.Init(ComputeShader::Create("engine://Shaders/luminance.comp"));

    RenderSettings::DetectRecommendedRenderScale();
    ClusteredRenderer::InitClustered();
    // Sits with the GPU/GL lines so a bug report carries the GPU and the state together.
    RenderSettings::LogAll();

    m_Upscaler = CreateUpscaler(UpscalerBackendFromSettings(), upscalerContext);
    m_Upscaler->Init();
    HMN_CORE_INFO("Upscaler: {0}", m_Upscaler->GetName());

    SetupPasses();

    auto lib = ShaderLibrary::Engine();
    m_ThresholdShader  = lib->Load("engine://Shaders/bloom_threshold.glsl");
    m_BlurShader       = lib->Load("engine://Shaders/bloom_blur.glsl");
    m_TonemapCompositeShader = lib->Load("engine://Shaders/tonemap_composite.glsl");
    m_SkyboxShader     = lib->Load("engine://Shaders/skybox.glsl");
    m_FireQuadShader   = lib->Load("engine://Shaders/fire_quad.glsl");
    m_SmokeQuadShader  = lib->Load("engine://Shaders/smoke_quad.glsl");
    m_VkBlitShader     = lib->Load("engine://Shaders/vk_blit.glsl");
    m_ShadowDepthShader        = lib->Load("engine://Shaders/shadow_depth.glsl");
    m_ShadowDepthSkinnedShader = Shader::Create("engine://Shaders/shadow_depth.glsl", {"SKINNED"});
    m_VolumetricFogShader       = lib->Load("engine://Shaders/volumetric_fog.glsl");
    m_VolumetricCompositeShader = lib->Load("engine://Shaders/volumetric_composite.glsl");
}

void SceneRenderer::Shutdown()
{
    m_VkBlitShader.reset();
    m_Upscaler.reset();
    m_ThresholdShader.reset();
    m_BlurShader.reset();
    m_TonemapCompositeShader.reset();
    m_ShadowDepthShader.reset();
    m_ShadowDepthSkinnedShader.reset();
    m_VolumetricFogShader.reset();
    m_VolumetricCompositeShader.reset();
}

void SceneRenderer::SetupPasses()
{
    {   // Shadows
        // skinning is ahead of the shadow pass, since shadow needs this frame's skinned positions
        m_RenderGraph.AddPass("skinning",
            PipelineState::NoDepthNoCull(),
            PassBuilder{},
            [this](RenderGraph&, const RenderFrame& f, CommandList& cmd) { SkinningPass(f, cmd); });

        // Sun shadow map: light-to-nearest-surface depth per texel, it is fixed size bc it covers world space, not the screen
        m_RenderGraph.AddFixedFBO("shadow", FramebufferFormat::RGBA8, kShadowMapSize, kShadowMapSize, 0);
        m_RenderGraph.AddPass("shadow_map",
            PipelineState::ShadowDepth(),
            PassBuilder{}.WriteFBO("shadow"),
            [this](RenderGraph&, const RenderFrame& f, CommandList& cmd) { ShadowMapPass(f, cmd); });
    }

    {   // Scene
        // HDR has 2 color attachments: [0] = rendered scene, [1] = RG velocity in UV space
        m_RenderGraph.AddFBO("hdr",        FramebufferFormat::RGBA16F, 1.0f, 2);
        m_RenderGraph.AddPass("scene",
            PipelineState::DepthTestWriteCull(),
            PassBuilder{}.WriteFBO("hdr"),
            [this](RenderGraph&, const RenderFrame& f, CommandList& cmd) { GeometryPass(f, cmd); });
    }

    {   // Volumetrics
        // rgb = in-scattered radiance, a = transmittance. Same size as hdr so pixels line up
        m_RenderGraph.AddFBO("fog", FramebufferFormat::RGBA16F, 1.0f, 1);
        m_RenderGraph.AddPass("volumetric_fog",
            PipelineState::NoDepthNoCull(),
            PassBuilder{}.Read("hdr.depth", Slot::Depth).WriteFBO("fog"),
            [this](RenderGraph&, const RenderFrame& f, CommandList& cmd) { VolumetricFogPass(f, cmd); });

        // Before the upscale, so TAA averages away the per-frame jitter of the march
        m_RenderGraph.AddPass("volumetric_composite",
            PipelineState::TransmittanceNoDepth(),
            PassBuilder{}.Read("fog.color", Slot::Color0).WriteFBO("hdr"),
            [this](RenderGraph&, const RenderFrame& f, CommandList& cmd) { VolumetricCompositePass(f, cmd); });
    }

    {   // Upscale
        m_Upscaler->DeclareResources(m_RenderGraph);
        // Everything downstream reads the upscaled output, auto-exposure included, so it
        // meters the resolved image
        m_RenderGraph.AddPass("upscale",
            PipelineState::NoDepthNoCull(),
            PassBuilder{}.Read("hdr.color",  Slot::Color0)
                         .Read("hdr.color1", Slot::Color2)
                         .Read("hdr.depth",  Slot::Depth)
                         .WriteFBO(Upscaler::OutputTarget),
            [this](RenderGraph&, const RenderFrame& f, CommandList& cmd) { UpscalePass(f, cmd); });

        m_RenderGraph.AddPass("auto_exposure",
            PipelineState::NoDepthNoCull(),
            PassBuilder{},
            [this](RenderGraph&, const RenderFrame& f, CommandList& cmd) { AutoExposurePass(f, cmd); });
    }

    {   // Bloom
        // Post-processing runs after the upscale, so bloom follows the output size
        constexpr auto Output = RenderGraph::Resolution::Output;
        m_RenderGraph.AddFBO("bloom",      FramebufferFormat::RGBA8,   0.25f, 1, Output);
        m_RenderGraph.AddFBO("bloom_temp", FramebufferFormat::RGBA8,   0.25f, 1, Output);
        m_RenderGraph.AddPass("bloom_threshold",
            PipelineState::NoDepthNoCull(),
            PassBuilder{}.Read("upscaled.color", Slot::Color0).WriteFBO("bloom"),
            [this](RenderGraph&, const RenderFrame& f, CommandList& cmd) { BloomThresholdPass(f, cmd); });

        m_RenderGraph.AddPass("bloom_blur_h",
            PipelineState::NoDepthNoCull(),
            PassBuilder{}.Read("bloom.color", Slot::Color0).WriteFBO("bloom_temp"),
            [this](RenderGraph&, const RenderFrame& f, CommandList& cmd) { BloomBlurHPass(f, cmd); });

        m_RenderGraph.AddPass("bloom_blur_v",
            PipelineState::NoDepthNoCull(),
            PassBuilder{}.Read("bloom_temp.color", Slot::Color0).WriteFBO("bloom"),
            [this](RenderGraph&, const RenderFrame& f, CommandList& cmd) { BloomBlurVPass(f, cmd); });
    }

    {   // Output
        m_RenderGraph.AddPass("tonemap_composite",
            PipelineState::NoDepthNoCull(),
            PassBuilder{}.Read("upscaled.color", Slot::Color0).Read("bloom.color", Slot::Color1),
            [this](RenderGraph&, const RenderFrame& f, CommandList& cmd) { TonemapCompositePass(f, cmd); });

        m_RenderGraph.AddPass("vk_output",
            PipelineState::AlphaBlendNoDepth(),
            PassBuilder{},
            [this](RenderGraph&, const RenderFrame& f, CommandList& cmd) { VulkanBlitPass(f, cmd); });

        // Screen-space 2D (perspective scenes) at output resolution, after the upscale
        m_RenderGraph.AddPass("overlay_2d",
            PipelineState::AlphaBlendNoDepth(),
            PassBuilder{},
            [this](RenderGraph&, const RenderFrame& f, CommandList& cmd) { Overlay2DPass(f, cmd); });

        m_RenderGraph.AddPass("imgui",
            PipelineState::AlphaBlendNoDepth(),
            PassBuilder{},
            [this](RenderGraph&, const RenderFrame& f, CommandList& cmd) { ImGuiPass(f, cmd); });
    }
}

void SceneRenderer::PrepareTemporal(RenderFrame& frame)
{
    frame.viewProjection3DUnjittered = frame.viewProjection3D;
    frame.proj3DUnjittered           = frame.proj3D;
    frame.prevViewProjection3D       = m_PrevViewProjection;
    const UpscalerCaps caps          = m_Upscaler->GetCaps();
    frame.taaEnabled                 = RenderSettings::TAA && caps.temporal;
    frame.taaJitter                  = glm::vec2(0.f);
    frame.textureLodBias             = 0.f;
    frame.taaReset                   = true;

    if (RenderSettings::ConsumeTAAHistoryReset())
        m_TAAResetPending = true;

    if (frame.viewportWidth == 0 || frame.viewportHeight == 0) return;

    // Mirrors RenderGraph::OnResize for a render-resolution target. Recomputed rather than read
    // off the FBO because the graph resizes on the render thread, a frame behind this.
    frame.renderScale = m_Upscaler->GetRenderScale(frame.renderScale, { frame.viewportWidth, frame.viewportHeight });
    const uint32_t renderW = RenderGraph::ScaledSize(frame.viewportWidth,  frame.renderScale);
    const uint32_t renderH = RenderGraph::ScaledSize(frame.viewportHeight, frame.renderScale);

    if (renderW != m_TAALastRenderW || renderH != m_TAALastRenderH)
    {
        m_TAAResetPending = true;  // resize recreates the FBOs, so the history is gone
        m_TAALastRenderW  = renderW;
        m_TAALastRenderH  = renderH;
    }

    frame.taaReset = m_TAAResetPending || !frame.taaEnabled;

    if (frame.taaEnabled)
    {
        // Textures are sampled for the output resolution, not the render one — the jittered
        // frames add back the detail a lower mip would have thrown away. Without temporal
        // accumulation there is nothing to add it back, so the bias stays at zero.
        frame.textureLodBias = TemporalJitter::MipBias(renderW, frame.viewportWidth, caps.mipBiasOffset);

        const uint32_t  phases   = TemporalJitter::PhaseCount(renderW, frame.viewportWidth);
        const glm::vec2 jitterPx = TemporalJitter::Offset(m_TAAFrameIndex, phases)
                                 * RenderSettings::TAAJitterScale;
        frame.taaJitter = jitterPx / glm::vec2(renderW, renderH);

        // Sub-pixel shift of the whole projection — moves where inside each pixel the
        // single sample lands. Without it every frame samples the same point and the
        // accumulation adds no coverage.
        frame.proj3D[2][0] += 2.f * jitterPx.x / (float)renderW;
        frame.proj3D[2][1] += 2.f * jitterPx.y / (float)renderH;
        frame.viewProjection3D = frame.proj3D * frame.view3D;

        m_TAAFrameIndex++;
    }

    m_PrevViewProjection = frame.viewProjection3DUnjittered;
    m_TAAResetPending    = false;
}

void SceneRenderer::PrepareShadows(RenderFrame& frame)
{
    frame.shadowMapID = 0;
    if (frame.viewportWidth == 0 || frame.viewportHeight == 0) return;
    if (frame.staticMeshes.empty() && frame.meshes.empty()) return;

    const auto shadow = m_RenderGraph.GetFBO("shadow");
    if (!shadow) return;

    // The camera frustum, cut off at the shadow distance
    float zNear, zFar;
    ExtractNearFar(frame.proj3DUnjittered, zNear, zFar);
    const float t = glm::clamp((kShadowDistance - zNear) / (zFar - zNear), 0.f, 1.f);
    const auto corners = FrustumCorners(glm::inverse(frame.viewProjection3DUnjittered), t);

    // A bounding sphere, not a tight box: its size doesn't change as the camera turns, so the
    // texel size stays constant and SnapToTexels can hold the edges still
    glm::vec3 center;
    float     radius;
    BoundingSphere(corners, center, radius);
    radius = glm::ceil(radius * 16.f) / 16.f;

    const glm::vec3 dir = glm::normalize(frame.light.Direction);
    const glm::vec3 up  = glm::abs(dir.y) > 0.99f ? glm::vec3(0.f, 0.f, 1.f) : glm::vec3(0.f, 1.f, 0.f);
    // Backed off past the sphere so casters between the sun and the view still land in the map
    const glm::mat4 lightView = glm::lookAt(center - dir * (radius + kShadowCasterMargin), center, up);
    glm::mat4       lightProj = glm::ortho(-radius, radius, -radius, radius,
                                           0.f, 2.f * radius + kShadowCasterMargin);
    SnapToTexels(lightProj, lightView, kShadowMapSize);

    // One texel of the map in world units sets both biases, so they follow the map's coverage
    const float texelWorld = 2.f * radius / kShadowMapSize;
    const float depthRange = 2.f * radius + kShadowCasterMargin;

    frame.lightViewProj = lightProj * lightView;
    frame.shadowParams  = glm::vec4(1.f,
                                    texelWorld / depthRange,  // depth bias: about one texel, in 0..1 depth
                                    1.5f * texelWorld,        // normal offset, world units
                                    1.f / kShadowMapSize);
    frame.shadowMapID   = shadow->GetDepthAttachmentRendererID();
}

void SceneRenderer::SkinningPass(const RenderFrame& frame, CommandList& cmd)
{
    for (const auto& m : frame.meshes)
    {
        HMN_CORE_ASSERT(m.skin, "MeshDraw without a skin instance - create one with mesh->CreateInstance()");
        if (m.skin) m.skin->Dispatch(m.bones, cmd);
    }
}

void SceneRenderer::ShadowMapPass(const RenderFrame& frame, CommandList& cmd)
{
    HMN_PROFILE_FUNCTION();
    if (frame.shadowMapID == 0) return;

    cmd.Clear(); // depth only, the target has no color attachments

    // Culled to the light's box, not the camera's: casters behind the camera still block light
    DrawDepthOnly(frame, cmd, frame.lightViewProj);
}

void SceneRenderer::DrawDepthOnly(const RenderFrame& frame, CommandList& cmd, const glm::mat4& viewProj)
{
    // Frustum culling: cheaply skip meshes entirely outside this view on CPU instead of letting the GPU clip them
    const Frustum view = Frustum::FromViewProjection(viewProj);

    cmd.BindShader(m_ShadowDepthShader);
    cmd.SetMat4(m_ShadowDepthShader, "u_DepthViewProj", viewProj);

    for (const auto& sm : frame.staticMeshes)
    {
        sm.mesh->Draw(m_ShadowDepthShader, sm.transform, cmd, &view);
    }

    if (frame.meshes.empty()) return;

    cmd.BindShader(m_ShadowDepthSkinnedShader);
    cmd.SetMat4(m_ShadowDepthSkinnedShader, "u_DepthViewProj", viewProj);

    for (const auto& m : frame.meshes)
    {
        if (!m.skin) continue;
        m.skin->Bind(cmd);
        cmd.SetMat4(m_ShadowDepthSkinnedShader, "u_Model", m.transform);
        m.mesh->Render(m_ShadowDepthSkinnedShader, cmd);
    }
}

std::vector<CommandList> SceneRenderer::Record(const RenderFrame& frame)
{
    m_Upscaler->BeginFrame(m_RenderGraph);

    return m_RenderGraph.Record(frame);
}

namespace {

    // The part of the hdr target the scene draws into: GeometryPass leaves the bottom bar out
    glm::uvec4 SceneViewRect(const RenderFrame& frame, const FramebufferSpecification& spec)
    {
        const uint32_t bar = (uint32_t)(spec.Height * glm::clamp(frame.bottomBarFraction, 0.f, 1.f));
        return { 0u, bar, spec.Width, spec.Height - bar };
    }

}

void SceneRenderer::VolumetricFogPass(const RenderFrame& frame, CommandList& cmd)
{
    HMN_PROFILE_FUNCTION();
    const VolumetricFogSettings& fog = frame.fog;
    if (!fog.enabled || frame.viewportWidth == 0 || frame.viewportHeight == 0) return;

    const auto hdr = m_RenderGraph.GetFBO("hdr");
    if (!hdr) return;
    const glm::uvec4 rect = SceneViewRect(frame, hdr->GetSpecification());
    cmd.SetViewport(rect.x, rect.y, rect.z, rect.w);

    // The scene UBO from the scene pass is still bound: camera, sun and shadow matrix
    if (frame.shadowMapID != 0)
        cmd.BindTexture(ClusteredRenderer::kShadowMapSlot, frame.shadowMapID);

    // Step 1, the medium - density is sigma_t, albedo splits it
    const float sigmaT = std::max(fog.density, 0.f);
    const float sigmaS = glm::clamp(fog.albedo, 0.f, 1.f) * sigmaT; // sigma_s = albedo * sigma_t
    const float sigmaA = sigmaT - sigmaS;                            // sigma_a = sigma_t - sigma_s

    const auto& s = m_VolumetricFogShader;
    cmd.BindShader(s);
    cmd.SetMat4  (s, "u_InvViewProj", glm::inverse(frame.viewProjection3D));
    cmd.SetFloat4(s, "u_ViewRect",    glm::vec4(rect));
    cmd.SetFloat (s, "u_SigmaA",      sigmaA);
    cmd.SetFloat (s, "u_SigmaS",      sigmaS);
    cmd.SetFloat (s, "u_G",           glm::clamp(fog.anisotropy, -0.95f, 0.95f));
    cmd.SetFloat (s, "u_Intensity",   fog.intensity);
    cmd.SetFloat (s, "u_MaxDistance", fog.maxDistance);
    cmd.SetInt   (s, "u_Steps",       std::max(fog.steps, 1));
    cmd.SetInt   (s, "u_FrameIndex",  (int)m_FogFrameIndex++);
    cmd.DrawFullscreenTriangle();
}

void SceneRenderer::VolumetricCompositePass(const RenderFrame& frame, CommandList& cmd)
{
    HMN_PROFILE_FUNCTION();
    if (!frame.fog.enabled || frame.viewportWidth == 0 || frame.viewportHeight == 0) return;

    const auto hdr = m_RenderGraph.GetFBO("hdr");
    if (!hdr) return;
    const glm::uvec4 rect = SceneViewRect(frame, hdr->GetSpecification());
    cmd.SetViewport(rect.x, rect.y, rect.z, rect.w);

    // Blending applies to every draw buffer; the velocity the scene wrote must stay as it is
    cmd.SetColorMask(1, false);
    cmd.BindShader(m_VolumetricCompositeShader);
    cmd.DrawFullscreenTriangle();
    cmd.SetColorMask(1, true);
}

void SceneRenderer::UpscalePass(const RenderFrame& frame, CommandList& cmd)
{
    if (frame.viewportWidth == 0 || frame.viewportHeight == 0) return;

    const auto hdr = m_RenderGraph.GetFBO("hdr");
    if (!hdr) return;
    const auto& spec = hdr->GetSpecification();

    // The FBO's actual size; the graph resizes a frame behind PrepareTemporal.
    UpscalerInputs in;
    in.renderSize         = { spec.Width, spec.Height };
    in.jitterUV           = frame.taaJitter;
    in.viewProjUnjittered = frame.viewProjection3DUnjittered;
    in.prevViewProj       = frame.prevViewProjection3D;
    in.reset              = frame.taaReset;
    in.sceneTarget        = hdr;

    m_Upscaler->Evaluate(m_RenderGraph, in, cmd);
}

void SceneRenderer::GeometryPass(const RenderFrame& frame, CommandList& cmd)
{
    HMN_PROFILE_FUNCTION();

    // One-shot env-map bake — heavy immediate GL work, deferred to the render thread via
    // Invoke (recording happens on the main thread, which has no GL context). Capture `frame`
    // by value: the original is only valid during recording, not at Submit() time.
    if (frame.bakeEnvMap && frame.bakedEnvMapOut)
    {
        cmd.Invoke([frame]() mutable
        {
            auto baked       = EnvironmentProbe::Bake(frame.bakeCapPos, frame, frame.bakeResolution);
            auto irradiance  = EnvironmentProbe::ConvolveIrradiance(baked);
            auto prefiltered = EnvironmentProbe::PrefilterSpecular(baked);
            frame.bakedEnvMapOut->map         = std::move(baked);
            frame.bakedEnvMapOut->irradiance  = std::move(irradiance);
            frame.bakedEnvMapOut->prefiltered = std::move(prefiltered);
            frame.bakedEnvMapOut->ready.store(true, std::memory_order_release);
        });
        // Bake uses immediate RenderCommand GL calls that trash the bound FBO and viewport.
        // Re-establish both so subsequent recorded commands target the right surface at
        // the right size (bake's RenderCommand::SetViewport calls are immediate and override
        // the graph's recorded SetViewport that ran before this Invoke).
        auto hdrAfterBake = m_RenderGraph.GetFBO("hdr");
        if (hdrAfterBake)
        {
            const auto& s = hdrAfterBake->GetSpecification();
            cmd.BindFramebuffer(hdrAfterBake->GetRendererID());
            cmd.SetViewport(0, 0, s.Width, s.Height);
        }
    }

    if (frame.viewportWidth == 0 || frame.viewportHeight == 0) return;

    const auto hdr = m_RenderGraph.GetFBO("hdr");
    const auto& hdrSpec = hdr->GetSpecification();
    cmd.SetClearColor(frame.clearColor);
    cmd.Clear();

    const uint32_t barHeight = (uint32_t)(hdrSpec.Height * glm::clamp(frame.bottomBarFraction, 0.f, 1.f));
    if (barHeight > 0)
        cmd.SetViewport(0, barHeight, hdrSpec.Width, hdrSpec.Height - barHeight);

    // Paint the background before any content. Depth disabled so it fills
    // every pixel; the 3D pass later overwrites wherever geometry is drawn.
    if (m_SkyboxShader && frame.skybox && frame.skybox->GetRendererID() != 0)
    {
        cmd.SetPipelineState(PipelineState::NoDepthNoCull());
        cmd.BindShader(m_SkyboxShader);
        cmd.SetInt   (m_SkyboxShader, "u_Equirect",    0);
        cmd.SetMat4  (m_SkyboxShader, "u_InvViewProj", glm::inverse(frame.viewProjection3D));
        cmd.SetFloat3(m_SkyboxShader, "u_CamPos",      frame.cameraWorldPos);
        cmd.SetFloat (m_SkyboxShader, "u_Intensity",   frame.skyboxIntensity);
        cmd.BindTexture(0, frame.skybox->GetRendererID());
        cmd.DrawFullscreenTriangle();
    }

    // Pass the FBO render dimensions so u_ScreenWidth and tile-culling dispatch
    // match gl_FragCoord — they diverge from frame.viewportWidth when renderScale != 1.
    ClusteredRenderer::SceneData scene = ClusteredRenderer::BeginScene(frame, cmd, hdrSpec.Width, hdrSpec.Height);

    scene.DDGI = frame.vulkanDDGI;
    if (const auto shared = m_SharedImages.load(std::memory_order_acquire))
    {
        scene.DDGIIrradianceID = shared->Get(SharedImageName::DDGIIrradiance);
        scene.DDGIDistanceID   = shared->Get(SharedImageName::DDGIDistance);
    }

    for (const auto& sm : frame.staticMeshes)
        ClusteredRenderer::DrawStaticMesh(*sm.mesh, sm.transform, cmd, scene, &sm.prevTransform);

    for (const auto& m : frame.meshes)
    {
        if (!m.skin) continue;
        if (m.overrideShader) ClusteredRenderer::SetOverrideShader(m.overrideShader);
        // Skinned in SkinningPass; light culling and the static draws reused these bindings since
        m.skin->Bind(cmd);
        ClusteredRenderer::DrawSkinnedMesh(*m.mesh, m.transform, cmd, scene, &m.prevTransform);
        if (m.overrideShader) ClusteredRenderer::ClearOverrideShader();
    }

    cmd.Invoke([]() { ClusteredRenderer::EndScene(); });

    // Everything from here on — debug gizmos, smoke, fire, all 2D — is blended and has no
    // velocity output. GL blend state applies to every draw buffer, so leaving writes on
    // would fade the values the opaque pass wrote. Masked instead: those pixels reproject
    // as whatever surface is behind them, a better guess for thin effects and screen-space
    // UI than a blended-toward-zero vector. Restored at the end of the pass.
    cmd.SetColorMask(1, false);

    if (frame.debugLights && !frame.lights.empty())
        cmd.Invoke([lights = frame.lights]() { ClusteredRenderer::DrawDebugLights(lights); });

    // Procedural smoke quads — alpha-blended, drawn before the fire quads so the
    // fire glow shows through the smoke. Depth-tested but doesn't write depth.
    if (!frame.smokeQuads.empty() && m_SmokeQuadShader)
    {
        cmd.SetPipelineState(PipelineState::AlphaBlendDepthTest());
        cmd.BindShader(m_SmokeQuadShader);
        for (const auto& sq : frame.smokeQuads)
        {
            cmd.SetMat4  (m_SmokeQuadShader, "u_Model",       sq.transform);
            cmd.SetFloat3(m_SmokeQuadShader, "u_ColorDark",   sq.colorDark);
            cmd.SetFloat3(m_SmokeQuadShader, "u_ColorLit",    sq.colorLit);
            cmd.SetFloat (m_SmokeQuadShader, "u_Opacity",     sq.opacity);
            cmd.SetFloat (m_SmokeQuadShader, "u_ScrollSpeed", sq.scrollSpeed);
            cmd.SetFloat (m_SmokeQuadShader, "u_Time",        sq.time);
            cmd.SetFloat (m_SmokeQuadShader, "u_Seed",        sq.seed);
            cmd.DrawUnitQuad();
        }
    }

    if (!frame.fireQuads.empty() && m_FireQuadShader)
    {
        cmd.SetPipelineState(PipelineState::AdditiveBlendDepthTest());
        cmd.BindShader(m_FireQuadShader);
        for (const auto& fq : frame.fireQuads)
        {
            cmd.SetMat4  (m_FireQuadShader, "u_Model",       fq.transform);
            cmd.SetFloat3(m_FireQuadShader, "u_ColorCore",   fq.colorCore);
            cmd.SetFloat3(m_FireQuadShader, "u_ColorMid",    fq.colorMid);
            cmd.SetFloat3(m_FireQuadShader, "u_ColorEdge",   fq.colorEdge);
            cmd.SetFloat (m_FireQuadShader, "u_Intensity",   fq.intensity);
            cmd.SetFloat (m_FireQuadShader, "u_ScrollSpeed", fq.scrollSpeed);
            cmd.SetFloat (m_FireQuadShader, "u_Time",        fq.time);
            cmd.SetFloat (m_FireQuadShader, "u_Seed",        fq.seed);
            cmd.DrawUnitQuad();
        }
    }

    // World-space 2D (orthographic scenes) is part of the scene; a HUD is drawn later in
    // Overlay2DPass. Zero velocity is right for it — it's alpha-blended, so it stays masked
    // and keeps whatever the scene wrote beneath.
    if (!frame.overlay2D)
    {
        if (barHeight > 0)
            cmd.SetViewport(0, 0, hdrSpec.Width, hdrSpec.Height);
        Draw2D(frame, cmd);
    }

    cmd.SetColorMask(1, true); // GL global state — must not leak into next frame's opaque pass
    // FBO unbound by graph after this fn returns.
}

void SceneRenderer::Overlay2DPass(const RenderFrame& frame, CommandList& cmd)
{
    if (!frame.overlay2D || frame.viewportWidth == 0 || frame.viewportHeight == 0) return;
    cmd.SetViewport(0, 0, frame.viewportWidth, frame.viewportHeight);
    Draw2D(frame, cmd);
}

void SceneRenderer::Draw2D(const RenderFrame& frame, CommandList& cmd)
{
    // Captured by value: `frame` is only valid during recording, not at Submit() time.
    cmd.Invoke([vp = frame.viewProjection2D, quads = frame.quads, texts = frame.texts]()
    {
        Renderer2D::BeginScene(vp);

        for (const auto&[transform, color, uvMin, uvMax, texture] : quads)
            Renderer2D::PushQuad(transform, color, uvMin, uvMax, texture);

        Renderer2D::Flush();

        for (const auto& t : texts)
            Renderer2D::DrawStringMultiline(t.text, t.font, t.transform, t.color, t.colorRight);

        Renderer2D::EndScene();
    });
}

void SceneRenderer::ImGuiPass(const RenderFrame& frame, CommandList& cmd)
{
    if (m_WaitImGui) m_WaitImGui();

    // Render directly into the back buffer (no FBO bound) at full window resolution.
    // This must run after tonemap_composite so the viewport is correct and UI is unaffected
    // by render scale.
    cmd.SetViewport(0, 0, frame.viewportWidth, frame.viewportHeight);
    cmd.Invoke([this]()
    {
        ImGui_ImplOpenGL3_NewFrame();
        if (ImDrawData* drawData = ImGui::GetDrawData())
            ImGui_ImplOpenGL3_RenderDrawData(drawData);

        if (m_NotifyImGui) m_NotifyImGui();
    });
}

void SceneRenderer::AutoExposurePass(const RenderFrame& frame, CommandList& cmd)
{
    HMN_PROFILE_FUNCTION();
    if (frame.toneMappingEnabled)
    {
        auto resolved = m_RenderGraph.GetFBO(Upscaler::OutputTarget);
        const auto& spec = resolved->GetSpecification();
        uint32_t colorAttachment = resolved->GetColorAttachmentRendererID();
        cmd.Invoke([this, colorAttachment, width = spec.Width, height = spec.Height]()
        {
            m_AutoExposure.Compute(colorAttachment, width, height);
        });
    }
    m_RenderGraph.SetBlackboard(ExposureOutput{ m_AutoExposure.GetExposure() });
}

void SceneRenderer::BloomThresholdPass(const RenderFrame& frame, CommandList& cmd)
{
    HMN_PROFILE_FUNCTION();
    if (!frame.bloomEnabled) return;
    // FBO bound, viewport set, slot 0 = hdr.color — all from PassBuilder.
    cmd.SetClearColor({ 0.f, 0.f, 0.f, 1.f });
    cmd.Clear();
    cmd.BindShader(m_ThresholdShader);
    cmd.SetInt  (m_ThresholdShader, "u_HDR",       0);
    cmd.SetFloat(m_ThresholdShader, "u_Threshold", frame.bloomThreshold);
    cmd.DrawFullscreenTriangle();
}

void SceneRenderer::BloomBlurHPass(const RenderFrame& frame, CommandList& cmd)
{
    HMN_PROFILE_FUNCTION();
    if (!frame.bloomEnabled) return;
    // FBO bound, viewport set, slot 0 = bloom.color — all from PassBuilder.
    cmd.BindShader(m_BlurShader);
    cmd.SetInt(m_BlurShader, "u_Src",        0);
    cmd.SetInt(m_BlurShader, "u_Horizontal", 1);
    cmd.DrawFullscreenTriangle();
}

void SceneRenderer::BloomBlurVPass(const RenderFrame& frame, CommandList& cmd)
{
    HMN_PROFILE_FUNCTION();
    if (!frame.bloomEnabled) return;
    // FBO bound, viewport set, slot 0 = bloom_temp.color — all from PassBuilder.
    cmd.BindShader(m_BlurShader);
    cmd.SetInt(m_BlurShader, "u_Src",        0);
    cmd.SetInt(m_BlurShader, "u_Horizontal", 0);
    cmd.DrawFullscreenTriangle();
}

void SceneRenderer::TonemapCompositePass(const RenderFrame& frame, CommandList& cmd)
{
    HMN_PROFILE_FUNCTION();

    if (frame.viewportWidth == 0 || frame.viewportHeight == 0) return;
    // Slot 0 = hdr.color, slot 1 = bloom.color — bound by graph (PassBuilder).
    // No WriteFBO — renders to the default backbuffer at full window resolution.
    cmd.SetViewport(0, 0, frame.viewportWidth, frame.viewportHeight);
    cmd.BindShader(m_TonemapCompositeShader);
    cmd.SetInt  (m_TonemapCompositeShader, "u_HDR",               0);
    cmd.SetInt  (m_TonemapCompositeShader, "u_Bloom",             1);
    cmd.SetFloat(m_TonemapCompositeShader, "u_Exposure",          m_RenderGraph.GetBlackboard<ExposureOutput>().value);
    cmd.SetFloat(m_TonemapCompositeShader, "u_BloomStrength",     frame.bloomStrength);
    cmd.SetInt  (m_TonemapCompositeShader, "u_BloomEnabled",       frame.bloomEnabled       ? 1 : 0);
    cmd.SetInt  (m_TonemapCompositeShader, "u_ToneMappingEnabled", frame.toneMappingEnabled ? 1 : 0);
    cmd.DrawFullscreenTriangle();
}

void SceneRenderer::VulkanBlitPass(const RenderFrame& frame, CommandList& cmd)
{
    // Trace-only draws produce no pixels; skipping the blit then also skips a full-screen
    // pass every frame. Anything Vulkan does draw composites over the GL scene by alpha.
    const bool vulkanDrewSomething = !frame.vulkanPasses.empty()
                                  || HasRasterDraws(frame.vulkanMeshDraws)
                                  || !frame.vulkanDebugSpheres.empty()
                                  || frame.vulkanDDGI.showSurfels;
    if (!m_SharedVkTexture || !vulkanDrewSomething) return;

    cmd.BindShader (m_VkBlitShader);
    cmd.SetInt     (m_VkBlitShader, "u_VkTexture", 0);
    cmd.BindTexture(0, m_SharedVkTexture);
    cmd.DrawFullscreenTriangle();
}

}
