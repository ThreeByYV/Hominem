#pragma once

#include <algorithm>
#include <vector>
#include <span>
#include <string>
#include <memory>
#include <atomic>
#include <array>
#include <glm/glm.hpp>

#include "Hominem/Renderer/RHI/Texture.h"
#include "Hominem/Renderer/2D/Font.h"
#include "Hominem/Renderer/Geometry/SkinnedMesh.h"
#include "Hominem/Renderer/Geometry/StaticMesh.h"
#include "Hominem/Renderer/Camera/Frustum.h"
#include "Hominem/Renderer/Frame/FrameArena.h"
#include "Hominem/Renderer/Lighting/Skybox.h"
#include "Hominem/Renderer/RHI/CommandList.h"
#include "Hominem/Renderer/PostProcess/PostProcessSettings.h"

namespace Hominem {

	struct BakedEnvMap
	{
		std::atomic<bool> ready { false };
		Ref<TextureCube>  map;         // raw scene cubemap from EnvironmentProbe::Bake
		Ref<TextureCube>  irradiance;  // diffuse irradiance, convolved from map
		Ref<TextureCube>  prefiltered; // specular prefilter mip chain, convolved from map
	};

	struct QuadDraw
	{
		glm::mat4      transform { 1.f };
		glm::vec4      color     { 1.f };
		glm::vec2      uvMin     { 0.f, 0.f };
		glm::vec2      uvMax     { 1.f, 1.f };
		Ref<Texture2D> texture;
	};

	struct TextDraw
	{
		std::string text;
		Ref<Font>   font;
		glm::mat4   transform  { 1.f };
		glm::vec4   color      { 1.f };
		// alpha < 0 (the default) means solid `color`; otherwise the string gradients
		// horizontally from `color` (left edge) to `colorRight` (right edge).
		glm::vec4   colorRight { -1.f, -1.f, -1.f, -1.f };
	};

	/**
	 * Skinned mesh draw. bones is a span into the frame arena — no heap alloc.
	 * Allocate with: frame.AllocBones(count), write transforms, store span here.
	 */
	struct MeshDraw
	{
		Ref<SkinnedMesh>         mesh;
		Ref<SkinnedMeshInstance> skin;      // this figure's skinned output, from mesh->CreateInstance()
		glm::mat4               transform { 1.f };
		std::span<glm::mat4>    bones;     // points into the frame arena; valid until the frame is recorded
		Ref<Shader>             overrideShader; // null = use scene default
		glm::mat4               prevTransform { 1.f }; // filled by Scene, not the actor
	};

	enum class LightType : uint32_t { Point = 0, Spot = 1 };

	struct Light
	{
		glm::vec3 Position   = { 0.f, 1.f, 0.f };
		glm::vec3 Color      = { 1.f, 1.f, 1.f };
		glm::vec3 Direction  = { 0.f,-1.f, 0.f }; // Spot only
		float     Intensity  = 5.0f;
		float     Radius     = 3.0f;               // world-space range
		float     InnerAngle = 25.f;               // Spot only, degrees
		float     OuterAngle = 35.f;               // Spot only, degrees
		float     SourceRadius = 0.15f;            // physical size of emitter (area light), 0 = punctual
		LightType Type       = LightType::Point;
	};

	struct DirectionalLight
	{
		glm::vec3 Direction        = glm::normalize(glm::vec3(0.5f, -1.f, 0.4f));
		glm::vec3 Color            = glm::vec3(1.f, 0.93f, 0.78f);
		glm::vec3 AmbientColor     = glm::vec3(0.4f, 0.45f, 0.6f); // cool blue-grey fill
		float     AmbientIntensity = 0.35f;
		float     DiffuseIntensity = 2.0f;
	};

	struct StaticMeshDraw
	{
		Ref<StaticMesh> mesh;
		glm::mat4       transform { 1.f };
		uint64_t        sortKey   = 0;    // (shaderID << 32 | meshID) — set at submit time
		glm::mat4       prevTransform { 1.f }; // filled by Scene, not the actor
	};

	/**
	 * Procedural FBM-noise fire effect on a single world-space quad (XY plane,
	 * -0.5..0.5, transformed by `transform`). Drawn additively after 3D meshes
	 * so it composites against the scene depth. See fire_quad.glsl.
	 */
	struct FireQuadDraw
	{
		glm::mat4 transform   { 1.f };
		glm::vec3 colorCore   { 1.0f, 0.9f,  0.5f  }; // white-hot core
		glm::vec3 colorMid    { 1.0f, 0.35f, 0.05f }; // orange
		glm::vec3 colorEdge   { 0.35f, 0.04f, 0.01f}; // deep red, fades to black
		float     intensity   = 1.0f;
		float     scrollSpeed = 0.6f;
		float     time        = 0.f;
		float     seed        = 0.f;
	};

	/**
	 * One procedural smoke "plume" - a flat quad (same unit geometry as FireQuadDraw,
	 * -0.5..0.5, transformed by `transform`). Drawn alpha-blended before the fire
	 * quads so the fire glow shows through. See smoke_quad.glsl.
	 */
	struct SmokeQuadDraw
	{
		glm::mat4 transform   { 1.f };
		glm::vec3 colorDark   { 0.05f, 0.045f, 0.04f }; // cold smoke, top of plume
		glm::vec3 colorLit    { 0.55f, 0.25f,  0.10f }; // fire-lit underside
		float     opacity     = 0.6f;
		float     scrollSpeed = 0.15f;
		float     time        = 0.f;
		float     seed        = 0.f;
	};

	using VulkanHandle = uint32_t;
	static constexpr VulkanHandle kInvalidVulkanHandle = ~0u;

	struct VulkanBufferData
	{
		uint32_t             binding;
		VulkanHandle         handle;
		std::vector<uint8_t> data;
	};

	struct VulkanStorageImageRef
	{
		uint32_t     binding;
		VulkanHandle handle;
	};

	struct VulkanComputePass
	{
		std::string shaderSource;
		std::string debugName;
		std::vector<VulkanBufferData>      storageBuffers;
		std::vector<VulkanStorageImageRef> storageImages;
	};

	struct VulkanMeshUpload
	{
		VulkanHandle          handle;
		std::vector<uint8_t>  vertexData;
		std::vector<uint32_t> indices;
	};

	inline VulkanHandle AllocVulkanMeshHandle()
	{
		static std::atomic<VulkanHandle> s_Next { 0 };
		return s_Next.fetch_add(1, std::memory_order_relaxed);
	}

	struct VulkanMeshDraw
	{
		VulkanHandle mesh;
		glm::mat4    transform { 1.f };
		glm::vec4    baseColor { 1.f };
		bool         unlit     = false;

		/// In the BLAS/TLAS for DDGI to trace, but never rasterized — the visible render
		/// of this mesh belongs to the GL forward pass.
		bool         traceOnly = false;
	};

	inline bool HasRasterDraws(const std::vector<VulkanMeshDraw>& draws)
	{
		return std::any_of(draws.begin(), draws.end(),
		                   [](const VulkanMeshDraw& d) { return !d.traceOnly; });
	}

	// One unlit sphere billboarded into the scene. xyz = world centre, w = radius.
	struct VulkanSphereInstance
	{
		glm::vec4 positionRadius { 0.f, 0.f, 0.f, 1.f };
		glm::vec4 color          { 1.f };
	};


	// Octahedral tile sizes of the probe atlases, shared by the Vulkan technique that
	// writes them and every shader that samples them.
	inline constexpr int kDDGIIrradianceInterior = 8;
	inline constexpr int kDDGIDistanceInterior   = 16;

	// DDGI irradiance-field parameters for the frame. probeNumRays == 0 means no volume
	// this frame (DDGI off). Populated by the probe actor from its DDGIVolumeDesc.
	struct VulkanDDGIParams
	{
		glm::vec3  origin           { 0.f };
		glm::vec3  probeSpacing     { 1.f };
		glm::ivec3 probeCounts      { 0 };
		int        probeNumRays     = 0;
		glm::quat  probeRayRotation { 1.f, 0.f, 0.f, 0.f };
		bool       showSurfels      = false;

		// Shading-side only: how much of the traced irradiance the forward pass applies.
		// Below 1 where IBL is also on, since both feed the same indirect diffuse term.
		float      intensity        = 1.f;
	};

	inline constexpr uint32_t kVulkanMaxSceneLights = 20;

	struct VulkanSceneView
	{
		glm::mat4 view { 1.f };
		glm::mat4 proj { 1.f };
		glm::vec3 cameraPos {};
		glm::vec3 ambient {};

		uint32_t                                     lightCount = 0;
		std::array<Light, kVulkanMaxSceneLights>     lights;
	};

	/**
	 * Plain-data snapshot of everything one frame needs to render.
	 * Built on the main thread, consumed by the render thread.
	 *
	 * Use AllocBones() to bump-allocate bone matrices into the frame arena.
	 */
	struct RenderFrame
	{
		glm::vec4        clearColor { 0.1f, 0.1f, 0.1f, 1.f };
		DirectionalLight light;

		bool  bloomEnabled       = false;
		bool  toneMappingEnabled = false;
		float bloomStrength      = 1.0f;
		float bloomThreshold     = 0.8f;
		float renderScale        = 1.0f; // 0.25–1.0, scales all internal FBOs

		glm::mat4 viewProjection2D {};
		bool      overlay2D        = false; // 2D is a screen-space HUD: drawn after the upscale, untonemapped
		glm::mat4 viewProjection3D {};
		glm::mat4 view3D           {};   // separate view matrix — needed by clustered light culling
		glm::mat4 proj3D           {};   // separate projection matrix — needed to build the cluster grid
		glm::vec3 cameraWorldPos   {};
		Frustum   frustum3D        {};

		// Temporal AA — filled by SceneRenderer::PrepareTemporal, which also rewrites
		// proj3D / viewProjection3D above with this frame's jitter. The scene renders
		// with those; TAA reprojects with these, or the jitter reads as real motion.
		glm::mat4 viewProjection3DUnjittered {};
		glm::mat4 proj3DUnjittered           {};
		glm::mat4 prevViewProjection3D       {};
		glm::vec2 taaJitter                  {};  // UV units
		float     textureLodBias             = 0.f; // mip bias for material textures, <= 0
		bool      taaEnabled = false;
		bool      taaReset   = true;              // history invalid — don't blend it

		// Sun shadow map, filled by SceneRenderer::PrepareShadows. shadowMapID 0 = no shadow map this frame
		glm::mat4 lightViewProj {1.f};
		glm::vec4 shadowParams  {0.f};  // x = enabled, y = depth bias, z = normal offset (world), w = 1 / map size
		uint32_t  shadowMapID   = 0;

		uint32_t  viewportWidth  = 0;
		uint32_t  viewportHeight = 0;

		float bottomBarFraction = 0.f;
		VolumetricFogSettings fog;

		bool debugLights = false;

		// Skybox — HDR equirectangular background drawn behind the scene. Null = no skybox.
		Ref<Skybox> skybox;
		float       skyboxIntensity = 1.f;

		// Environment mapping — filled by Scene::BuildRenderFrame, consumed by ClusteredRenderer
		Ref<TextureCube> envMap;
		Ref<TextureCube> irradianceMap;   // diffuse IBL, sampled alongside envMap
		Ref<TextureCube> prefilteredMap;  // specular IBL mip chain, sampled alongside envMap
		float            envMapIntensity = 0.f;
		float            eta             = 0.667f;
		float            fresnelPower    = 5.f;

		bool                           bakeEnvMap    = false;
		glm::vec3                      bakeCapPos    = {};
		uint32_t                       bakeResolution = 512;
		std::shared_ptr<BakedEnvMap>   bakedEnvMapOut;  // render thread writes result here

		std::vector<QuadDraw>       quads;
		std::vector<TextDraw>       texts;
		std::vector<MeshDraw>       meshes;
		std::vector<StaticMeshDraw> staticMeshes;
		std::vector<FireQuadDraw>   fireQuads;
		std::vector<SmokeQuadDraw>  smokeQuads;
		std::vector<Light>          lights;
		std::vector<VulkanComputePass> vulkanPasses;
		std::vector<VulkanMeshUpload>  vulkanMeshUploads;
		std::vector<VulkanMeshDraw>    vulkanMeshDraws;
		std::vector<VulkanSphereInstance> vulkanDebugSpheres;
		VulkanDDGIParams               vulkanDDGI;

		// Scratch memory, set by Application before the frame is built and reset after Record().
		FrameArena* arena = nullptr;

		// Allocate count bone matrices from the arena and return a span.
		std::span<glm::mat4> AllocBones(size_t count)
		{
			if (!arena || count == 0) return {};
			auto* ptr = arena->Alloc<glm::mat4>(count);
			return { ptr, count };
		}
	};

	struct RecordedFrame
	{
		std::vector<CommandList>    passCmds;
		std::vector<VulkanComputePass> vulkanPasses;
		std::vector<VulkanMeshUpload>  vulkanMeshUploads;
		std::vector<VulkanMeshDraw>    vulkanMeshDraws;
		std::vector<VulkanSphereInstance> vulkanDebugSpheres;
		VulkanDDGIParams               vulkanDDGI;
		VulkanSceneView                vulkanView;
		uint32_t                       viewportWidth  = 0;
		uint32_t                    viewportHeight = 0;
		float                       renderScale    = 1.0f;
	};

}
