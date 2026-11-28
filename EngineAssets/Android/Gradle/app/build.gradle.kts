plugins {
	id("com.android.application")
}

android {
	namespace = "{{PACKAGE}}"
	compileSdk = {{TARGET_API}}
	buildToolsVersion = "{{BUILD_TOOLS}}"

	defaultConfig {
		applicationId = "{{PACKAGE}}"
		minSdk = {{MIN_API}}
		targetSdk = {{TARGET_API}}
		versionCode = {{VERSION_CODE}}
		versionName = "{{VERSION_NAME}}"
		ndk {
			abiFilters += "{{ABI}}"
		}
	}

	signingConfigs {
		create("shalltear") {
			storeFile = file(System.getenv("SHALLTEAR_KEYSTORE") ?: "shalltear.keystore")
			storePassword = System.getenv("SHALLTEAR_STORE_PASSWORD")
			keyAlias = System.getenv("SHALLTEAR_KEY_ALIAS")
			keyPassword = System.getenv("SHALLTEAR_KEY_PASSWORD")
		}
	}

	buildTypes {
		getByName("debug") {
			signingConfig = signingConfigs.getByName("shalltear")
		}
		getByName("release") {
			isMinifyEnabled = false
			signingConfig = signingConfigs.getByName("shalltear")
		}
	}

	sourceSets {
		getByName("main") {
			manifest.srcFile("{{MANIFEST}}")
			jniLibs.directories.add("{{LIBRARIES}}")
			assets.directories.add("{{ASSETS}}")
			res.directories.add("{{RESOURCES}}")
			res.directories.add("{{USER_FOLDER}}/res")
			java.directories.add("{{USER_FOLDER}}/src")
			kotlin.directories.add("{{USER_FOLDER}}/src")
		}
	}

	packaging {
		jniLibs {
			useLegacyPackaging = false
			keepDebugSymbols += "**/*.so"
		}
	}

	androidResources {
		noCompress += "slpak"
	}
}

dependencies {
{{JARS}}
}

val userDependencies = file("{{USER_FOLDER}}/dependencies.gradle.kts")
if (userDependencies.exists()) {
	apply(from = userDependencies)
}
