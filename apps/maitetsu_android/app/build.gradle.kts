// The game as an app of its own: the krkr2 engine draws straight into the
// window, without Flutter and without a list of games.
plugins {
    id("com.android.application")
    id("org.jetbrains.kotlin.android")
}

android {
    namespace = "org.tvp.kirikiri2"
    compileSdk = 36
    ndkVersion = "29.0.14206865"

    buildFeatures { buildConfig = true }

    compileOptions {
        sourceCompatibility = JavaVersion.VERSION_17
        targetCompatibility = JavaVersion.VERSION_17
    }
    kotlinOptions {
        jvmTarget = "17"
    }

    // arm64-v8a for phones; -PkrkrAbis=x86_64 for emulators.
    val abis = (project.findProperty("krkrAbis") as String?)
        ?.split(",")?.map { it.trim() }?.filter { it.isNotEmpty() }
        ?: listOf("arm64-v8a")
    val engineRoot = file("../../..").absolutePath.replace('\\', '/')

    defaultConfig {
        applicationId = "org.krkr2.maitetsu"
        minSdk = 24
        targetSdk = 36
        // One file for every platform: the name, and a number that only ever goes up (year, month, day, build of the day). tests/test_release.py
        val version = file("$engineRoot/VERSION").readLines()
        versionCode = version[1].trim().toInt()
        versionName = version[0].trim()
        // -PpatchUrl=http://.../ to test the update of the translation with a server of one's own.
        val testServer = project.findProperty("patchUrl") as String?
        // The address of the manifest is in cpp/core/environ/PatchConfig.h, for iOS alike; here only that of a test.
        val patchManifestUrl = testServer?.let { it + "manifest.json" }.orEmpty()
        buildConfigField("String", "PATCH_MANIFEST_URL", "\"$patchManifestUrl\"")
        buildConfigField("boolean", "TEST_SERVER", (testServer != null).toString())
        manifestPlaceholders["testServer"] = (testServer != null).toString()
        // -PengineTest: an app of its own next to the game, for made-up models that a test puts into its own folder. It may not look anywhere else.
        val engineTest = project.hasProperty("engineTest")
        buildConfigField("boolean", "ENGINE_TEST", engineTest.toString())
        if (engineTest) applicationIdSuffix = ".enginetest"
        ndk { abiFilters += abis }
        externalNativeBuild {
            cmake {
                cppFlags += "-std=c++17"
                abiFilters += abis
                val vcpkg = "$engineRoot/.devtools/vcpkg"
                val ndk = android.ndkDirectory.absolutePath.replace('\\', '/')
                arguments += listOf(
                    "-DANDROID_STL=c++_shared",
                    "-DVCPKG_TARGET_ANDROID=ON",
                    "-DBUILD_ENGINE_API=ON",
                    "-DENABLE_TESTS=OFF",
                    "-DBUILD_TOOLS=OFF",
                    "-DMAITETSU_TEST_KEYS=${if (engineTest) "ON" else "OFF"}",
                    "-DVCPKG_ROOT=$vcpkg",
                    "-DCMAKE_TOOLCHAIN_FILE=$vcpkg/scripts/buildsystems/vcpkg.cmake",
                    "-DVCPKG_CHAINLOAD_TOOLCHAIN_FILE=$ndk/build/cmake/android.toolchain.cmake"
                )
            }
        }
    }

    externalNativeBuild {
        cmake {
            path = file("../../../CMakeLists.txt")
            version = "3.28.0+"
        }
    }

    buildTypes {
        release {
            // Signed with the debug key until there is a release key.
            signingConfig = signingConfigs.getByName("debug")
            isMinifyEnabled = true
            isShrinkResources = true
            proguardFiles(getDefaultProguardFile("proguard-android-optimize.txt"), "proguard-rules.pro")
        }
    }

    if (project.hasProperty("engineTest") && !project.hasProperty("patchUrl")) { // no right to use the net, but to test the update
        listOf("debug", "release").forEach { sourceSets.getByName(it).manifest.srcFile("src/enginetest/AndroidManifest.xml") }
    }

    packaging {
        jniLibs { excludes += listOf("**/libomp.so") }
    }
}
