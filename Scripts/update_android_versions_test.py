import contextlib
import copy
import datetime
import hashlib
import io
import json
import shutil
import tempfile
import unittest
from pathlib import Path

import update_android_versions

GOOGLE = "https://dl.google.com/android/repository/"
LICENSE_TEXT = "Terms\n\nLine one\nline two   with  spaces\n\n\nJanuary 1, 2000\n"

MANIFEST = """<?xml version='1.0' encoding='utf-8'?>
<sdk:sdk-repository xmlns:sdk="http://schemas.android.com/sdk/android/repo/repository2/03"
	xmlns:xsi="http://www.w3.org/2001/XMLSchema-instance">
	<license id="android-sdk-license" type="text">{license}</license>
	<license id="android-sdk-preview-license" type="text">Preview terms</license>
	<channel id="channel-0">stable</channel>
	<channel id="channel-1">beta</channel>
	<remotePackage path="ndk;30.0.100">
		<revision><major>30</major><minor>0</minor><micro>100</micro></revision>
		<uses-license ref="android-sdk-license"/>
		<channelRef ref="channel-0"/>
		<archives>
			<archive><complete><size>300</size><checksum type="sha1">a1</checksum><url>android-ndk-r30-linux.zip</url></complete><host-os>linux</host-os></archive>
			<archive><complete><size>301</size><checksum type="sha1">a2</checksum><url>android-ndk-r30-darwin.zip</url></complete><host-os>macosx</host-os></archive>
			<archive><complete><size>302</size><checksum type="sha1">a3</checksum><url>android-ndk-r30-windows.zip</url></complete><host-os>windows</host-os></archive>
		</archives>
	</remotePackage>
	<remotePackage path="ndk;29.0.900">
		<revision><major>29</major><minor>0</minor><micro>900</micro></revision>
		<uses-license ref="android-sdk-license"/>
		<channelRef ref="channel-0"/>
		<archives>
			<archive><complete><size>290</size><checksum type="sha1">b1</checksum><url>android-ndk-r29-linux.zip</url></complete><host-os>linux</host-os></archive>
			<archive><complete><size>291</size><checksum type="sha1">b2</checksum><url>android-ndk-r29-darwin.zip</url></complete><host-os>macosx</host-os></archive>
			<archive><complete><size>292</size><checksum type="sha1">b3</checksum><url>android-ndk-r29-windows.zip</url></complete><host-os>windows</host-os></archive>
		</archives>
	</remotePackage>
	<remotePackage path="ndk;31.0.5">
		<revision><major>31</major><minor>0</minor><micro>5</micro><preview>1</preview></revision>
		<uses-license ref="android-sdk-preview-license"/>
		<channelRef ref="channel-1"/>
		<archives>
			<archive><complete><size>310</size><checksum type="sha1">c1</checksum><url>android-ndk-r31-beta1-linux.zip</url></complete><host-os>linux</host-os></archive>
			<archive><complete><size>312</size><checksum type="sha1">c3</checksum><url>android-ndk-r31-beta1-windows.zip</url></complete><host-os>windows</host-os></archive>
		</archives>
	</remotePackage>
	<remotePackage path="build-tools;37.0.0">
		<revision><major>37</major><minor>0</minor><micro>0</micro></revision>
		<uses-license ref="android-sdk-license"/>
		<channelRef ref="channel-0"/>
		<archives>
			<archive><complete><size>60</size><checksum type="sha1">d1</checksum><url>build-tools_r37_linux.zip</url></complete><host-os>linux</host-os></archive>
			<archive><complete><size>62</size><checksum type="sha1">d2</checksum><url>build-tools_r37_macosx.zip</url></complete><host-os>macosx</host-os></archive>
			<archive><complete><size>61</size><checksum type="sha1">d3</checksum><url>build-tools_r37_windows.zip</url></complete><host-os>windows</host-os></archive>
		</archives>
	</remotePackage>
	<remotePackage path="build-tools;38.0.0-rc1">
		<revision><major>38</major><minor>0</minor><micro>0</micro><preview>1</preview></revision>
		<uses-license ref="android-sdk-preview-license"/>
		<channelRef ref="channel-0"/>
		<archives>
			<archive><complete><size>62</size><checksum type="sha1">e1</checksum><url>build-tools_r38-rc1_linux.zip</url></complete><host-os>linux</host-os></archive>
			<archive><complete><size>63</size><checksum type="sha1">e3</checksum><url>build-tools_r38-rc1_windows.zip</url></complete><host-os>windows</host-os></archive>
		</archives>
	</remotePackage>
	<remotePackage path="platform-tools">
		<revision><major>37</major><minor>0</minor><micro>3</micro></revision>
		<uses-license ref="android-sdk-license"/>
		<channelRef ref="channel-0"/>
		<archives>
			<archive><complete><size>9</size><checksum type="sha1">f1</checksum><url>platform-tools_r37.0.3-linux.zip</url></complete><host-os>linux</host-os></archive>
			<archive><complete><size>10</size><checksum type="sha1">f2</checksum><url>platform-tools_r37.0.3-darwin.zip</url></complete><host-os>macosx</host-os></archive>
			<archive><complete><size>8</size><checksum type="sha1">f3</checksum><url>platform-tools_r37.0.3-win.zip</url></complete><host-os>windows</host-os></archive>
		</archives>
	</remotePackage>
	<remotePackage path="platforms;android-36">
		<revision><major>2</major></revision>
		<uses-license ref="android-sdk-license"/>
		<channelRef ref="channel-0"/>
		<archives>
			<archive><complete><size>65</size><checksum type="sha1">09</checksum><url>platform-36_r02.zip</url></complete></archive>
		</archives>
	</remotePackage>
	<remotePackage path="emulator">
		<revision><major>37</major><minor>3</minor><micro>10</micro></revision>
		<uses-license ref="android-sdk-license"/>
		<channelRef ref="channel-0"/>
		<archives>
			<archive><complete><size>350</size><checksum type="sha1">71</checksum><url>emulator-linux_x64-1.zip</url></complete><host-os>linux</host-os><host-arch>x64</host-arch></archive>
			<archive><complete><size>487</size><checksum type="sha1">72x</checksum><url>emulator-darwin_x64-1.zip</url></complete><host-os>macosx</host-os><host-arch>x64</host-arch></archive>
			<archive><complete><size>420</size><checksum type="sha1">72</checksum><url>emulator-darwin_aarch64-1.zip</url></complete><host-os>macosx</host-os><host-arch>aarch64</host-arch></archive>
			<archive><complete><size>456</size><checksum type="sha1">73</checksum><url>emulator-windows_x64-1.zip</url></complete><host-os>windows</host-os><host-arch>x64</host-arch></archive>
		</archives>
	</remotePackage>
	<remotePackage path="emulator">
		<revision><major>37</major><minor>4</minor><micro>2</micro></revision>
		<uses-license ref="android-sdk-preview-license"/>
		<channelRef ref="channel-1"/>
		<archives>
			<archive><complete><size>353</size><checksum type="sha1">81</checksum><url>emulator-linux_x64-2.zip</url></complete><host-os>linux</host-os></archive>
			<archive><complete><size>451</size><checksum type="sha1">83</checksum><url>emulator-windows_x64-2.zip</url></complete><host-os>windows</host-os></archive>
		</archives>
	</remotePackage>
</sdk:sdk-repository>
""".format(license=LICENSE_TEXT)

IMAGES = """<?xml version='1.0' encoding='utf-8'?>
<sys-img:sdk-sys-img xmlns:sys-img="http://schemas.android.com/sdk/android/repo/sys-img2/03">
	<license id="android-sdk-license" type="text">{license}</license>
	<channel id="channel-0">stable</channel>
	{packages}
</sys-img:sdk-sys-img>
"""

IMAGE = """<remotePackage path="system-images;android-{api};{tag};{abi}">
		<revision><major>{revision}</major></revision>
		<uses-license ref="android-sdk-license"/>
		<channelRef ref="channel-0"/>
		<archives>
			<archive><complete><size>{size}</size><checksum type="sha1">{sha1}</checksum><url>{name}</url></complete></archive>
		</archives>
	</remotePackage>"""


def images_manifests(omit=()):
	kinds = {
		"aosp_atd": [
			(33, "aosp_atd", "x86_64", 2, 582, "a33", "x86_64-33_r02.zip"),
			(33, "aosp_atd", "arm64-v8a", 2, 559, "a33arm", "arm64-v8a-33_r02.zip"),
			(34, "aosp_atd", "x86_64", 2, 614, "a34", "x86_64-34_r02.zip"),
		],
		"google_apis": [
			(36, "google_apis", "x86_64", 7, 900, "g36", "x86_64-36_r07.zip"),
			(36, "google_apis_ps16k", "x86_64", 7, 1849, "p36", "x86_64-ps16k-36_r07.zip"),
			(36, "google_apis_ps16k", "arm64-v8a", 7, 1875, "p36arm", "arm64-v8a-ps16k-36_r07.zip"),
		],
	}
	manifests = {}
	for kind, rows in kinds.items():
		packages = "\n\t".join(IMAGE.format(api=api, tag=tag, abi=abi, revision=revision, size=size, sha1=sha1, name=name)
							   for api, tag, abi, revision, size, sha1, name in rows if (api, tag) not in omit and (api, tag, abi) not in omit)
		manifests[kind] = update_android_versions.parse_repository(IMAGES.format(license=LICENSE_TEXT, packages=packages))
	return manifests


def jdk_assets(host, optional="LTS", checksum=None):
	suffix = update_android_versions.JDK_ARCHIVE_SUFFIX[host]
	link = f"https://example.invalid/jdk-21.0.9%2B10/OpenJDK21U-jdk_x64_{host}_hotspot_21.0.9_10{suffix}"
	return [{
		"release_name": "jdk-21.0.9+10",
		"version": {"optional": optional},
		"binary": {"package": {"name": link.rsplit("/", 1)[-1], "link": link, "size": 200,
							   "checksum": checksum or hashlib.sha256(link.encode()).hexdigest()}},
	}]


BUNDLETOOL = {"tag_name": "1.18.3", "assets": [
	{"name": "bundletool-all-1.18.3.jar", "size": 32, "browser_download_url": "https://example.invalid/bundletool-all-1.18.3.jar"},
]}
VALIDATION_LAYER = {"tag_name": "vulkan-sdk-1.4.363.1", "assets": [
	{"name": "android-binaries-1.4.363.1.tar.gz", "size": 33, "browser_download_url": "https://example.invalid/android-binaries-1.4.363.1.tar.gz"},
	{"name": "android-binaries-1.4.363.1.zip", "size": 34, "browser_download_url": "https://example.invalid/android-binaries-1.4.363.1.zip"},
]}


GRADLE = {"version": "9.9.1", "downloadUrl": "https://example.invalid/gradle-9.9.1-bin.zip",
		  "checksum": hashlib.sha256(b"https://example.invalid/gradle-9.9.1-bin.zip").hexdigest()}
GRADLE_VERSIONS = [
	{"version": "9.10.0-rc-1", "buildTime": "20261126000000+0000", "rcFor": "9.10.0"},
	{"version": "9.9.3", "buildTime": "20261127140414+0000"},
	{"version": "8.14.8", "buildTime": "20261119000000+0000"},
	{"version": "8.14.7", "buildTime": "20261111000000+0000"},
	{"version": "9.9.1", "buildTime": "20261110000000+0000"},
	{"version": "9.9.0", "buildTime": "20261106000000+0000"},
	{"version": "9.8.9", "buildTime": "20261001000000+0000", "broken": True},
]
PLUGIN_METADATA = """<?xml version="1.0" encoding="UTF-8"?>
<metadata><groupId>com.android.tools.build</groupId><artifactId>gradle</artifactId><versioning><versions>
<version>9.4.1</version><version>9.5.0</version><version>9.5.1</version><version>9.5.2</version><version>9.5.3</version>
<version>9.6.0-alpha01</version><version>9.10.0</version>
</versions></versioning></metadata>"""
PLUGIN_DAYS = {"9.4.1": datetime.date(2026, 9, 18), "9.5.0": datetime.date(2026, 10, 28), "9.5.1": datetime.date(2026, 11, 5),
			   "9.5.2": datetime.date(2026, 11, 20), "9.5.3": datetime.date(2026, 11, 25), "9.10.0": datetime.date(2026, 11, 26)}
TODAY = datetime.date(2026, 11, 27)


class Hasher:

	def __init__(self):
		self.calls = []

	def __call__(self, url, size, sha1):
		self.calls.append((url, size, sha1))
		return hashlib.sha256(url.encode()).hexdigest(), size if size is not None else 179


def build(repository=None, jdk=None, options=None, hasher=None, images=None):
	repository = repository or update_android_versions.parse_repository(MANIFEST)
	jdk = jdk or {host: jdk_assets(host) for host in update_android_versions.HOSTS}
	images = images if images is not None else images_manifests()
	return update_android_versions.build_versions(repository, images, jdk, BUNDLETOOL, VALIDATION_LAYER, GRADLE, "9.5.1", "23.1.1", hasher or Hasher(), options)


class RepositoryTest(unittest.TestCase):

	def test_each_host_gets_its_archive(self):
		versions = build()
		self.assertEqual(versions["ndk"]["version"], "30.0.100")
		self.assertEqual(versions["ndk"]["hosts"]["windows"]["url"], GOOGLE + "android-ndk-r30-windows.zip")
		self.assertEqual(versions["ndk"]["hosts"]["linux"]["url"], GOOGLE + "android-ndk-r30-linux.zip")
		self.assertEqual(versions["ndk"]["hosts"]["macos"]["url"], GOOGLE + "android-ndk-r30-darwin.zip")
		self.assertEqual(versions["buildTools"]["hosts"]["windows"]["url"], GOOGLE + "build-tools_r37_windows.zip")
		self.assertEqual(versions["buildTools"]["hosts"]["macos"]["url"], GOOGLE + "build-tools_r37_macosx.zip")
		self.assertEqual(versions["platformTools"]["hosts"]["linux"]["url"], GOOGLE + "platform-tools_r37.0.3-linux.zip")
		self.assertEqual(versions["platformTools"]["hosts"]["macos"]["url"], GOOGLE + "platform-tools_r37.0.3-darwin.zip")
		self.assertEqual(sorted(versions["ndk"]["hosts"]), ["linux", "macos", "windows"])

	def test_both_hashes_are_written(self):
		entry = build()["ndk"]["hosts"]["windows"]
		url = GOOGLE + "android-ndk-r30-windows.zip"
		self.assertEqual(entry, {"url": url, "size": 302, "sha1": "a3", "sha256": hashlib.sha256(url.encode()).hexdigest()})

	def test_googles_sha1_reaches_the_download_check(self):
		hasher = Hasher()
		build(hasher=hasher)
		self.assertIn((GOOGLE + "android-ndk-r30-linux.zip", 300, "a1"), hasher.calls)
		self.assertIn((GOOGLE + "platform-36_r02.zip", 65, "09"), hasher.calls)

	def test_platform_has_one_archive_for_each_host(self):
		platform = build()["platform"]
		self.assertEqual((platform["api"], platform["revision"], platform["url"]), (36, 2, GOOGLE + "platform-36_r02.zip"))

	def test_newest_stable_ndk_is_taken(self):
		self.assertEqual(build()["ndk"]["version"], "30.0.100")
		self.assertEqual(build(options={"ndk": "29.0.900"})["ndk"]["version"], "29.0.900")

	def test_preview_ndk_is_refused(self):
		with self.assertRaisesRegex(RuntimeError, "NDK 'ndk;31.0.5' is in the beta channel"):
			build(options={"ndk": "31.0.5"})

	def test_release_candidate_of_build_tools_is_not_the_newest(self):
		self.assertEqual(build()["buildTools"]["version"], "37.0.0")

	def test_unknown_ndk_is_named(self):
		with self.assertRaisesRegex(RuntimeError, "NDK 'ndk;12.0.1' was not found"):
			build(options={"ndk": "12.0.1"})

	def test_missing_host_fails_with_its_name(self):
		repository = update_android_versions.parse_repository(MANIFEST)
		for package in repository["packages"]:
			if package["path"] == "build-tools;37.0.0":
				package["archives"] = [archive for archive in package["archives"] if archive["host"] != "linux"]
		with self.assertRaisesRegex(RuntimeError, "'build-tools;37.0.0' has no archive for linux"):
			build(repository)

	def test_package_under_another_license_is_refused(self):
		repository = update_android_versions.parse_repository(MANIFEST)
		for package in repository["packages"]:
			if package["path"] == "platform-tools":
				package["license"] = "android-sdk-preview-license"
		with self.assertRaisesRegex(RuntimeError, "platform-tools.*android-sdk-preview-license"):
			build(repository)

	def test_missing_license_text_fails(self):
		repository = update_android_versions.parse_repository(MANIFEST)
		del repository["licenses"]["android-sdk-license"]
		with self.assertRaisesRegex(RuntimeError, "license 'android-sdk-license' was not found"):
			build(repository)


class EmulatorTest(unittest.TestCase):

	def test_stable_emulator_is_taken_for_each_host(self):
		emulator = build()["test"]["emulator"]
		self.assertEqual(emulator["version"], "37.3.10")
		self.assertEqual(emulator["hosts"]["windows"]["url"], GOOGLE + "emulator-windows_x64-1.zip")
		self.assertEqual(emulator["hosts"]["macos"]["url"], GOOGLE + "emulator-darwin_aarch64-1.zip")
		self.assertEqual(emulator["hosts"]["linux"]["sha1"], "71")

	def test_images_are_at_the_minimum_and_the_target(self):
		images = build()["test"]["systemImages"]
		self.assertEqual([(image["api"], image["tag"], image["abi"], image["pageSize"], image["revision"]) for image in images],
						 [(33, "aosp_atd", "x86_64", 4096, 2), (36, "google_apis_ps16k", "x86_64", 16384, 7),
						  (33, "aosp_atd", "arm64-v8a", 4096, 2), (36, "google_apis_ps16k", "arm64-v8a", 16384, 7)])
		self.assertEqual(images[0]["path"], "system-images;android-33;aosp_atd;x86_64")
		self.assertEqual(images[2]["path"], "system-images;android-33;aosp_atd;arm64-v8a")

	def test_image_addresses_are_under_their_manifests_folder(self):
		hasher = Hasher()
		images = build(hasher=hasher)["test"]["systemImages"]
		self.assertEqual(images[0]["url"], GOOGLE + "sys-img/aosp_atd/x86_64-33_r02.zip")
		self.assertEqual(images[1]["url"], GOOGLE + "sys-img/google_apis/x86_64-ps16k-36_r07.zip")
		self.assertEqual(images[2]["url"], GOOGLE + "sys-img/aosp_atd/arm64-v8a-33_r02.zip")
		self.assertEqual(images[3]["url"], GOOGLE + "sys-img/google_apis/arm64-v8a-ps16k-36_r07.zip")
		self.assertIn((GOOGLE + "sys-img/google_apis/x86_64-ps16k-36_r07.zip", 1849, "p36"), hasher.calls)
		self.assertIn((GOOGLE + "sys-img/google_apis/arm64-v8a-ps16k-36_r07.zip", 1875, "p36arm"), hasher.calls)

	def test_missing_image_is_named(self):
		with self.assertRaisesRegex(RuntimeError, "system image 'system-images;android-36;google_apis_ps16k;x86_64' was not found"):
			build(images=images_manifests(omit={(36, "google_apis_ps16k")}))

	def test_unread_image_manifest_is_named(self):
		with self.assertRaisesRegex(RuntimeError, "google_apis system image manifest wasn't read"):
			build(images={"aosp_atd": images_manifests()["aosp_atd"]})


class LicenseTest(unittest.TestCase):

	def test_accepted_hash_follows_the_tools_whitespace_rules(self):
		normalized = "Terms\n\nLine one line two with spaces\n\n\nJanuary 1, 2000"
		self.assertEqual(update_android_versions.accepted_license_hash(LICENSE_TEXT), hashlib.sha1(normalized.encode()).hexdigest())

	def test_versions_record_the_license(self):
		license = build()["license"]
		self.assertEqual(license["id"], "android-sdk-license")
		self.assertEqual(license["acceptedHash"], update_android_versions.accepted_license_hash(LICENSE_TEXT))
		self.assertEqual(license["textSHA256"], hashlib.sha256(LICENSE_TEXT.encode()).hexdigest())


class ReleasesTest(unittest.TestCase):

	def test_jdk_archive_form_follows_the_host(self):
		jdk = build()["jdk"]
		self.assertEqual((jdk["version"], jdk["line"]), ("21.0.9+10", 21))
		self.assertTrue(jdk["hosts"]["windows"]["url"].endswith(".zip"))
		self.assertTrue(jdk["hosts"]["linux"]["url"].endswith(".tar.gz"))
		self.assertTrue(jdk["hosts"]["macos"]["url"].endswith(".tar.gz"))

	def test_jdk_outside_lts_is_refused(self):
		jdk = {host: jdk_assets(host, optional=None) for host in update_android_versions.HOSTS}
		with self.assertRaisesRegex(RuntimeError, "isn't an LTS release"):
			build(jdk=jdk)

	def test_jdk_hash_must_equal_the_published_one(self):
		jdk = {host: jdk_assets(host, checksum="0" * 64) for host in update_android_versions.HOSTS}
		with self.assertRaisesRegex(RuntimeError, "SHA-256 mismatch"):
			build(jdk=jdk)

	def test_jdk_without_the_hosts_archive_form_fails(self):
		jdk = {"linux": jdk_assets("linux"), "macos": jdk_assets("macos"), "windows": jdk_assets("linux")}
		with self.assertRaisesRegex(RuntimeError, "JDK 21 has no .zip archive for windows"):
			build(jdk=jdk)

	def test_bundletool_and_validation_layer_come_from_their_releases(self):
		versions = build()
		self.assertEqual((versions["bundletool"]["version"], versions["bundletool"]["size"]), ("1.18.3", 32))
		self.assertEqual(versions["validationLayer"]["version"], "1.4.363.1")
		self.assertTrue(versions["validationLayer"]["url"].endswith("android-binaries-1.4.363.1.zip"))

	def test_release_without_the_asset_is_named(self):
		release = copy.deepcopy(BUNDLETOOL)
		release["assets"] = []
		with self.assertRaisesRegex(RuntimeError, "bundletool 1.18.3 has no asset"):
			update_android_versions.select_asset(release, r"bundletool-all-[\d.]+\.jar", "bundletool")

	def test_llvm_source_follows_the_compiler(self):
		llvm = build()["llvm"]
		self.assertEqual(llvm["version"], "23.1.1")
		self.assertEqual(llvm["url"], "https://github.com/llvm/llvm-project/releases/download/llvmorg-23.1.1/llvm-project-23.1.1.src.tar.xz")
		self.assertEqual(llvm["size"], 179)

	def test_gradle_and_its_plugin_are_listed(self):
		versions = build()
		self.assertEqual((versions["gradle"]["version"], versions["gradle"]["url"]), ("9.9.1", "https://example.invalid/gradle-9.9.1-bin.zip"))
		self.assertEqual(versions["gradle"]["sha256"], GRADLE["checksum"])
		self.assertEqual(versions["androidGradlePlugin"], {"version": "9.5.1"})

	def test_gradle_hash_must_equal_the_published_one(self):
		gradle = dict(GRADLE, checksum="0" * 64)
		with self.assertRaisesRegex(RuntimeError, "SHA-256 mismatch for https://example.invalid/gradle-9.9.1-bin.zip"):
			update_android_versions.build_versions(update_android_versions.parse_repository(MANIFEST), images_manifests(),
										 {host: jdk_assets(host) for host in update_android_versions.HOSTS}, BUNDLETOOL, VALIDATION_LAYER, gradle, "9.5.1",
										 "23.1.1", Hasher())

	def test_newest_settled_gradle_is_taken(self):
		self.assertEqual(update_android_versions.select_gradle(GRADLE_VERSIONS, TODAY)["version"], "9.9.1")

	def test_named_gradle_must_be_a_final_release(self):
		self.assertEqual(update_android_versions.select_gradle(GRADLE_VERSIONS, TODAY, "9.9.3")["version"], "9.9.3")
		with self.assertRaisesRegex(RuntimeError, "Gradle 9.10.0-rc-1 isn't a final release"):
			update_android_versions.select_gradle(GRADLE_VERSIONS, TODAY, "9.10.0-rc-1")

	def test_newest_settled_stable_plugin_is_taken(self):
		self.assertEqual(update_android_versions.select_plugin(PLUGIN_METADATA, PLUGIN_DAYS.get, TODAY), "9.5.1")
		self.assertEqual(update_android_versions.select_plugin(PLUGIN_METADATA, PLUGIN_DAYS.get, TODAY, "9.5.3"), "9.5.3")
		with self.assertRaisesRegex(RuntimeError, "Android Gradle plugin 9.6.0-alpha01 isn't a stable release"):
			update_android_versions.select_plugin(PLUGIN_METADATA, PLUGIN_DAYS.get, TODAY, "9.6.0-alpha01")

	def test_levels_and_abis_are_the_scripts(self):
		versions = build()
		self.assertEqual((versions["minAPI"], versions["targetAPI"], versions["abis"]), (33, 36, ["arm64-v8a", "x86_64"]))
		self.assertEqual(versions["limits"]["apkMegabytes"], 100)


class ArchiveHasherTest(unittest.TestCase):

	def setUp(self):
		self.root = Path(tempfile.mkdtemp())
		self.addCleanup(shutil.rmtree, self.root, True)
		self.source = self.root / "source"
		self.source.mkdir()
		self.kept = self.root / "kept"
		self.kept.mkdir()
		self.archive = self.source / "tool.zip"
		self.archive.write_bytes(b"archive bytes")
		hasher = update_android_versions.make_archive_hasher(self.kept)

		def quiet(url, size, sha1):
			with contextlib.redirect_stdout(io.StringIO()):
				return hasher(url, size, sha1)

		self.hash_archive = quiet

	def test_download_is_hashed_and_kept(self):
		digest, size = self.hash_archive(self.archive.as_uri(), 13, hashlib.sha1(b"archive bytes").hexdigest())
		self.assertEqual((digest, size), (hashlib.sha256(b"archive bytes").hexdigest(), 13))
		self.assertEqual((self.kept / "tool.zip").read_bytes(), b"archive bytes")

	def test_kept_archive_is_not_downloaded_again(self):
		self.hash_archive(self.archive.as_uri(), 13, None)
		self.archive.unlink()
		self.assertEqual(self.hash_archive(self.archive.as_uri(), 13, None)[1], 13)

	def test_image_archive_is_kept_under_its_kind(self):
		image = self.source / "sys-img" / "aosp_atd" / "x86_64-33_r02.zip"
		image.parent.mkdir(parents=True)
		image.write_bytes(b"image bytes")
		self.hash_archive(image.as_uri(), 11, None)
		self.assertEqual((self.kept / "aosp_atd-x86_64-33_r02.zip").read_bytes(), b"image bytes")

	def test_wrong_sha1_fails(self):
		with self.assertRaisesRegex(RuntimeError, "SHA-1 mismatch"):
			self.hash_archive(self.archive.as_uri(), 13, "0" * 40)

	def test_wrong_size_fails(self):
		with self.assertRaisesRegex(RuntimeError, "is 13 bytes \\(14 expected\\)"):
			self.hash_archive(self.archive.as_uri(), 14, None)


class WriteTest(unittest.TestCase):

	def test_versions_are_written_with_tabs_and_line_feeds(self):
		root = Path(tempfile.mkdtemp())
		self.addCleanup(shutil.rmtree, root, True)
		path = root / "Toolchains" / "AndroidVersions.json"
		update_android_versions.write_versions(path, build())
		data = path.read_bytes()
		self.assertNotIn(b"\r", data)
		self.assertIn(b'\n\t"minAPI": 33,\n', data)
		self.assertTrue(data.endswith(b"}\n"))
		self.assertEqual(json.loads(data)["ndk"]["version"], "30.0.100")

	def test_compiler_version_is_read_from_clang(self):
		clang = update_android_versions.toolchain.PREBUILT_DIR / "llvm-mingw" / "bin" / ("clang" + update_android_versions.toolchain.EXE)
		if not clang.exists():
			self.skipTest("no fetched compiler in this checkout")
		self.assertRegex(update_android_versions.compiler_version(clang), r"^\d+\.\d+\.\d+$")


if __name__ == "__main__":
	unittest.main()
