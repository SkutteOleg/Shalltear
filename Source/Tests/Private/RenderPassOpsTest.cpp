#include "TestsPCH.h"

#include "Graphics/CommandAudit.h"
#include "Graphics/GraphicsSettings.h"
#include "Graphics/RenderGraph.h"

#include "PassProbes.h"

#include "Shalltear/Core/Asset.h"
#include "Shalltear/Core/Graphics.h"
#include "Shalltear/Core/Graphics/FullScreenPass.h"
#include "Shalltear/Core/Scene.h"
#include "Shalltear/Core/Settings.h"
#include "Shalltear/Core/Window.h"

#include <atomic>
#include <chrono>
#include <filesystem>
#include <format>
#include <string>

using namespace Shalltear;
using namespace Shalltear::GraphicsInternal;

namespace {

	std::filesystem::path FindRepoDir(const char* relative) {
		std::error_code ec;
		std::filesystem::path probe = std::filesystem::current_path(ec);
		for (int depth = 0; depth < 6 && !probe.empty(); ++depth) {
			std::filesystem::path candidate = probe / relative;
			if (std::filesystem::exists(candidate, ec)) {
				return candidate;
			}
			std::filesystem::path parent = probe.parent_path();
			if (parent == probe) {
				break;
			}
			probe = parent;
		}
		return {};
	}

	struct SeenAttachment {
		RHI::TextureHandle texture;
		RHI::TextureHandle resolve;
		RHI::LoadOp load = RHI::LoadOp::Load;
		RHI::StoreOp store = RHI::StoreOp::Store;
		u32 layer = 0;
		u32 mip = 0;
		bool depth = false;

		bool SameImage(const SeenAttachment& other) const {
			return texture == other.texture && layer == other.layer && mip == other.mip;
		}
	};

	struct SeenRenderPass {
		i32 group = -1;
		Vector<SeenAttachment> attachments{GetMemoryResource(MemTag::Graphics)};
	};

	class RenderPassLog : public RHI::CommandAudit {
	public:
		Vector<str> groups{GetMemoryResource(MemTag::Graphics)};
		Vector<SeenRenderPass> passes{GetMemoryResource(MemTag::Graphics)};
		u32 resolves = 0;

		RenderPassLog() { RHI::SetCommandAudit(this); }
		~RenderPassLog() override { RHI::SetCommandAudit(nullptr); }

		RenderPassLog(const RenderPassLog&) = delete;
		RenderPassLog& operator=(const RenderPassLog&) = delete;

		void Breadcrumb(const char* name) override { groups.emplace_back(name ? name : ""); }

		void BeginRenderPass(const RHI::RenderPassDesc& desc) override {
			SeenRenderPass& seen = passes.emplace_back();
			seen.group = static_cast<i32>(groups.size()) - 1;
			for (const RHI::RenderPassDesc::Attachment& attachment : desc.colorAttachments) {
				seen.attachments.push_back({attachment.texture, attachment.resolve, attachment.load, attachment.store, attachment.layer, attachment.mip, false});
			}
			if (desc.depth) {
				seen.attachments.push_back({desc.depth->texture, {}, desc.depth->load, desc.depth->store, desc.depth->layer, 0, true});
			}
		}

		void Resolve(RHI::TextureHandle, RHI::TextureHandle) override { ++resolves; }

		void Clear() {
			groups.clear();
			passes.clear();
			resolves = 0;
		}
	};

	struct Audit {
		Vector<str> undeclared{GetMemoryResource(MemTag::Graphics)};
		Vector<str> needlessLoads{GetMemoryResource(MemTag::Graphics)};
		Vector<str> lostStores{GetMemoryResource(MemTag::Graphics)};
		Vector<str> needlessStores{GetMemoryResource(MemTag::Graphics)};
		Vector<str> strayResolves{GetMemoryResource(MemTag::Graphics)};
		u32 checked = 0;
		u32 resolvedOnPass = 0;
		u32 resolvedAndDropped = 0;
		u32 multisampledStores = 0;
	};

	str Joined(const Vector<str>& lines) {
		str out;
		for (const str& line : lines) {
			out += line;
			out += '\n';
		}
		return out;
	}

	bool OwnsATexture(const RenderGraph& graph, const GraphPass& pass) {
		for (u16 i = 0; i < pass.accessCount; ++i) {
			const GraphAccess& access = graph.GetAccess(pass.firstAccess + i);
			const GraphResourceKind kind = graph.GetResource(access.resource).kind;
			if (access.write && (kind == GraphResourceKind::Imported || kind == GraphResourceKind::Transient)) {
				return true;
			}
		}
		return false;
	}

	i32 WriteSlotOf(const RenderGraph& graph, const GraphPass& pass, RHI::TextureHandle texture) {
		for (u16 i = 0; i < pass.accessCount && i < MAX_PASS_ACCESSES; ++i) {
			if (graph.GetAccess(pass.firstAccess + i).write && pass.textures[i] == texture) {
				return i;
			}
		}
		return -1;
	}

	bool DrawnInGroup(const RenderPassLog& log, size_t first, size_t last, i32 group, const SeenAttachment& attachment) {
		for (size_t index = first; index < last; ++index) {
			if (log.passes[index].group != group) {
				continue;
			}
			for (const SeenAttachment& other : log.passes[index].attachments) {
				if (other.SameImage(attachment)) {
					return true;
				}
			}
		}
		return false;
	}

	Audit AuditLastFrame(const RenderPassLog& log) {
		Audit audit;
		const RenderGraph* graph = GetFrameGraph();
		if (!graph) {
			ADD_FAILURE() << "no frame graph";
			return audit;
		}
		Vector<u32> executed{GetMemoryResource(MemTag::Graphics)};
		for (u32 index = 0; index < graph->GetPassCount(); ++index) {
			if (graph->IsPassLive(index) && !graph->IsPassFolded(index)) {
				executed.push_back(index);
			}
		}
		EXPECT_EQ(executed.size(), log.groups.size());
		for (size_t group = 0; group < executed.size() && group < log.groups.size(); ++group) {
			const GraphPass& pass = graph->GetPass(executed[group]);
			EXPECT_EQ(log.groups[group], str(pass.name));
			if (!OwnsATexture(*graph, pass)) {
				continue;
			}
			for (size_t index = 0; index < log.passes.size(); ++index) {
				const SeenRenderPass& seen = log.passes[index];
				if (seen.group != static_cast<i32>(group)) {
					continue;
				}
				for (const SeenAttachment& attachment : seen.attachments) {
					++audit.checked;
					const str where = std::format("{} ({}, layer {}, mip {})", pass.name, attachment.depth ? "depth" : "color", attachment.layer,
												  attachment.mip);
					const i32 slot = WriteSlotOf(*graph, pass, attachment.texture);
					if (slot < 0) {
						audit.undeclared.push_back(where);
						continue;
					}
					const GraphAccess& access = graph->GetAccess(pass.firstAccess + static_cast<u32>(slot));
					const bool multisampled = graph->GetResource(access.resource).desc.samples > 1;
					const bool drawnBefore = DrawnInGroup(log, 0, index, seen.group, attachment);
					const bool drawnAgain = DrawnInGroup(log, index + 1, log.passes.size(), seen.group, attachment);
					if (attachment.load == RHI::LoadOp::Load && !drawnBefore && !access.loads) {
						audit.needlessLoads.push_back(where);
					}
					if (drawnAgain) {
						if (attachment.store != RHI::StoreOp::Store) {
							audit.lostStores.push_back(where + ", drawn again in its pass");
						}
					} else {
						if (attachment.store == RHI::StoreOp::DontCare && access.stores) {
							audit.lostStores.push_back(where);
						}
						if (attachment.store == RHI::StoreOp::Store && !access.stores && (attachment.depth || multisampled)) {
							audit.needlessStores.push_back(where);
						}
						if (multisampled && attachment.store == RHI::StoreOp::Store) {
							++audit.multisampledStores;
						}
					}
					if (attachment.resolve.IsValid()) {
						++audit.resolvedOnPass;
						audit.resolvedAndDropped += attachment.store == RHI::StoreOp::DontCare ? 1u : 0u;
						if (!(attachment.resolve == pass.resolveTarget) || !(attachment.texture == pass.resolveSource)) {
							audit.strayResolves.push_back(where);
						}
					}
				}
			}
		}
		return audit;
	}

	enum class Extras : u8 {
		None,
		Lines,
		Debug
	};

	class RenderPassOpsTest : public ::testing::Test {
	protected:
		bool _up = false;
		bool _mounted = false;
		bool _projectMounted = false;
		std::filesystem::path _root;
		ViewTargetId _target = INVALID_VIEW_TARGET;
		Handle<Scene> _scene;

		bool InitializeAt(i32 samples) {
			static std::atomic<u64> counter{0};
			const u64 stamp = static_cast<u64>(std::chrono::steady_clock::now().time_since_epoch().count());
			_root = std::filesystem::temp_directory_path() /
					("shalltear_passops_" + std::to_string(stamp) + "_" + std::to_string(counter.fetch_add(1)));
			std::filesystem::create_directories(_root / "Assets");

			SettingsPaths paths;
			paths.project = Path((_root / "ProjectSettings.ini").generic_string());
			Settings::Initialize(paths);
			_up = true;
			const std::filesystem::path engineAssets = FindRepoDir("EngineAssets");
			if (!engineAssets.empty()) {
				FileSystem::Mount("engine", Path(engineAssets.generic_string()));
				_mounted = true;
			}
			FileSystem::Mount("project", Path(_root.generic_string()));
			_projectMounted = true;
			AssetDatabase::Initialize();
			WindowSystem::Initialize();
			RenderSystem::Initialize();
			SceneSystem::Initialize();
			if (!RenderSystem::IsRenderingAvailable()) {
				return false;
			}

			const Guid profileId = AssetDatabase::CreateAsset(Path("project://Assets/Ops.slprofile"), StringHash("GraphicsProfile"));
			EXPECT_TRUE(profileId.IsValid());
			auto* profile = static_cast<GraphicsProfile*>(AssetDatabase::LoadAssetByGuid(profileId));
			if (!profile) {
				ADD_FAILURE() << "profile didn't load";
				return false;
			}
			profile->msaa = samples;
			GraphicsSettings* settings = Settings::DeclareCategory<GraphicsSettings>("Graphics", SettingScope::Project, true);
			if (!settings) {
				ADD_FAILURE() << "no graphics settings";
				return false;
			}
			settings->qualityProfiles = profileId.ToString();
			settings->qualityLevel = 0;
			Settings::NotifyChanged("Graphics", "qualityLevel");

			_scene = SceneSystem::CreateScene("Ops");
			Asset* mesh = AssetDatabase::LoadAsset(Path("engine://Meshes/Cube.primitive"));
			Asset* material = AssetDatabase::LoadAsset(Path("engine://Materials/Default.mat"));
			if (!mesh || !material) {
				ADD_FAILURE() << "engine assets missing";
				return false;
			}
			Handle<SceneObject> ground = SceneSystem::CreateObject("Ground", _scene);
			ground->SetLocalPosition(Vec3(0.0f, -1.0f, 0.0f));
			ground->SetLocalScale(Vec3(20.0f, 0.4f, 20.0f));
			Handle<MeshRenderer> groundRenderer = ground->AddComponent<MeshRenderer>();
			groundRenderer->SetMesh(Handle<MeshAsset>(static_cast<MeshAsset*>(mesh)));
			groundRenderer->SetMaterial(0, Handle<MaterialAsset>(static_cast<MaterialAsset*>(material)));
			Handle<SceneObject> block = SceneSystem::CreateObject("Block", _scene);
			block->SetLocalPosition(Vec3(0.5f, 1.0f, 0.0f));
			Handle<MeshRenderer> blockRenderer = block->AddComponent<MeshRenderer>();
			blockRenderer->SetMesh(Handle<MeshAsset>(static_cast<MeshAsset*>(mesh)));
			blockRenderer->SetMaterial(0, Handle<MaterialAsset>(static_cast<MaterialAsset*>(material)));
			Handle<SceneObject> sun = SceneSystem::CreateObject("Sun", _scene);
			sun->SetLocalRotation(Quat::FromEuler(Vec3(50.0f, 30.0f, 0.0f)));
			sun->AddComponent<Light>()->SetIntensity(2.0f);

			_target = RenderSystem::CreateViewTarget({64, 64});
			EXPECT_NE(_target, INVALID_VIEW_TARGET);
			return _target != INVALID_VIEW_TARGET;
		}

		void RenderFrames(u32 frames, Extras extras) {
			const Vec3 eye(-5.0f, 6.0f, -9.0f);
			const DebugLine lines[] = {
				{Vec3(-1.5f, -1.5f, 0.0f), Vec3(1.5f, 1.5f, 0.0f), Color32(255, 255, 255, 255)},
			};
			for (u32 frame = 0; frame < frames; ++frame) {
				ViewDesc desc;
				desc.view = Mat4::LookAt(eye, Vec3::Zero());
				desc.projection = Mat4::PerspectiveReverseZ(55.0f, 1.0f, 0.1f, 200.0f);
				desc.cameraPosition = eye;
				desc.clearColor = Color::Black();
				if (extras == Extras::Lines) {
					desc.lines = lines;
					desc.overlayLines = lines;
				}
				if (extras == Extras::Debug) {
					desc.debugView = DebugView::Normals;
					desc.debugOverlay = DebugOverlay::DirectionalAtlas;
				}
				RenderSystem::SubmitView(_target, desc);
				RenderSystem::RenderAll();
			}
		}

		void Shutdown() {
			if (!_up) {
				return;
			}
			_up = false;
			if (_target != INVALID_VIEW_TARGET) {
				RenderSystem::DestroyViewTarget(_target);
				_target = INVALID_VIEW_TARGET;
			}
			_scene = {};
			SceneSystem::Terminate();
			AssetDatabase::Terminate();
			RenderSystem::Terminate();
			WindowSystem::Terminate();
			if (_mounted) {
				FileSystem::Unmount("engine");
			}
			if (_projectMounted) {
				FileSystem::Unmount("project");
			}
			_mounted = false;
			_projectMounted = false;
			Settings::Terminate();
			std::error_code ec;
			std::filesystem::remove_all(_root, ec);
		}

		void TearDown() override { Shutdown(); }
	};

} // anonymous namespace

TEST_F(RenderPassOpsTest, EachAttachmentStatesLoadAndStore) {
	for (i32 samples : {1, 4}) {
		SCOPED_TRACE(samples);
		Shutdown();
		if (!InitializeAt(samples)) {
			GTEST_SKIP() << "no Vulkan device available";
		}
		for (Extras extras : {Extras::None, Extras::Lines, Extras::Debug}) {
			RenderFrames(2, extras);
			RenderPassLog log;
			RenderFrames(1, extras);
			const Audit audit = AuditLastFrame(log);
			EXPECT_GT(audit.checked, 0u);
			EXPECT_TRUE(audit.undeclared.empty()) << Joined(audit.undeclared);
			EXPECT_TRUE(audit.lostStores.empty()) << Joined(audit.lostStores);
			EXPECT_TRUE(audit.needlessStores.empty()) << Joined(audit.needlessStores);
			EXPECT_TRUE(audit.strayResolves.empty()) << Joined(audit.strayResolves);
		}
	}
}

TEST_F(RenderPassOpsTest, MSAAResolvesOnThePass) {
	if (!InitializeAt(4)) {
		GTEST_SKIP() << "no Vulkan device available";
	}
	RenderFrames(1, Extras::None);
	if (RenderSystem::GetSampleCount() != 4) {
		GTEST_SKIP() << "adapter doesn't offer 4x on the scene chain";
	}
	for (Extras extras : {Extras::None, Extras::Lines}) {
		RenderFrames(2, extras);
		RenderPassLog log;
		RenderFrames(1, extras);
		const Audit audit = AuditLastFrame(log);
		EXPECT_EQ(log.resolves, 0u);
		EXPECT_EQ(audit.resolvedOnPass, 1u);
		EXPECT_EQ(audit.resolvedAndDropped, 1u);
		if (extras == Extras::None) {
			EXPECT_EQ(audit.multisampledStores, 0u);
		}
		ASSERT_NE(GetFrameGraph(), nullptr);
		EXPECT_EQ(GetFrameGraph()->GetFoldedPassCount(), 1u);
	}
}

TEST_F(RenderPassOpsTest, NoPassLoadsWhatItOverwrites) {
	for (i32 samples : {1, 4}) {
		SCOPED_TRACE(samples);
		Shutdown();
		if (!InitializeAt(samples)) {
			GTEST_SKIP() << "no Vulkan device available";
		}
		for (Extras extras : {Extras::None, Extras::Lines, Extras::Debug}) {
			RenderFrames(2, extras);
			RenderPassLog log;
			RenderFrames(1, extras);
			const Audit audit = AuditLastFrame(log);
			EXPECT_GT(audit.checked, 0u);
			EXPECT_TRUE(audit.needlessLoads.empty()) << Joined(audit.needlessLoads);
		}
	}
}

TEST_F(RenderPassOpsTest, SceneColorAndDepthlessProceduralRowFoldBothResolves) {
	if (!InitializeAt(4)) {
		GTEST_SKIP() << "no Vulkan device available";
	}
	RenderFrames(1, Extras::None);
	if (RenderSystem::GetSampleCount() != 4) {
		GTEST_SKIP() << "adapter doesn't offer 4x on the scene chain";
	}

	FileSystem::WriteTextFile(Path((_root / "Rotate.hlsl").generic_string()), PassProbes::CHANNEL_ROTATE_SHADER);
	Asset* shader = AssetDatabase::LoadAsset(Path("project://Rotate.hlsl"));
	if (!shader) {
		GTEST_SKIP() << "dxcompiler unavailable";
	}
	FileSystem::WriteTextFile(Path((_root / "Rotate.mat").generic_string()),
							  str("{\n\t\"shader\": \"") + shader->assetId.ToString() + "\"\n}\n");
	auto* material = static_cast<MaterialAsset*>(AssetDatabase::LoadAsset(Path("project://Rotate.mat")));
	ASSERT_NE(material, nullptr);
	material->SetColor("tint", Color::White());

	FullScreenPass row;
	row.point = PassPoint::Post;
	row.material = Handle<MaterialAsset>(material);
	const Handle<RenderPass> rows[] = {Handle<RenderPass>(&row)};

	auto submit = [&](const Color& clear) {
		const Vec3 eye(-5.0f, 6.0f, -9.0f);
		ViewDesc desc;
		desc.view = Mat4::LookAt(eye, Vec3::Zero());
		desc.projection = Mat4::PerspectiveReverseZ(55.0f, 1.0f, 0.1f, 200.0f);
		desc.cameraPosition = eye;
		desc.clearColor = clear;
		desc.passes = rows;
		RenderSystem::SubmitView(_target, desc);
		RenderSystem::RenderAll();
	};

	const Color clear(0.8f, 0.2f, 0.1f, 1.0f);
	submit(clear);

	RenderPassLog log;
	submit(clear);

	EXPECT_EQ(log.resolves, 0u);
	ASSERT_NE(GetFrameGraph(), nullptr);
	EXPECT_EQ(GetFrameGraph()->GetFoldedPassCount(), 2u);

	u32 attachedResolves = 0;
	bool sawRowPass = false;
	bool rowResolved = false;
	bool rowAttachedDepth = false;
	for (const SeenRenderPass& seen : log.passes) {
		const bool isRow = seen.group >= 0 && static_cast<size_t>(seen.group) < log.groups.size() &&
						   log.groups[static_cast<size_t>(seen.group)] == "Render.View.Row";
		for (const SeenAttachment& attachment : seen.attachments) {
			if (!attachment.depth && attachment.resolve.IsValid()) {
				++attachedResolves;
				if (isRow) {
					rowResolved = true;
				}
			}
			if (isRow && attachment.depth) {
				rowAttachedDepth = true;
			}
		}
		if (isRow) {
			sawRowPass = true;
		}
	}
	EXPECT_EQ(attachedResolves, 2u);
	EXPECT_TRUE(sawRowPass);
	EXPECT_TRUE(rowResolved);
	EXPECT_FALSE(rowAttachedDepth);

	Vector<u8> pixels{GetMemoryResource(MemTag::Graphics)};
	Vec2I size{};
	ASSERT_TRUE(RenderSystem::ReadbackViewTarget(_target, pixels, size));
	ASSERT_GT(size.x, 0);
	ASSERT_GT(size.y, 0);
	// top-left corner sees clear color rotated from (R=0.8, G=0.2, B=0.1) to (G=0.2, B=0.1, R=0.8)
	const u8* corner = pixels.data();
	EXPECT_GT(corner[2], corner[0]);
	EXPECT_GT(corner[2], 180);
}
