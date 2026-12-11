#!/usr/bin/env python3
"""Writes CMake/Toolchains/AndroidVersions.json from Google's repository manifest + the JDK, bundletool, validation layer, Gradle, Android Gradle plugin and LLVM releases
"""

import argparse
import datetime
import hashlib
import json
import re
import shutil
import subprocess
import sys
import tempfile
import urllib.request
from pathlib import Path
from xml.etree import ElementTree

import fetch_prebuilt
import toolchain

ROOT_DIR = Path(__file__).resolve().parent.parent
VERSIONS_PATH = ROOT_DIR / "CMake" / "Toolchains" / "AndroidVersions.json"

REPOSITORY_URL = "https://dl.google.com/android/repository/"
MANIFEST_NAME = "repository2-3.xml"
IMAGES_FOLDER = "sys-img/{kind}/"
IMAGES_MANIFEST_NAME = "sys-img2-3.xml"
ADOPTIUM_URL = "https://api.adoptium.net/v3/assets/latest/{line}/hotspot?architecture={arch}&image_type=jdk&os={os}&vendor=eclipse"
RELEASE_URL = "https://api.github.com/repos/{repository}/releases/latest"
LLVM_SOURCE_URL = "https://github.com/llvm/llvm-project/releases/download/llvmorg-{version}/llvm-project-{version}.src.tar.xz"
GRADLE_VERSIONS_URL = "https://services.gradle.org/versions/all"
PLUGIN_MAVEN_URL = "https://dl.google.com/dl/android/maven2/com/android/tools/build/gradle/"

BUNDLETOOL_REPOSITORY = "google/bundletool"
VALIDATION_LAYER_REPOSITORY = "KhronosGroup/Vulkan-ValidationLayers"

MIN_API = 33
TARGET_API = 36
ABIS = ("arm64-v8a", "x86_64")
HOSTS = ("linux", "macos", "windows")
GOOGLE_HOST_OS = {"linux": "linux", "macos": "macosx", "windows": "windows"}
GOOGLE_HOST_ARCH = {"linux": "x64", "macos": "aarch64", "windows": "x64"}
ADOPTIUM_HOST = {"linux": ("linux", "x64"), "macos": ("mac", "aarch64"), "windows": ("windows", "x64")}
LICENSE_ID = "android-sdk-license"
STABLE_CHANNEL = "stable"
JDK_LINE = 21
JDK_ARCHIVE_SUFFIX = {"linux": ".tar.gz", "macos": ".tar.gz", "windows": ".zip"}
TEST_IMAGES = (
	("aosp_atd", f"system-images;android-{MIN_API};aosp_atd;x86_64", 4096),
	("google_apis", f"system-images;android-{TARGET_API};google_apis_ps16k;x86_64", 16384),
	("aosp_atd", f"system-images;android-{MIN_API};aosp_atd;arm64-v8a", 4096),
	("google_apis", f"system-images;android-{TARGET_API};google_apis_ps16k;arm64-v8a", 16384),
)
LIMITS ={"read": "2026-11-21", "apkMegabytes": 100, "baseModuleMegabytes": 500, "assetPackMegabytes": 1500}
# a Gradle or plugin release newer than this many days isn't picked
SETTLE_DAYS = 14


def version_tuple(version):
	return tuple(int(part) for part in re.findall(r"\d+", version))


# must match Google's SDK tools (hash read as acceptance)
def accepted_license_hash(text):
	text = re.sub(r"(?<=\s)[ \t]*", "", text)
	text = re.sub(r"(?<!\n)\n(?!\n)", " ", text)
	text = re.sub(r" +", " ", text)
	return hashlib.sha1(text.strip().encode("utf-8")).hexdigest()


def parse_repository(text):
	root = ElementTree.fromstring(text)
	channels = {node.get("id"): (node.text or "").strip() for node in root.iter("channel")}
	licenses = {node.get("id"): node.text or "" for node in root.iter("license")}
	packages = []
	for node in root.iter("remotePackage"):
		revision = node.find("revision")
		parts = [revision.findtext(name) for name in ("major", "minor", "micro")] if revision is not None else []
		channel = node.find("channelRef")
		license = node.find("uses-license")
		archives = []
		for archive in node.iter("archive"):
			complete = archive.find("complete")
			if complete is None:
				continue
			archives.append({
				"host": archive.findtext("host-os"),
				"arch": archive.findtext("host-arch"),
				"name": complete.findtext("url"),
				"size": int(complete.findtext("size")),
				"sha1": complete.findtext("checksum"),
			})
		packages.append({
			"path": node.get("path"),
			"revision": ".".join(part for part in parts if part is not None),
			"preview": revision is not None and revision.find("preview") is not None,
			"channel": channels.get(channel.get("ref")) if channel is not None else None,
			"license": license.get("ref") if license is not None else None,
			"archives": archives,
		})
	return {"licenses": licenses, "packages": packages}


def stable_packages(repository, prefix):
	return [package for package in repository["packages"]
			if package["path"].startswith(prefix) and package["channel"] == STABLE_CHANNEL and not package["preview"]]


def select_package(repository, path, what):
	found = [package for package in repository["packages"] if package["path"] == path]
	if not found:
		raise RuntimeError(f"{what} '{path}' was not found in Google's repository manifest")
	stable = [package for package in found if package["channel"] == STABLE_CHANNEL and not package["preview"]]
	if not stable:
		raise RuntimeError(f"{what} '{path}' is in the {found[0]['channel']} channel. Pick a stable one")
	package = max(stable, key=lambda candidate: version_tuple(candidate["revision"]))
	if package["license"] != LICENSE_ID:
		raise RuntimeError(f"{what} '{path}' is under '{package['license']}' ({LICENSE_ID} expected)")
	return package


def select_newest(repository, prefix, what):
	numbered = [package for package in stable_packages(repository, prefix) if re.fullmatch(r"[\d.]+", package["path"][len(prefix):])]
	if not numbered:
		raise RuntimeError(f"no stable {what} was found in Google's repository manifest")
	return select_package(repository, max(numbered, key=lambda package: version_tuple(package["path"]))["path"], what)


def host_archive(package, host):
	google_host = GOOGLE_HOST_OS[host]
	google_arch = GOOGLE_HOST_ARCH[host]
	for archive in package["archives"]:
		if archive["host"] in (google_host, None) and archive.get("arch") in (google_arch, None):
			return archive
	raise RuntimeError(f"'{package['path']}' has no archive for {host}")


def select_jdk(assets, line, host):
	suffix = JDK_ARCHIVE_SUFFIX[host]
	for asset in assets:
		package = asset["binary"]["package"]
		if not package["name"].endswith(suffix):
			continue
		if asset["version"].get("optional") != "LTS":
			raise RuntimeError(f"JDK {asset['release_name']} isn't an LTS release. Pick an LTS line")
		return asset
	raise RuntimeError(f"JDK {line} has no {suffix} archive for {host}")


def select_asset(release, pattern, what):
	for asset in release["assets"]:
		if re.fullmatch(pattern, asset["name"]):
			return asset
	raise RuntimeError(f"{what} {release['tag_name']} has no asset named like '{pattern}'")


def compiler_version(clang):
	output = subprocess.run([str(clang), "--version"], capture_output=True, text=True, check=True).stdout
	match = re.search(r"clang version (\d+\.\d+\.\d+)", output)
	if not match:
		raise RuntimeError(f"{clang} printed no version")
	return match.group(1)


def google_entry(package, host, hash_archive, base_url=REPOSITORY_URL):
	archive = host_archive(package, host)
	url = base_url + archive["name"]
	digest, size = hash_archive(url, archive["size"], archive["sha1"])
	return {"url": url, "size": size, "sha1": archive["sha1"], "sha256": digest}


def emulator_entry(repository, images, hash_archive):
	emulator = select_package(repository, "emulator", "emulator")
	entry = {"emulator": {
		"version": emulator["revision"],
		"hosts": {host: google_entry(emulator, host, hash_archive) for host in HOSTS},
	}, "systemImages": []}
	for kind, path, page_size in TEST_IMAGES:
		if kind not in images:
			raise RuntimeError(f"Google's {kind} system image manifest wasn't read")
		image = select_package(images[kind], path, "system image")
		_, api, tag, abi = path.split(";")
		base_url = REPOSITORY_URL + IMAGES_FOLDER.format(kind=kind)
		entry["systemImages"].append(dict({
			"path": path,
			"api": int(api.removeprefix("android-")),
			"tag": tag,
			"abi": abi,
			"pageSize": page_size,
			"revision": int(image["revision"]),
		}, **google_entry(image, HOSTS[0], hash_archive, base_url)))
	return entry


def gradle_day(build_time):
	return datetime.datetime.strptime(build_time[:8], "%Y%m%d").date()


def select_gradle(versions, today, wanted=None):
	releases = [entry for entry in versions if not any(entry.get(flag) for flag in ("snapshot", "nightly", "releaseNightly", "rcFor", "milestoneFor", "broken"))]
	if wanted:
		for entry in releases:
			if entry["version"] == wanted:
				return entry
		raise RuntimeError(f"Gradle {wanted} isn't a final release")
	settled = [entry for entry in releases if (today - gradle_day(entry["buildTime"])).days >= SETTLE_DAYS]
	if not settled:
		raise RuntimeError(f"no final Gradle release is {SETTLE_DAYS} days old")
	return max(settled, key=lambda entry: version_tuple(entry["version"]))


def plugin_versions(metadata):
	root = ElementTree.fromstring(metadata)
	stable = {element.text for element in root.iter("version") if element.text and re.fullmatch(r"\d+\.\d+\.\d+", element.text)}
	return sorted(stable, key=version_tuple, reverse=True)


# released(version) -> date the plugin's POM was published
def select_plugin(metadata, released, today, wanted=None):
	versions = plugin_versions(metadata)
	if wanted:
		if wanted not in versions:
			raise RuntimeError(f"Android Gradle plugin {wanted} isn't a stable release")
		return wanted
	for version in versions:
		if (today - released(version)).days >= SETTLE_DAYS:
			return version
	raise RuntimeError(f"no stable Android Gradle plugin is {SETTLE_DAYS} days old")


def plain_entry(url, size, hash_archive, sha256=None):
	digest, size = hash_archive(url, size, None)
	if sha256 and digest != sha256:
		raise RuntimeError(f"SHA-256 mismatch for {url}\n  published {sha256}\n  got       {digest}")
	return {"url": url, "size": size, "sha256": digest}


# hash_archive(url, size, sha1) -> (sha256, size) of verified download
def build_versions(repository, images, jdk_assets, bundletool, validation_layer, gradle, plugin, llvm_version, hash_archive, options=None):
	options = options or {}
	license_text = repository["licenses"].get(LICENSE_ID)
	if not license_text:
		raise RuntimeError(f"license '{LICENSE_ID}' was not found in Google's repository manifest")

	ndk = select_package(repository, "ndk;" + options["ndk"], "NDK") if options.get("ndk") else select_newest(repository, "ndk;", "NDK")
	build_tools = (select_package(repository, "build-tools;" + options["build_tools"], "build-tools")
				   if options.get("build_tools") else select_newest(repository, "build-tools;", "build-tools"))
	platform_tools = select_package(repository, "platform-tools", "platform-tools")
	platform = select_package(repository, f"platforms;android-{TARGET_API}", "platform")
	jdk_line = options.get("jdk") or JDK_LINE

	versions = {
		"minAPI": MIN_API,
		"targetAPI": TARGET_API,
		"abis": list(ABIS),
		"license": {
			"id": LICENSE_ID,
			"acceptedHash": accepted_license_hash(license_text),
			"textSHA256": hashlib.sha256(license_text.encode("utf-8")).hexdigest(),
		},
	}
	for key, package in (("ndk", ndk), ("buildTools", build_tools), ("platformTools", platform_tools)):
		versions[key] = {
			"version": package["revision"],
			"hosts": {host: google_entry(package, host, hash_archive) for host in HOSTS},
		}
	versions["platform"] = dict({"api": TARGET_API, "revision": int(platform["revision"])}, **google_entry(platform, HOSTS[0], hash_archive))

	jdk_hosts = {}
	jdk_version = None
	for host in HOSTS:
		asset = select_jdk(jdk_assets[host], jdk_line, host)
		package = asset["binary"]["package"]
		jdk_version = asset["release_name"].removeprefix("jdk-")
		jdk_hosts[host] = plain_entry(package["link"], package["size"], hash_archive, package["checksum"])
	versions["jdk"] = {"version": jdk_version, "line": jdk_line, "hosts": jdk_hosts}

	jar = select_asset(bundletool, r"bundletool-all-[\d.]+\.jar", "bundletool")
	versions["bundletool"] = dict({"version": bundletool["tag_name"]}, **plain_entry(jar["browser_download_url"], jar["size"], hash_archive))

	layer = select_asset(validation_layer, r"android-binaries-[\d.]+\.zip", "validation layer")
	layer_version = re.search(r"[\d.]+\d", layer["name"]).group(0)
	versions["validationLayer"] = dict({"version": layer_version}, **plain_entry(layer["browser_download_url"], layer["size"], hash_archive))
	versions["gradle"] = dict({"version": gradle["version"]}, **plain_entry(gradle["downloadUrl"], None, hash_archive, gradle["checksum"]))
	versions["androidGradlePlugin"] = {"version": plugin}

	llvm_url = LLVM_SOURCE_URL.format(version=llvm_version)
	versions["llvm"] = dict({"version": llvm_version}, **plain_entry(llvm_url, None, hash_archive))
	versions["test"] = emulator_entry(repository, images, hash_archive)
	versions["limits"] = dict(LIMITS)
	return versions


def file_digest(path, algorithm):
	digest = hashlib.new(algorithm)
	with open(path, "rb") as source:
		for block in iter(lambda: source.read(1 << 20), b""):
			digest.update(block)
	return digest.hexdigest()


def download(url, dest):
	print(f"  downloading {url}")
	request = urllib.request.Request(url, headers={"User-Agent": "Mozilla/5.0 (Shalltear update_android_versions)"})
	with urllib.request.urlopen(request) as response, open(dest, "wb") as out:
		shutil.copyfileobj(response, out)


def make_archive_hasher(folder):
	def hash_archive(url, size, sha1):
		path = Path(folder) / fetch_prebuilt.archive_name(url)
		if not path.is_file() or (size and path.stat().st_size != size):
			download(url, path)
		found = path.stat().st_size
		if size and found != size:
			raise RuntimeError(f"{url} is {found} bytes ({size} expected)")
		if sha1 and file_digest(path, "sha1") != sha1:
			raise RuntimeError(f"SHA-1 mismatch for {url}")
		return file_digest(path, "sha256"), found

	return hash_archive


def published_day(url):
	request = urllib.request.Request(url, method="HEAD", headers={"User-Agent": "Mozilla/5.0 (Shalltear update_android_versions)"})
	with urllib.request.urlopen(request) as response:
		return datetime.datetime.strptime(response.headers["Last-Modified"], "%a, %d %b %Y %H:%M:%S %Z").date()


def fetch_text(url):
	print(f"  downloading {url}")
	request = urllib.request.Request(url, headers={"User-Agent": "Mozilla/5.0 (Shalltear update_android_versions)"})
	with urllib.request.urlopen(request) as response:
		return response.read().decode("utf-8")


def write_versions(path, versions):
	Path(path).parent.mkdir(parents=True, exist_ok=True)
	with open(path, "w", encoding="utf-8", newline="\n") as out:
		out.write(json.dumps(versions, indent="\t") + "\n")


def main():
	parser = argparse.ArgumentParser(description=__doc__)
	parser.add_argument("--ndk", help="NDK revision (newest stable if omitted)")
	parser.add_argument("--build-tools", help="build-tools revision (newest stable if omitted)")
	parser.add_argument("--jdk", type=int, help=f"Temurin LTS line ({JDK_LINE} if omitted)")
	parser.add_argument("--gradle", help=f"Gradle version (newest final release {SETTLE_DAYS}+ days old if omitted)")
	parser.add_argument("--gradle-plugin", help=f"Android Gradle plugin version (newest stable {SETTLE_DAYS}+ days old if omitted)")
	parser.add_argument("--from-xml", type=Path, help="read Google's repository manifest from this file")
	parser.add_argument("--images-from", type=Path, help="read Google's system image manifests from <folder>.xml files in this directory")
	parser.add_argument("--archives", type=Path, help="keep downloaded archives in this directory and reuse them")
	args = parser.parse_args()

	clang = toolchain.PREBUILT_DIR / "llvm-mingw" / "bin" / ("clang" + toolchain.EXE)
	try:
		if not clang.exists():
			raise RuntimeError(f"{clang} is absent. Run python Scripts/fetch_prebuilt.py --toolchain")
		manifest = args.from_xml.read_text(encoding="utf-8") if args.from_xml else fetch_text(REPOSITORY_URL + MANIFEST_NAME)
		repository = parse_repository(manifest)
		images = {}
		for kind in sorted({kind for kind, _, _ in TEST_IMAGES}):
			text = ((args.images_from / f"{kind}.xml").read_text(encoding="utf-8") if args.images_from
					else fetch_text(REPOSITORY_URL + IMAGES_FOLDER.format(kind=kind) + IMAGES_MANIFEST_NAME))
			images[kind] = parse_repository(text)
		jdk_line = args.jdk or JDK_LINE
		jdk_assets = {
			host: json.loads(fetch_text(ADOPTIUM_URL.format(line=jdk_line, os=ADOPTIUM_HOST[host][0], arch=ADOPTIUM_HOST[host][1])))
			for host in HOSTS
		}
		bundletool = json.loads(fetch_text(RELEASE_URL.format(repository=BUNDLETOOL_REPOSITORY)))
		validation_layer = json.loads(fetch_text(RELEASE_URL.format(repository=VALIDATION_LAYER_REPOSITORY)))
		today = datetime.date.today()
		gradle = select_gradle(json.loads(fetch_text(GRADLE_VERSIONS_URL)), today, args.gradle)
		plugin = select_plugin(fetch_text(PLUGIN_MAVEN_URL + "maven-metadata.xml"),
							   lambda version: published_day(f"{PLUGIN_MAVEN_URL}{version}/gradle-{version}.pom"), today, args.gradle_plugin)
		options = {"ndk": args.ndk, "build_tools": args.build_tools, "jdk": args.jdk}
		with tempfile.TemporaryDirectory() as tmp:
			folder = args.archives.resolve() if args.archives else Path(tmp)
			folder.mkdir(parents=True, exist_ok=True)
			versions = build_versions(repository, images, jdk_assets, bundletool, validation_layer, gradle, plugin, compiler_version(clang),
							make_archive_hasher(folder), options)
	except (RuntimeError, subprocess.CalledProcessError, OSError) as error:
		print(f"Error: {error}")
		return 1

	write_versions(VERSIONS_PATH, versions)
	print(f"{VERSIONS_PATH} -> NDK {versions['ndk']['version']}, build-tools {versions['buildTools']['version']}, "
		  f"platform {versions['platform']['api']}, JDK {versions['jdk']['version']}, Gradle {versions['gradle']['version']} with plugin "
		  f"{versions['androidGradlePlugin']['version']}, LLVM runtimes {versions['llvm']['version']}")
	print(f"  emulator {versions['test']['emulator']['version']}, test images "
		  + ", ".join(f"{image['path']} r{image['revision']}" for image in versions["test"]["systemImages"]))
	print("  Next: python Scripts/fetch_prebuilt.py --toolchain --android --android-test --accept-android-sdk-license")
	return 0


if __name__ == "__main__":
	sys.exit(main())
