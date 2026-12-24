plugins {
    id("com.android.application")
    id("kotlin-android")
    // The Flutter Gradle Plugin must be applied after the Android and Kotlin Gradle plugins.
    id("dev.flutter.flutter-gradle-plugin")
}

android {
    namespace = "org.github.krkr2.flutter_app"
    compileSdk = flutter.compileSdkVersion
    ndkVersion = "29.0.14206865"

    compileOptions {
        sourceCompatibility = JavaVersion.VERSION_17
        targetCompatibility = JavaVersion.VERSION_17
    }

    kotlinOptions {
        jvmTarget = JavaVersion.VERSION_17.toString()
    }

    defaultConfig {
        // TODO: Specify your own unique Application ID (https://developer.android.com/studio/build/application-id.html).
        applicationId = "org.github.krkr2.flutter_app"
        // You can update the following values to match your application needs.
        // For more information, see: https://flutter.dev/to/review-gradle-config.
        minSdk = flutter.minSdkVersion
        targetSdk = flutter.targetSdkVersion
        versionCode = flutter.versionCode
        versionName = flutter.versionName

        // ABIs to build: default arm64-v8a (devices) + x86_64 (emulators).
        // Override for a single-ABI build with:
        //   ./gradlew assembleDebug -PkrkrAbis=x86_64
        val targetAbis = (project.findProperty("krkrAbis") as String?)
            ?.split(",")?.map { it.trim() }?.filter { it.isNotEmpty() }
            ?: listOf("arm64-v8a", "x86_64")

        ndk {
            // Supported ABIs for ANGLE + vcpkg
            abiFilters += targetAbis
        }

        externalNativeBuild {
            cmake {
                cppFlags += "-std=c++17"
                abiFilters += targetAbis
                // Project root is ../../../../ relative to this build.gradle.kts
                val projectRoot = file("../../../../").absolutePath
                val vcpkgRoot = "${projectRoot}/.devtools/vcpkg"
                val ndkDir = android.ndkDirectory.absolutePath
                arguments += listOf(
                    "-DANDROID_STL=c++_shared",
                    "-DVCPKG_TARGET_ANDROID=ON",
                    "-DBUILD_ENGINE_API=ON",
                    "-DENABLE_TESTS=OFF",
                    "-DBUILD_TOOLS=OFF",
                    "-DVCPKG_ROOT=${vcpkgRoot}",
                    // Use vcpkg toolchain as primary, chainload Android NDK toolchain
                    "-DCMAKE_TOOLCHAIN_FILE=${vcpkgRoot}/scripts/buildsystems/vcpkg.cmake",
                    "-DVCPKG_CHAINLOAD_TOOLCHAIN_FILE=${ndkDir}/build/cmake/android.toolchain.cmake"
                )
                // For tests: a debug APK with the engine as a release has it, because a debug
                // engine hides faults (its stack tracer keeps running scripts alive):
                //   flutter build apk --debug -P krkrNativeType=Release
                (project.findProperty("krkrNativeType") as String?)?.let { arguments += "-DKRKR_NATIVE_TYPE=$it" }
            }
        }
    }

    externalNativeBuild {
        cmake {
            // Point to the project root CMakeLists.txt which builds both krkr2.so and engine_api.so
            path = file("../../../../CMakeLists.txt")
            version = "3.28.0+"
        }
    }

    buildTypes {
        release {
            // TODO: Add your own signing config for the release build.
            // Signing with the debug keys for now, so `flutter run --release` works.
            signingConfig = signingConfigs.getByName("debug")
            isMinifyEnabled = true
            isShrinkResources = true
            proguardFiles(
                getDefaultProguardFile("proguard-android-optimize.txt"),
                "proguard-rules.pro",
            )
        }
    }

    packaging {
        resources {
            excludes += listOf("**/libomp.so")
        }
        jniLibs {
            excludes += listOf("**/libomp.so")
        }
    }
}

dependencies {
    implementation("com.google.android.material:material:1.12.0")
}

flutter {
    source = "../.."
}
