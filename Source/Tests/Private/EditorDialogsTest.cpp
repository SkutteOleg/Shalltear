#include "TestsPCH.h"

#include "Shalltear/Core/Reflection.h"
#include "Shalltear/Core/UI/Context.h"
#include "Shalltear/Editor/EditorDialogs.h"
#include "Shalltear/Editor/PropertyRows.h"

#include <atomic>
#include <chrono>
#include <thread>

using namespace Shalltear;

namespace {

	UI::ContextDesc Desc() {
		UI::ContextDesc desc;
		desc.sizePx = {640, 480};
		return desc;
	}

	bool DrainUntilSettled() {
		const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
		while (EditorDialogs::GetPendingPickCount() > 0) {
			if (std::chrono::steady_clock::now() > deadline) {
				return false;
			}
			std::this_thread::sleep_for(std::chrono::milliseconds(1));
			EditorDialogs::Drain();
		}
		return true;
	}

	struct StandInDialog {
		explicit StandInDialog(EditorDialogs::FileDialogFn dialog) {
			EditorDialogs::SetFileDialog(std::move(dialog));
		}
		~StandInDialog() {
			EditorDialogs::SetFileDialog({});
		}
	};

} // anonymous namespace

TEST(EditorDialogsTest, PickedFilesArriveWhereDrainRuns) {
	std::atomic<bool> ranOnCaller{true};
	const std::thread::id caller = std::this_thread::get_id();
	StandInDialog dialog([&ranOnCaller, caller](const EditorDialogs::FileDialogDesc& desc, Vector<str>& out, str&) {
		ranOnCaller = std::this_thread::get_id() == caller;
		out.push_back(desc.physicalFolder + "/a.png");
		out.push_back(desc.physicalFolder + "/b.png");
		return true;
	});

	UI::Context ctx(Desc(), nullptr);
	Vector<str> picked{GetMemoryResource(MemTag::Debug)};
	bool deliveredOnCaller = false;
	EditorDialogs::FileDialogDesc desc;
	desc.title = "Pick Art";
	desc.physicalFolder = "C:/Art";
	desc.multiple = true;
	EditorDialogs::PickFiles(ctx, desc, [&](std::span<const str> paths) {
		picked.assign(paths.begin(), paths.end());
		deliveredOnCaller = std::this_thread::get_id() == caller;
	});
	EXPECT_EQ(EditorDialogs::GetPendingPickCount(), 1u);
	EXPECT_TRUE(picked.empty());

	ASSERT_TRUE(DrainUntilSettled());
	ASSERT_EQ(picked.size(), 2u);
	EXPECT_EQ(picked[0], "C:/Art/a.png");
	EXPECT_EQ(picked[1], "C:/Art/b.png");
	EXPECT_TRUE(deliveredOnCaller);
	EXPECT_FALSE(ranOnCaller.load());
}

TEST(EditorDialogsTest, CancelledOrUnavailableDialogCallsNothing) {
	UI::Context ctx(Desc(), nullptr);
	u32 calls = 0;
	{
		StandInDialog cancelled([](const EditorDialogs::FileDialogDesc&, Vector<str>&, str&) { return true; });
		EditorDialogs::PickFiles(ctx, {}, [&calls](std::span<const str>) { ++calls; });
		ASSERT_TRUE(DrainUntilSettled());
	}
	{
		StandInDialog unavailable([](const EditorDialogs::FileDialogDesc&, Vector<str>& out, str& error) {
			out.push_back("C:/never.png");
			error = "no dialog on this desktop";
			return false;
		});
		EditorDialogs::PickFiles(ctx, {}, [&calls](std::span<const str>) { ++calls; });
		ASSERT_TRUE(DrainUntilSettled());
	}
	EXPECT_EQ(calls, 0u);
}

namespace {

	struct PathRowSample {
		SLT_REFLECT_VALUE(PathRowSample)
		SLT_REFLECT_CONSTRUCTIBLE()
		SLT_REFLECT_FIELD(toolFile, SLT_FILE_PATH)
		SLT_REFLECT_FIELD(sdkFolder, SLT_FOLDER_PATH)
		SLT_END_REFLECT()

		str toolFile;
		str sdkFolder;
	};

	UI::ElementHandle FindButtonByLabel(UI::Context& ctx, UI::ElementHandle node, std::string_view label) {
		if (!ctx.IsAlive(node)) {
			return {};
		}
		if (ctx.GetTextString(node) == label) {
			return node;
		}
		const UI::Element* el = ctx.GetElement(node);
		if (!el) {
			return {};
		}
		for (u32 child = el->firstChild; child != UI::INVALID_UI_INDEX;) {
			const UI::ElementHandle handle = ctx.MakeHandle(child);
			const UI::Element* childEl = ctx.GetElement(handle);
			if (ctx.GetTextString(handle) == label) {
				return node;
			}
			if (UI::ElementHandle nested = FindButtonByLabel(ctx, handle, label); nested.IsValid()) {
				return nested;
			}
			child = childEl ? childEl->nextSibling : UI::INVALID_UI_INDEX;
		}
		return {};
	}

} // anonymous namespace

TEST(EditorDialogsTest, DirectoryAndExtensionFilterOptionsForwardToDialog) {
	EditorDialogs::FileDialogDesc received;
	StandInDialog dialog([&received](const EditorDialogs::FileDialogDesc& desc, Vector<str>& out, str&) {
		received = desc;
		out.push_back("/tmp/chosen");
		return true;
	});

	UI::Context ctx(Desc(), nullptr);
	EditorDialogs::FileDialogDesc desc;
	desc.title = "Choose Profile";
	desc.directories = false;
	desc.extensions.push_back("mobileprovision");
	str picked;
	EditorDialogs::PickFiles(ctx, desc, [&picked](std::span<const str> paths) {
		if (!paths.empty()) {
			picked = paths[0];
		}
	});
	ASSERT_TRUE(DrainUntilSettled());
	EXPECT_FALSE(received.directories);
	ASSERT_EQ(received.extensions.size(), 1u);
	EXPECT_EQ(received.extensions[0], "mobileprovision");
	EXPECT_EQ(picked, "/tmp/chosen");

	desc.directories = true;
	desc.extensions.clear();
	picked.clear();
	EditorDialogs::PickFiles(ctx, desc, [&picked](std::span<const str> paths) {
		if (!paths.empty()) {
			picked = paths[0];
		}
	});
	ASSERT_TRUE(DrainUntilSettled());
	EXPECT_TRUE(received.directories);
	EXPECT_EQ(picked, "/tmp/chosen");
}

TEST(EditorDialogsTest, PropertyRowPathAttributesRenderBrowseAndCommit) {
	Vector<EditorDialogs::FileDialogDesc> requests{GetMemoryResource(MemTag::Debug)};
	StandInDialog dialog([&requests](const EditorDialogs::FileDialogDesc& desc, Vector<str>& out, str&) {
		requests.push_back(desc);
		out.push_back(desc.directories ? "/opt/sdk" : "/usr/bin/cmake");
		return true;
	});

	UI::Context ctx(Desc(), nullptr);
	PathRowSample sample;
	const TypeInfo* type = PathRowSample::GetReflectType();
	ASSERT_NE(type, nullptr);

	auto buildRow = [&](const char* fieldName, str& targetField) {
		UI::ElementHandle row = ctx.CreateElement();
		ctx.AppendChild(ctx.GetRoot(), row);
		PropertyRows::ValueAccess access;
		access.address = [&targetField]() -> void* { return &targetField; };
		access.commit = [&targetField](const PropertyRows::CommittedValue& value) {
			if (value.kind == PropertyRows::CommittedValue::Kind::Text) {
				targetField = str(value.text);
			}
		};
		const PropertyRows::ScalarRow built = PropertyRows::Build(ctx, row, FieldRef{type->name, StringHash(fieldName)}, std::move(access));
		EXPECT_EQ(built.kind, PropertyRows::ScalarRow::Kind::TextField);
		return row;
	};

	const UI::ElementHandle fileRow = buildRow("toolFile", sample.toolFile);
	const UI::ElementHandle folderRow = buildRow("sdkFolder", sample.sdkFolder);

	const UI::ElementHandle fileBrowse = FindButtonByLabel(ctx, fileRow, "Browse...");
	const UI::ElementHandle folderBrowse = FindButtonByLabel(ctx, folderRow, "Browse...");
	ASSERT_TRUE(fileBrowse.IsValid());
	ASSERT_TRUE(folderBrowse.IsValid());
	ASSERT_TRUE(ctx.Events(fileBrowse).onClick != nullptr);
	ASSERT_TRUE(ctx.Events(folderBrowse).onClick != nullptr);

	ctx.Events(fileBrowse).onClick();
	ASSERT_TRUE(DrainUntilSettled());
	ctx.Events(folderBrowse).onClick();
	ASSERT_TRUE(DrainUntilSettled());

	ASSERT_EQ(requests.size(), 2u);
	EXPECT_FALSE(requests[0].directories);
	EXPECT_TRUE(requests[1].directories);
	EXPECT_EQ(sample.toolFile, "/usr/bin/cmake");
	EXPECT_EQ(sample.sdkFolder, "/opt/sdk");
}
