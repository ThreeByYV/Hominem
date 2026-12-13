#pragma once

#include "Hominem/Renderer/Geometry/SkinnedMesh.h"
#include "Hominem/Renderer/RHI/StorageBuffer.h"
#include "Hominem/Assets/SkinnedMeshData.h"

namespace Hominem {

	class OpenGLSkinnedMesh : public SkinnedMesh
	{
	public:
		OpenGLSkinnedMesh()  = default;
		~OpenGLSkinnedMesh() override;

		[[nodiscard]] std::expected<void, std::string> LoadFromFile(const std::string& filepath) override;
		[[nodiscard]] std::expected<void, std::string> LoadAdditionalAnimation(const std::string& filepath) override;

		void Render(const Ref<Shader>& shader, CommandList& cmd) override;
		Ref<SkinnedMeshInstance> CreateInstance() override;

		void GetBoneTransforms(float timeSeconds, std::vector<glm::mat4>& transforms,
			bool disableRootMotion = false) override;
		void GetBoneTransformsBlended(float timeSeconds, std::vector<glm::mat4>& transforms,
			uint32_t startAnimIndex, uint32_t endAnimIndex,
			float blendFactor, bool disableRootMotion = false) override;

		void GetBoneTransformsBlendedN(const std::vector<AnimBlendSample>& samples,
			std::vector<glm::mat4>& transforms, bool disableRootMotion = false) override;

		void        SetShader(const Ref<Shader>& shader) override { m_Shader = shader; }
		Ref<Shader> GetShader() const override                    { return m_Shader; }

		bool     HasSkeleton()       const override { return m_Skeleton.HasBones(); }
		bool     HasNormalMap()      const override;
		bool     HasMetalRoughness() const override;
		int      GetBoneCount()      const override { return m_Skeleton.GetBoneCount(); }
		uint32_t GetAnimationCount() const override { return m_Skeleton.GetAnimationCount(); }
		std::optional<uint32_t> FindAnimation(std::string_view name) const override { return m_Skeleton.FindAnimation(name); }
		float GetAnimationDuration(uint32_t slot) const override { return m_Skeleton.GetAnimationDuration(slot); }
		uint32_t GetVertexCount()    const override { return static_cast<uint32_t>(m_Positions.size()); }
		uint32_t GetIndexCount()     const override { return static_cast<uint32_t>(m_Indices.size()); }
		uint32_t GetSubmeshCount()   const override { return static_cast<uint32_t>(m_Submeshes.size()); }

		Skeleton&       GetSkeleton()       override { return m_Skeleton; }
		const Skeleton& GetSkeleton() const override { return m_Skeleton; }

		std::optional<glm::mat4> GetBoneWorldTransform(const std::string& name) const override
		{
			return m_Skeleton.GetBoneWorldTransform(name);
		}
		std::vector<std::string> GetBoneNames() const override
		{
			return m_Skeleton.GetBoneNames();
		}

	private:
		friend class OpenGLSkinnedMeshInstance;

		enum BufferType { INDEX_BUFFER = 0, POSITION_BUFFER, TEXCOORD_BUFFER, NORMAL_BUFFER, BONE_BUFFER, NUM_BUFFERS };

		void CreateGPUBuffers();
		void ReleaseGPUResources();
		void UploadToGPU();
		void DrawSubmeshes(const Ref<Shader>& shader, CommandList& cmd);
		void CreateComputeSSBOs();
		void BuildRestPose(std::vector<glm::vec4>& pos, std::vector<glm::vec4>& norm, std::vector<glm::vec4>& tan) const;

		// GL handles
		uint32_t m_VAO                  = 0;
		uint32_t m_Buffers[NUM_BUFFERS] = { 0 };

		// Compute skinning inputs, shared by every instance. Outputs live on the instances
		Ref<StorageBuffer> m_InPosSSBO;
		Ref<StorageBuffer> m_InNormSSBO;
		Ref<StorageBuffer> m_InTanSSBO;
		Ref<StorageBuffer> m_InBoneDataSSBO;
		Ref<StorageBuffer> m_BoneSSBO;  // reuploaded before each instance's dispatch
		Ref<ComputeShader> m_ComputeShader;

		// CPU geometry kept resident for SSBO creation and submesh draw.
		std::vector<glm::vec3>      m_Positions;
		std::vector<glm::vec3>      m_Normals;
		std::vector<glm::vec4>      m_Tangents;
		std::vector<glm::vec2>      m_TexCoords;
		std::vector<uint32_t>       m_Indices;
		std::vector<SkinnedSubmesh> m_Submeshes;
		std::vector<VertexBoneData> m_VertexBoneData;
		std::vector<Material>       m_Materials;
		std::vector<glm::mat4>      m_BoneCache;

		Skeleton    m_Skeleton;
		Ref<Shader> m_Shader;
	};

	class OpenGLSkinnedMeshInstance : public SkinnedMeshInstance
	{
	public:
		explicit OpenGLSkinnedMeshInstance(Ref<OpenGLSkinnedMesh> mesh) : m_Mesh(std::move(mesh)) {}

		void Dispatch(std::span<const glm::mat4> bones, CommandList& cmd) override;
		void Bind(CommandList& cmd) override;
		const SkinnedMesh* GetMesh() const override { return m_Mesh.get(); }

	private:
		bool EnsureOutputs(CommandList& cmd);
		void BindOutputs(CommandList& cmd);

		Ref<OpenGLSkinnedMesh> m_Mesh;

		// Skinned positions ping-pong: the velocity buffer needs last frame's deformed
		// vertices, not just last frame's actor transform, or limbs ghost while the body
		// tracks correctly. m_PosIdx selects which half is current
		Ref<StorageBuffer> m_OutPos[2];
		Ref<StorageBuffer> m_OutNorm;
		Ref<StorageBuffer> m_OutTan;
		uint32_t           m_PosIdx      = 0;
		uint32_t           m_VertCount   = 0;      // 0 until the outputs exist
		bool               m_Skinned     = false;  // skinned in an earlier frame
		bool               m_HasPrevPose = false;  // the other half holds last frame's pose
	};

}
