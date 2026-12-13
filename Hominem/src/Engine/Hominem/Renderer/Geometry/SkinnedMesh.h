#pragma once

#include <vector>
#include <span>
#include <string>
#include <optional>

#include <glm/glm.hpp>

#include "Hominem/Renderer/RHI/Texture.h"
#include "Hominem/Renderer/RHI/Shader.h"
#include "Hominem/Renderer/Geometry/Material.h"
#include "Hominem/Renderer/RHI/CommandList.h"
#include "Hominem/Core/AsyncLoad.h"
#include "Hominem/Renderer/Geometry/Skeleton.h"

namespace Hominem {

	class SkinnedMesh;

	/// One figure's skinned output. Each figure drawing a mesh owns one, so figures sharing a
	/// mesh keep their own pose, and the shadow and scene passes both draw the pose skinned
	/// once this frame
	//todo: add a skin cache for when there are lots of skinned characters: a few big shared
	//      buffers sub-allocated per instance, LRU eviction, skip off-screen ones, batched dispatch
	class SkinnedMeshInstance : public RefCounted
	{
	public:
		~SkinnedMeshInstance() override = default;

		/// Upload bone matrices and run GPU skinning into this instance's output. Once per frame
		virtual void Dispatch(std::span<const glm::mat4> bones, CommandList& cmd) = 0;

		/// Binds this instance's skinned output (bindings 3-7) for the draw that follows
		virtual void Bind(CommandList& cmd) = 0;

		virtual const SkinnedMesh* GetMesh() const = 0;
	};

	class SkinnedMesh : public RefCounted
	{
	public:
		~SkinnedMesh() override = default;

		[[nodiscard]] virtual std::expected<void, std::string> LoadFromFile(const std::string& filepath) = 0;
		[[nodiscard]] virtual std::expected<void, std::string> LoadAdditionalAnimation(const std::string& filepath) = 0;

		/// Records draw commands for this mesh into cmd.
		virtual void Render(const Ref<Shader>& shader, CommandList& cmd) = 0;

		/// New skinned output for one figure drawing this mesh. Safe to call off the render thread
		virtual Ref<SkinnedMeshInstance> CreateInstance() = 0;

		virtual void GetBoneTransforms(float timeSeconds, std::vector<glm::mat4>& transforms,
			bool disableRootMotion = false) = 0;

		virtual void GetBoneTransformsBlended(float timeSeconds, std::vector<glm::mat4>& transforms,
			uint32_t startAnimIndex, uint32_t endAnimIndex,
			float blendFactor, bool disableRootMotion = false) = 0;

		/// Blend any number of loaded animations by weight.
		virtual void GetBoneTransformsBlendedN(const std::vector<AnimBlendSample>& samples,
			std::vector<glm::mat4>& transforms, bool disableRootMotion = false) = 0;

		virtual void         SetShader(const Ref<Shader>& shader) = 0;
		virtual Ref<Shader>  GetShader() const = 0;

		virtual bool     HasSkeleton()       const = 0;
		virtual int      GetBoneCount()      const = 0;
		virtual uint32_t GetAnimationCount() const = 0;
		/// Slot of the animation with this name (glTF/FBX clip name), if any.
		virtual std::optional<uint32_t> FindAnimation(std::string_view name) const = 0;
		virtual float GetAnimationDuration(uint32_t slot) const = 0; ///< seconds
		virtual uint32_t GetVertexCount()    const = 0;
		virtual uint32_t GetIndexCount()     const = 0;
		virtual uint32_t GetSubmeshCount()   const = 0;

		virtual Skeleton&       GetSkeleton()       = 0;
		virtual const Skeleton& GetSkeleton() const = 0;

		/// @brief Mesh-space transform of the named bone after the last animation update; multiply
		/// by the actor's world transform for world space.
		/// Returns nullopt when the mesh has no skeleton or the bone name is not found —
		/// callers should fall back to a hardcoded position in that case.
		virtual std::optional<glm::mat4>  GetBoneWorldTransform(const std::string& name) const = 0;
		virtual std::vector<std::string>  GetBoneNames() const = 0;

		/// Any material has the map; picks the shader variant.
		virtual bool HasNormalMap()      const = 0;
		virtual bool HasMetalRoughness() const = 0;

		static Ref<SkinnedMesh> Create();

	protected:
	};

}
