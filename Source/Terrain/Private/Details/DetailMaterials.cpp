#include "Details/DetailMaterials.h"

#include "Shalltear/Core/Asset/AssetDatabase.h"
#include "Shalltear/Core/Graphics/MeshAsset.h"
#include "Shalltear/Core/Graphics/RenderSystem.h"
#include "Shalltear/Core/Graphics/ShaderAsset.h"
#include "Shalltear/Core/Graphics/TextureAsset.h"
#include "Shalltear/Core/Log.h"
#include "Shalltear/Core/StringHash.h"

#include "Details/DetailFormat.h"
#include "TerrainShaders.h"

#include <algorithm>
#include <cstring>
#include <iterator>

namespace Shalltear::TerrainImpl {

	namespace {

		struct EngineDetailMaterial {
			Guid guid;
			const char* path;
			DetailProgram program;
			Handle<MaterialAsset> loaded;
			bool warned = false;
		};

		EngineDetailMaterial _grassMaterial{GrassDetailMaterial, "engine://Materials/TerrainDetail.mat", DetailProgram::Compact};
		EngineDetailMaterial _meshMaterial{MeshDetailMaterial, "engine://Materials/TerrainDetailMesh.mat", DetailProgram::Compact};
		EngineDetailMaterial _largeMeshMaterial{DefaultMaterial, "engine://Materials/Default.mat", DetailProgram::Surface};

		constexpr const char* KIND_PARAMS[] = {"healthyColor", "dryColor", "sizeRange", "alignToGround", "bending"};

		EngineDetailMaterial& EngineMaterialOf(const TerrainDetail& detail) {
			if (detail.mode == TerrainDetailMode::Grass) {
				return _grassMaterial;
			}
			const MeshAsset* mesh = detail.mesh.Get();
			const bool large = mesh && !mesh->submeshes.empty() && mesh->submeshes[0].indexCount > MAX_PULLED_INDICES;
			return large ? _largeMeshMaterial : _meshMaterial;
		}

		MaterialAsset* LoadDetailMaterial(EngineDetailMaterial& material) {
			if (MaterialAsset* loaded = material.loaded.Get()) {
				return loaded;
			}
			Asset* asset = AssetDatabase::LoadAssetByGuid(material.guid);
			if (asset && asset->GetAssetTypeId() == StringHash("MaterialAsset")) {
				material.loaded = Handle<MaterialAsset>(static_cast<MaterialAsset*>(asset));
				return material.loaded.Get();
			}
			if (!material.warned) {
				material.warned = true;
				SLT_LOG_WARN("Terrain", "{} can't be loaded (terrain details using it not drawn)", material.path);
			}
			return nullptr;
		}

		const char* TextureSlotOf(const ShaderAsset& shader, DetailProgram program) {
			const bool declared = std::any_of(shader.resources.begin(), shader.resources.end(), [](const ShaderResourceInfo& resource) {
				return resource.set == MATERIAL_DESCRIPTOR_SET && resource.name == DETAIL_TEXTURE_SLOT;
			});
			return declared || program == DetailProgram::Compact ? DETAIL_TEXTURE_SLOT : SURFACE_TEXTURE_SLOT;
		}

		void BindTexture(MaterialAsset& material, const char* slot, const TextureAsset* texture) {
			const StringHash hash{std::string_view{slot}};
			const Handle<TextureAsset> resolved = texture ? Handle<TextureAsset>(const_cast<TextureAsset*>(texture)) : Handle<TextureAsset>{};
			for (MaterialAsset::TextureParam& param : material.textures) {
				if (param.hash == hash) {
					if (Asset* loaded = param.texture.IsValid() ? param.resolved.Get() : nullptr) {
						AssetDatabase::UnloadAsset(loaded);
					}
					param.texture = Guid{};
					param.resolved = resolved;
					return;
				}
			}
			material.textures.push_back({str(slot), hash, Guid{}, resolved});
		}

		bool IsKindParam(StringHash hash) {
			return std::any_of(std::begin(KIND_PARAMS), std::end(KIND_PARAMS), [hash](const char* name) { return hash == StringHash{std::string_view{name}}; });
		}

		bool SameParam(const MaterialAsset::Param& a, const MaterialAsset::Param& b) {
			return a.kind == b.kind && a.integer == b.integer && std::memcmp(a.numbers, b.numbers, sizeof(a.numbers)) == 0;
		}

		bool SameLook(const DetailMaterial& made, const MaterialAsset& source, u32 shaderVersion) {
			const MaterialAsset& mine = *made.instance.Get();
			const bool bothSides = made.program == DetailProgram::Surface && made.mode == TerrainDetailMode::Grass;
			if (mine.shaderGuid != source.shaderGuid || made.shaderVersion != shaderVersion || mine.keywordHash != source.keywordHash ||
				mine.blend != source.blend || (!bothSides && mine.cull != source.cull) || mine.alphaClipThreshold != source.alphaClipThreshold ||
				mine.sortingPriority != source.sortingPriority) {
				return false;
			}
			return std::all_of(source.textures.begin(), source.textures.end(), [&](const MaterialAsset::TextureParam& texture) {
				const auto copied = std::find_if(mine.textures.begin(), mine.textures.end(),
												 [&](const MaterialAsset::TextureParam& param) { return param.hash == texture.hash; });
				return (made.textureSlot && texture.name == made.textureSlot) || (copied != mine.textures.end() && copied->texture == texture.texture);
			});
		}

		void CopyParams(DetailMaterial& made, const MaterialAsset& source) {
			MaterialAsset& mine = *made.instance.Get();
			for (const MaterialAsset::Param& param : source.params) {
				if (made.program == DetailProgram::Compact && IsKindParam(param.hash)) {
					continue;
				}
				const MaterialAsset::Param* copied = mine.FindParam(param.hash);
				if (!copied || !SameParam(*copied, param)) {
					mine.SetParam(param.name, param);
				}
			}
		}

		DetailProgram DetailProgramOf(const MaterialAsset* material) {
			const ShaderAsset* shader = material ? material->shader.Get() : nullptr;
			if (!shader) {
				return DetailProgram::None;
			}
			if (RenderSystem::IsMeshSurface(*material)) {
				return DetailProgram::Surface;
			}
			const UniformBlockLayout* params = shader->GetMaterialParamLayout();
			const bool sized = params && std::any_of(params->members.begin(), params->members.end(), [](const UniformMember& member) { return member.name == "sizeRange"; });
			return sized && shader->pushConstantSize == sizeof(GPUDetailPush) ? DetailProgram::Compact : DetailProgram::None;
		}

	} // anonymous namespace

	Guid DrawnDetailMaterial(const TerrainDetail& detail, DetailProgram& outProgram) {
		const MaterialAsset* material = detail.material.Get();
		outProgram = DetailProgramOf(material);
		if (outProgram != DetailProgram::None) {
			return material->assetId;
		}
		const EngineDetailMaterial& engine = EngineMaterialOf(detail);
		outProgram = engine.program;
		return engine.guid;
	}

	MaterialAsset* SyncDetailMaterial(DetailMaterial& made, const TerrainDetail& detail) {
		MaterialAsset* source = detail.material.Get();
		DetailProgram program = DetailProgramOf(source);
		if (program == DetailProgram::None) {
			if (source && made.refused != source->GetInstanceId()) {
				made.refused = source->GetInstanceId();
				SLT_LOG_WARN("Terrain", "material '{}' can't draw terrain details (using the engine's). "
										"Use a mesh surface or a shader with TerrainDetail.hlsli",
							 source->virtualPath);
			}
			EngineDetailMaterial& engine = EngineMaterialOf(detail);
			source = LoadDetailMaterial(engine);
			program = engine.program;
		}
		const ShaderAsset* shader = source ? source->shader.Get() : nullptr;
		if (!shader) {
			DestroyDetailMaterial(made);
			return nullptr;
		}
		const bool grass = detail.mode == TerrainDetailMode::Grass;
		if (!made.instance.IsValid() || made.source.Get() != source || made.program != program || made.mode != detail.mode ||
			!SameLook(made, *source, shader->version)) {
			DestroyDetailMaterial(made);
			made.instance = MaterialAsset::CreateInstance(Handle<MaterialAsset>(source));
			made.source = Handle<MaterialAsset>(source);
			made.shaderVersion = shader->version;
			made.program = program;
			made.mode = detail.mode;
			made.textureSlot = grass ? TextureSlotOf(*shader, program) : nullptr;
		}
		MaterialAsset* material = made.instance.Get();
		if (!material) {
			return nullptr;
		}
		CopyParams(made, *source);
		if (program == DetailProgram::Surface && grass) {
			// grass mesh has a front face per side
			material->cull = RHI::CullMode::Back;
		}
		if (const TextureAsset* texture = grass ? detail.texture.Get() : nullptr; texture != made.texture) {
			made.texture = texture;
			BindTexture(*material, made.textureSlot, texture);
		}
		const Color sizes(detail.minWidth, detail.maxWidth, detail.minHeight, detail.maxHeight);
		if (program == DetailProgram::Compact && (!(made.healthy == detail.healthyColor) || !(made.dry == detail.dryColor) || !(made.sizes == sizes) ||
												  made.align != detail.alignToGround || made.bending != detail.bending)) {
			made.healthy = detail.healthyColor;
			made.dry = detail.dryColor;
			made.sizes = sizes;
			made.align = detail.alignToGround;
			made.bending = detail.bending;
			material->SetColor("healthyColor", detail.healthyColor);
			material->SetColor("dryColor", detail.dryColor);
			material->SetColor("sizeRange", sizes);
			material->SetFloat("alignToGround", detail.alignToGround);
			material->SetFloat("bending", detail.bending);
		}
		return material;
	}

	void DestroyDetailMaterial(DetailMaterial& made) {
		if (MaterialAsset* instance = made.textureSlot ? made.instance.Get() : nullptr) {
			// unload would release a texture never loaded
			BindTexture(*instance, made.textureSlot, nullptr);
		}
		MaterialAsset::DestroyInstance(made.instance);
		const u64 refused = made.refused;
		made = DetailMaterial{};
		made.refused = refused;
	}

} // namespace Shalltear::TerrainImpl
