plugins {
    id("com.android.application")
}

// The version is the one of the Windows tool.
val version = Regex("\"([0-9.]+)\"").find(rootProject.file("../src/version.h").readText())!!.groupValues[1]
val numbers = version.split('.').map { it.toInt() }

android {
    namespace = "com.johnthefarmer.nezhaflasher"
    compileSdk = 36
    ndkVersion = "28.2.13676358"

    defaultConfig {
        applicationId = "com.johnthefarmer.nezhaflasher"
        minSdk = 29
        targetSdk = 36
        versionCode = numbers[0] * 10000 + numbers.getOrElse(1) { 0 } * 100 + numbers.getOrElse(2) { 0 }
        versionName = version
        ndk {
            abiFilters += "arm64-v8a"
        }
        externalNativeBuild {
            cmake {
                arguments += "-DANDROID_STL=c++_static"
            }
        }
    }

    externalNativeBuild {
        cmake {
            path = file("src/main/cpp/CMakeLists.txt")
            version = "3.22.1"
        }
    }

    sourceSets["main"].assets.directories += rootProject.file("../third_party/fonts").path

    packaging {
        jniLibs {
            // adb and fastboot are programs, so they have to be real files on the phone.
            useLegacyPackaging = true
            keepDebugSymbols += listOf("**/libadb.so", "**/libfastboot.so", "**/libmke2fs.so", "**/libmake_f2fs.so")
        }
    }

    // The release key is not in the repository. Its file and password are set in the user's own gradle.properties.
    val releaseKey = providers.gradleProperty("nezhaFlasherStoreFile").orNull
    if (releaseKey != null) signingConfigs.create("release") {
        storeFile = file(releaseKey)
        storePassword = providers.gradleProperty("nezhaFlasherStorePassword").get()
        keyAlias = providers.gradleProperty("nezhaFlasherKeyAlias").get()
        keyPassword = providers.gradleProperty("nezhaFlasherKeyPassword").get()
    }

    buildTypes {
        release {
            isMinifyEnabled = false
            signingConfig = signingConfigs.findByName("release")
        }
    }

    compileOptions {
        sourceCompatibility = JavaVersion.VERSION_17
        targetCompatibility = JavaVersion.VERSION_17
    }

    lint {
        disable += setOf("ExpiredTargetSdkVersion", "GradleDependency")
    }
}

// A copy named like the Windows exe, for uploading to a release.
val releaseCopy = tasks.register<Copy>("releaseCopy") {
    from(layout.buildDirectory.file("outputs/apk/release/app-release.apk"))
    into(layout.buildDirectory.dir("release"))
    rename("app-release.apk", "LOS-Xiaomi17Ultra-Flasher-$version.apk")
}
tasks.matching { it.name == "assembleRelease" }.configureEach { finalizedBy(releaseCopy) }

dependencies {
    implementation("androidx.activity:activity-ktx:1.12.3")
    implementation("androidx.core:core-ktx:1.17.0")
}
