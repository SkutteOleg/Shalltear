#include "TestsPCH.h"

#include "Shalltear/Editor/PackageOps.h"

#include "Android/AndroidManifest.h"

#include <filesystem>
#include <fstream>
#include <iterator>
#include <set>
#include <string>

using namespace Shalltear;

namespace {

	namespace fs = std::filesystem;

	str FixedParts() {
		std::error_code ec;
		fs::path probe = fs::current_path(ec);
		for (int depth = 0; depth < 6 && !probe.empty(); ++depth) {
			const fs::path candidate = probe / "EngineAssets" / "Android" / "AndroidManifest.xml";
			if (fs::exists(candidate, ec)) {
				std::ifstream stream(candidate, std::ios::binary);
				return str((std::istreambuf_iterator<char>(stream)), std::istreambuf_iterator<char>());
			}
			const fs::path parent = probe.parent_path();
			if (parent == probe) {
				break;
			}
			probe = parent;
		}
		return {};
	}

	AndroidManifest::Input BaseInput() {
		AndroidManifest::Input input;
		input.packageName = "com.acme.pocket";
		input.orientation = "AutoRotation";
		input.allowedOrientations = {str("LandscapeLeft"), str("LandscapeRight")};
		input.permissions = {str("android.permission.VIBRATE")};
		return input;
	}

	AndroidManifest::Element RenderTree(const AndroidManifest::Input& input) {
		str text;
		str error;
		AndroidManifest::Element root;
		EXPECT_TRUE(AndroidManifest::Render(FixedParts(), input, text, error)) << error;
		EXPECT_TRUE(AndroidManifest::Parse(text, root, error)) << error << "\n"
															   << text;
		return root;
	}

	str Attribute(const AndroidManifest::Element* element, std::string_view name) {
		const str* value = element ? element->Find(name) : nullptr;
		return value ? *value : str("<none>");
	}

	u32 CountChildren(const AndroidManifest::Element& parent, std::string_view tag, std::string_view name) {
		u32 count = 0;
		for (const AndroidManifest::Element& child : parent.children) {
			const str* childName = child.Find("android:name");
			count += child.tag == tag && childName && *childName == name ? 1u : 0u;
		}
		return count;
	}

} // anonymous namespace

TEST(AndroidManifestTest, RendersTheFixedParts) {
	ASSERT_FALSE(FixedParts().empty());
	AndroidManifest::Element root = RenderTree(BaseInput());
	EXPECT_EQ(root.tag, "manifest");
	EXPECT_EQ(Attribute(&root, "package"), "com.acme.pocket");
	EXPECT_EQ(Attribute(&root, "xmlns:android"), "http://schemas.android.com/apk/res/android");

	AndroidManifest::Element* vulkan = root.FindChild("uses-feature", "android.hardware.vulkan.version");
	EXPECT_EQ(Attribute(vulkan, "android:version"), "0x403000");
	EXPECT_EQ(Attribute(vulkan, "android:required"), "true");

	AndroidManifest::Element* application = root.FindChild("application");
	ASSERT_NE(application, nullptr);
	EXPECT_EQ(Attribute(application, "android:label"), "@string/app_name");
	EXPECT_EQ(Attribute(application, "android:hasCode"), "true");
	EXPECT_EQ(Attribute(application, "android:extractNativeLibs"), "false");
	EXPECT_EQ(Attribute(application, "android:appCategory"), "game");
	EXPECT_EQ(Attribute(application, "android:resizeableActivity"), "true");
	EXPECT_EQ(Attribute(application, "android:icon"), "<none>");

	AndroidManifest::Element* activity = application->FindChild("activity", AndroidManifest::PlayerActivity);
	ASSERT_NE(activity, nullptr);
	EXPECT_EQ(Attribute(activity, "android:exported"), "true");
	EXPECT_EQ(Attribute(activity, "android:launchMode"), "singleTask");
	EXPECT_NE(Attribute(activity, "android:theme").find("NoActionBar.Fullscreen"), str::npos);
	EXPECT_EQ(Attribute(activity, "android:screenOrientation"), "userLandscape");
	AndroidManifest::Element* filter = activity->FindChild("intent-filter");
	ASSERT_NE(filter, nullptr);
	EXPECT_NE(filter->FindChild("action", "android.intent.action.MAIN"), nullptr);
	EXPECT_NE(filter->FindChild("category", "android.intent.category.LAUNCHER"), nullptr);

	AndroidManifest::Input iconic = BaseInput();
	iconic.icon = true;
	iconic.resizable = false;
	iconic.orientation = "Portrait";
	AndroidManifest::Element withIcon = RenderTree(iconic);
	application = withIcon.FindChild("application");
	EXPECT_EQ(Attribute(application, "android:icon"), "@mipmap/ic_launcher");
	EXPECT_EQ(Attribute(application, "android:resizeableActivity"), "false");
	EXPECT_EQ(Attribute(application->FindChild("activity", AndroidManifest::PlayerActivity), "android:screenOrientation"), "portrait");
}

TEST(AndroidManifestTest, CollectsPackagePermissions) {
	Vector<PackageOps::PackageManifest> catalogue;
	PackageOps::PackageManifest network;
	network.name = "dev.shalltear.network";
	network.kind = PackageOps::PackageKind::Engine;
	network.androidPermissions = {str("android.permission.INTERNET")};
	catalogue.push_back(network);
	PackageOps::PackageManifest sensors;
	sensors.name = "com.acme.sensors";
	sensors.kind = PackageOps::PackageKind::Package;
	sensors.androidPermissions = {str("android.permission.INTERNET"), str("android.permission.HIGH_SAMPLING_RATE_SENSORS")};
	sensors.androidFeatures = {str("android.hardware.sensor.gyroscope")};
	catalogue.push_back(sensors);
	PackageOps::PackageManifest camera;
	camera.name = "com.acme.camera";
	camera.kind = PackageOps::PackageKind::Package;
	camera.androidPermissions = {str("android.permission.CAMERA")};
	catalogue.push_back(camera);

	Vector<PackageOps::ResolvedPackage> resolution;
	for (const char* name : {"dev.shalltear.network", "com.acme.sensors"}) {
		PackageOps::ResolvedPackage resolved;
		resolved.name = name;
		resolved.requested = true;
		resolution.push_back(resolved);
	}

	AndroidManifest::Input input = BaseInput();
	input.permissions.clear();
	AndroidManifest::CollectPackageDeclarations(catalogue, resolution, input.permissions, input.features);
	ASSERT_EQ(input.permissions.size(), 3u);
	EXPECT_EQ(input.permissions[0], "android.permission.VIBRATE");
	EXPECT_EQ(input.permissions[1], "android.permission.INTERNET");
	EXPECT_EQ(input.permissions[2], "android.permission.HIGH_SAMPLING_RATE_SENSORS");
	ASSERT_EQ(input.features.size(), 1u);

	AndroidManifest::Element root = RenderTree(input);
	EXPECT_EQ(CountChildren(root, "uses-permission", "android.permission.INTERNET"), 1u);
	EXPECT_EQ(CountChildren(root, "uses-permission", "android.permission.VIBRATE"), 1u);
	EXPECT_EQ(CountChildren(root, "uses-permission", "android.permission.CAMERA"), 0u);
	EXPECT_EQ(Attribute(root.FindChild("uses-feature", "android.hardware.sensor.gyroscope"), "android:required"), "true");
}

TEST(AndroidManifestTest, DebuggableFollowsTheConfiguration) {
	AndroidManifest::Input input = BaseInput();
	EXPECT_EQ(Attribute(RenderTree(input).FindChild("application"), "android:debuggable"), "<none>");
	input.debuggable = true;
	EXPECT_EQ(Attribute(RenderTree(input).FindChild("application"), "android:debuggable"), "true");
}

TEST(AndroidManifestTest, LogFileFlagsTheActivity) {
	AndroidManifest::Input input = BaseInput();
	AndroidManifest::Element plain = RenderTree(input);
	EXPECT_EQ(CountChildren(*plain.FindChild("application")->FindChild("activity"), "meta-data", "dev.shalltear.logFile"), 0u);
	input.logFile = true;
	AndroidManifest::Element root = RenderTree(input);
	AndroidManifest::Element* activity = root.FindChild("application")->FindChild("activity");
	ASSERT_NE(activity, nullptr);
	EXPECT_EQ(CountChildren(*activity, "meta-data", "dev.shalltear.logFile"), 1u);
}

TEST(AndroidManifestTest, AdditionsAppend) {
	AndroidManifest::Input input = BaseInput();
	input.additionsName = "Android/Additions.xml";
	input.additions = R"(<?xml version="1.0" encoding="utf-8"?>
<!-- store listing -->
<manifest xmlns:android="http://schemas.android.com/apk/res/android" xmlns:tools="http://schemas.android.com/tools" android:installLocation="auto">
	<queries>
		<package android:name="com.other.app" />
	</queries>
	<application android:usesCleartextTraffic="true">
		<service android:name="com.acme.Sync" android:exported="false" />
		<meta-data android:name="store.id" android:value="a&amp;b" />
	</application>
</manifest>
)";
	AndroidManifest::Element root = RenderTree(input);
	EXPECT_EQ(Attribute(&root, "android:installLocation"), "auto");
	EXPECT_EQ(Attribute(&root, "xmlns:tools"), "http://schemas.android.com/tools");
	AndroidManifest::Element* queries = root.FindChild("queries");
	ASSERT_NE(queries, nullptr);
	EXPECT_NE(queries->FindChild("package", "com.other.app"), nullptr);
	AndroidManifest::Element* application = root.FindChild("application");
	EXPECT_EQ(Attribute(application, "android:usesCleartextTraffic"), "true");
	EXPECT_EQ(Attribute(application, "android:hasCode"), "true");
	EXPECT_EQ(Attribute(application->FindChild("service", "com.acme.Sync"), "android:exported"), "false");
	EXPECT_EQ(Attribute(application->FindChild("meta-data", "store.id"), "android:value"), "a&b");
	EXPECT_NE(application->FindChild("activity", AndroidManifest::PlayerActivity), nullptr);

	input.additions = "<manifest>\n\t<application>\n\t\ttext\n\t</application>\n</manifest>\n";
	str out;
	str error;
	EXPECT_FALSE(AndroidManifest::Render(FixedParts(), input, out, error));
	EXPECT_NE(error.find("Android/Additions.xml"), str::npos) << error;
	EXPECT_NE(error.find("line 3"), str::npos) << error;
	input.additions = "<manifest package=\"com.other\" />";
	EXPECT_FALSE(AndroidManifest::Render(FixedParts(), input, out, error));
	EXPECT_NE(error.find("packageName"), str::npos) << error;
	input.additions = "<resources />";
	EXPECT_FALSE(AndroidManifest::Render(FixedParts(), input, out, error));
	EXPECT_NE(error.find("<manifest>"), str::npos) << error;
}

TEST(AndroidManifestTest, AdditionsReplaceByName) {
	AndroidManifest::Input input = BaseInput();
	input.additionsName = "Additions.xml";
	input.additions = R"(<manifest xmlns:android="http://schemas.android.com/apk/res/android">
	<uses-permission android:name="android.permission.VIBRATE" android:maxSdkVersion="99" />
	<application>
		<activity android:name="dev.shalltear.player.PlayerActivity" android:exported="true" android:screenOrientation="portrait" />
	</application>
</manifest>)";
	AndroidManifest::Element root = RenderTree(input);
	EXPECT_EQ(CountChildren(root, "uses-permission", "android.permission.VIBRATE"), 1u);
	EXPECT_EQ(Attribute(root.FindChild("uses-permission", "android.permission.VIBRATE"), "android:maxSdkVersion"), "99");
	AndroidManifest::Element* application = root.FindChild("application");
	EXPECT_EQ(CountChildren(*application, "activity", AndroidManifest::PlayerActivity), 1u);
	AndroidManifest::Element* activity = application->FindChild("activity", AndroidManifest::PlayerActivity);
	EXPECT_EQ(Attribute(activity, "android:screenOrientation"), "portrait");
	EXPECT_EQ(activity->FindChild("intent-filter"), nullptr);
}

TEST(AndroidManifestTest, GradleFormLeavesThePluginsAttributesOut) {
	AndroidManifest::Input input = BaseInput();
	input.debuggable = true;
	input.gradle = true;
	AndroidManifest::Element root = RenderTree(input);
	EXPECT_EQ(Attribute(&root, "package"), "<none>");
	AndroidManifest::Element* application = root.FindChild("application");
	EXPECT_EQ(Attribute(application, "android:debuggable"), "<none>");
	EXPECT_EQ(Attribute(application, "android:extractNativeLibs"), "<none>");
	EXPECT_EQ(Attribute(application, "android:hasCode"), "true");
	EXPECT_NE(application->FindChild("activity", AndroidManifest::PlayerActivity), nullptr);
}

TEST(AndroidManifestTest, AdditionsLauncherReplacesPlayerActivity) {
	AndroidManifest::Input input = BaseInput();
	input.gradle = true;
	input.additionsName = "Android/Additions.xml";
	input.additions = R"(<manifest xmlns:android="http://schemas.android.com/apk/res/android">
	<application>
		<activity android:name="com.acme.pocket.GameActivity" android:exported="true">
			<intent-filter>
				<action android:name="android.intent.action.MAIN" />
				<category android:name="android.intent.category.LAUNCHER" />
			</intent-filter>
		</activity>
		<activity android:name="com.acme.pocket.Settings" android:exported="false" />
	</application>
</manifest>)";
	AndroidManifest::Element root = RenderTree(input);
	AndroidManifest::Element* application = root.FindChild("application");
	EXPECT_EQ(application->FindChild("activity", AndroidManifest::PlayerActivity), nullptr);
	AndroidManifest::Element* game = application->FindChild("activity", "com.acme.pocket.GameActivity");
	ASSERT_NE(game, nullptr);
	EXPECT_EQ(Attribute(game, "android:launchMode"), "singleTask");
	EXPECT_NE(Attribute(game, "android:configChanges"), "<none>");
	EXPECT_EQ(CountChildren(*application, "activity", "com.acme.pocket.GameActivity"), 1u);
	EXPECT_NE(application->FindChild("activity", "com.acme.pocket.Settings"), nullptr);

	input.gradle = false;
	str out;
	str error;
	EXPECT_FALSE(AndroidManifest::Render(FixedParts(), input, out, error));
	EXPECT_NE(error.find("com.acme.pocket.GameActivity"), str::npos) << error;
	EXPECT_NE(error.find("Gradle"), str::npos) << error;
}

TEST(AndroidManifestTest, LauncherActivityIsFound) {
	AndroidManifest::Input input = BaseInput();
	str text;
	str error;
	ASSERT_TRUE(AndroidManifest::Render(FixedParts(), input, text, error)) << error;
	EXPECT_EQ(AndroidManifest::FindLauncherActivity(text), AndroidManifest::PlayerActivity);
	input.gradle = true;
	input.additionsName = "Additions.xml";
	input.additions = R"(<manifest xmlns:android="http://schemas.android.com/apk/res/android"><application>
		<activity android:name="com.acme.pocket.GameActivity"><intent-filter><category android:name="android.intent.category.LAUNCHER" /></intent-filter></activity>
	</application></manifest>)";
	ASSERT_TRUE(AndroidManifest::Render(FixedParts(), input, text, error)) << error;
	EXPECT_EQ(AndroidManifest::FindLauncherActivity(text), "com.acme.pocket.GameActivity");
	EXPECT_EQ(AndroidManifest::FindLauncherActivity("<manifest><application /></manifest>"), "");
	EXPECT_EQ(AndroidManifest::FindLauncherActivity("not xml"), "");
}

TEST(AndroidManifestTest, ConfigChangesListIsComplete) {
	AndroidManifest::Element root = RenderTree(BaseInput());
	const str changes = Attribute(root.FindChild("application")->FindChild("activity", AndroidManifest::PlayerActivity), "android:configChanges");
	std::set<str> listed;
	size_t start = 0;
	while (start <= changes.size()) {
		const size_t end = std::min(changes.find('|', start), changes.size());
		listed.insert(changes.substr(start, end - start));
		start = end + 1;
	}
	const std::set<str> allChanges = {"mcc",
									  "mnc",
									  "locale",
									  "touchscreen",
									  "keyboard",
									  "keyboardHidden",
									  "navigation",
									  "screenLayout",
									  "fontScale",
									  "uiMode",
									  "orientation",
									  "density",
									  "screenSize",
									  "smallestScreenSize",
									  "layoutDirection",
									  "colorMode",
									  "fontWeightAdjustment",
									  "grammaticalGender",
									  "assetsPaths",
									  "resourcesUnused"};
	EXPECT_EQ(listed, allChanges) << changes;
}

TEST(AndroidManifestTest, OrientationsMapToTheActivity) {
	auto value = [](std::string_view orientation, std::initializer_list<const char*> allowed) {
		Vector<str> list;
		for (const char* name : allowed) {
			list.emplace_back(name);
		}
		return AndroidManifest::ScreenOrientationValue(orientation, list);
	};
	EXPECT_EQ(value("Portrait", {}), "portrait");
	EXPECT_EQ(value("PortraitUpsideDown", {}), "reversePortrait");
	EXPECT_EQ(value("LandscapeLeft", {}), "landscape");
	EXPECT_EQ(value("LandscapeRight", {}), "reverseLandscape");
	EXPECT_EQ(value("AutoRotation", {"LandscapeLeft", "LandscapeRight"}), "userLandscape");
	EXPECT_EQ(value("AutoRotation", {"Portrait", "PortraitUpsideDown"}), "userPortrait");
	EXPECT_EQ(value("AutoRotation", {"Portrait", "LandscapeLeft", "LandscapeRight"}), "user");
	EXPECT_EQ(value("AutoRotation", {"Portrait", "PortraitUpsideDown", "LandscapeLeft", "LandscapeRight"}), "fullUser");
	EXPECT_EQ(value("AutoRotation", {}), "fullUser");
	EXPECT_EQ(value("AutoRotation", {"LandscapeRight"}), "reverseLandscape");
}

TEST(AndroidManifestTest, LabelIsEscapedForResources) {
	EXPECT_EQ(AndroidManifest::EscapeResourceText("Bob's \"Game\" & <Co>"), "Bob\\'s \\\"Game\\\" &amp; &lt;Co&gt;");
	EXPECT_EQ(AndroidManifest::EscapeResourceText("@home ?maybe"), "\\@home ?maybe");
	EXPECT_EQ(AndroidManifest::EscapeResourceText("a\\b"), "a\\\\b");
	EXPECT_NE(AndroidManifest::RenderStrings("Pocket").find("<string name=\"app_name\">Pocket</string>"), str::npos);
	EXPECT_TRUE(AndroidManifest::IsColor("#FFFFFF"));
	EXPECT_TRUE(AndroidManifest::IsColor("#80a0b0c0"));
	EXPECT_FALSE(AndroidManifest::IsColor("white"));
	EXPECT_FALSE(AndroidManifest::IsColor("#FFFFF"));
}
