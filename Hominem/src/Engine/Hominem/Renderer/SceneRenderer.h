#pragma once

#include <atomic>
#include <string>
#include <functional>

#include "Hominem/Renderer/Frame/RenderGraph.h"
#include "Hominem/Renderer/PostProcess/AutoExposure.h"
#include "Hominem/Renderer/Frame/RenderFrame.h"
#include "Hominem/Renderer/RHI/SharedImages.h"
#include "Hominem/Renderer/PostProcess/Upscaling/UpscalerFactory.h"

namespace Hominem {

// Blackboard output types — published by passes, consumed by downstream passes.
// todo: add DDGIOutput (irradiance volume texture + probe grid params) when DDGI is implemented.
struct ExposureOutput { float value; };

class SceneRenderer
{
public:
    void Init(const UpscalerContext& upscalerContext);

    void Shutdown();

    void SetImGuiCallbacks(std::function<void()> waitFn, std::function<void()> notifyFn);

    void SetSharedVulkanTexture(uint32_t texID) { m_SharedVkTexture = texID; }

    /// GL textures over Vulkan's published results. Swapped by the render thread when they
    /// change, read by name while recording passes on the main thread.
    void SetSharedImages(std::shared_ptr<const SharedImageTable> table)
    {
        m_SharedImages.store(std::move(table), std::memory_order_release);
    }

    /// Applies this frame's jitter and mip bias for the active upscaler. Mutates the frame's
    /// 3D camera matrices, so call it on the main thread after every layer has built the
    /// frame and before Record().
    void PrepareTemporal(RenderFrame& frame);

    /// Fits the sun's shadow map around the near part of the camera frustum and fills
    /// frame.lightViewProj / shadowMapID. Call after PrepareTemporal and before Record()
    void PrepareShadows(RenderFrame& frame);

    /// Records every pass into a CommandList per pass. You should call it from the main thread.
    std::vector<CommandList> Record(const RenderFrame& frame);

    Ref<Framebuffer> GetFBO(const std::string& name) { return m_RenderGraph.GetFBO(name); }
    RenderGraph&     GetRenderGraph()                { return m_RenderGraph; }

private:
    void SetupPasses();

    void SkinningPass      (const RenderFrame& frame, CommandList& cmd);
    void ShadowMapPass     (const RenderFrame& frame, CommandList& cmd);

    // Every mesh in the frame with the depth-only shader, seen through viewProj. Shared by
    // the shadow pass and any future depth pass from another view. Static meshes outside
    // viewProj's frustum are skipped
    void DrawDepthOnly(const RenderFrame& frame, CommandList& cmd, const glm::mat4& viewProj);

    void GeometryPass      (const RenderFrame& frame, CommandList& cmd);
    void UpscalePass       (const RenderFrame& frame, CommandList& cmd);
    void ImGuiPass         (const RenderFrame& frame, CommandList& cmd);
    void AutoExposurePass  (const RenderFrame& frame, CommandList& cmd);
    void BloomThresholdPass(const RenderFrame& frame, CommandList& cmd);
    void BloomBlurHPass    (const RenderFrame& frame, CommandList& cmd);
    void BloomBlurVPass    (const RenderFrame& frame, CommandList& cmd);
    void TonemapCompositePass(const RenderFrame& frame, CommandList& cmd);
    void VolumetricFogPass   (const RenderFrame& frame, CommandList& cmd);
    void VolumetricCompositePass(const RenderFrame& frame, CommandList& cmd);
    void VulkanBlitPass    (const RenderFrame& frame, CommandList& cmd);
    void Overlay2DPass     (const RenderFrame& frame, CommandList& cmd);
    void Draw2D            (const RenderFrame& frame, CommandList& cmd);

    RenderGraph  m_RenderGraph;
    AutoExposure m_AutoExposure;

    std::function<void()> m_WaitImGui;
    std::function<void()> m_NotifyImGui;

    Ref<Shader> m_ThresholdShader;
    Ref<Shader> m_BlurShader;
    Ref<Shader> m_TonemapCompositeShader;
    Ref<Shader> m_SkyboxShader;
    Ref<Shader> m_FireQuadShader;
    Ref<Shader> m_SmokeQuadShader;
    Ref<Shader> m_VkBlitShader;
    Ref<Shader> m_VolumetricFogShader;
    Ref<Shader> m_VolumetricCompositeShader;
    Ref<Shader> m_ShadowDepthShader;
    Ref<Shader> m_ShadowDepthSkinnedShader;

    static constexpr uint32_t kShadowMapSize      = 2048;
    static constexpr float    kShadowDistance     = 15.f; // world units from the camera the map covers
    static constexpr float    kShadowCasterMargin = 50.f; // extra depth toward the sun for off-screen casters

    Scope<Upscaler> m_Upscaler;

    // Main thread only — PrepareTemporal and Record.
    glm::mat4 m_PrevViewProjection { 1.f };
    uint32_t  m_TAAFrameIndex   = 0;
    uint32_t  m_FogFrameIndex   = 0;  // seeds the fog's per-pixel march jitter
    uint32_t  m_TAALastRenderW  = 0;
    uint32_t  m_TAALastRenderH  = 0;
    bool      m_TAAResetPending = true;

    uint32_t m_SharedVkTexture = 0;

    std::atomic<std::shared_ptr<const SharedImageTable>> m_SharedImages;
};

}
