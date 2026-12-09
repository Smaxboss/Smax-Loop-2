plugins {
    id("com.android.application")
    id("org.jetbrains.kotlin.android")
}
android {
    namespace = "com.smaxloop.beta"
    compileSdk = 35
    defaultConfig {
        applicationId = "com.smaxloop.beta"
        minSdk = 26
        targetSdk = 35
        versionCode = 6
        versionName = "0.6"
        ndk {
            abiFilters += listOf("arm64-v8a", "armeabi-v7a")
            // Oboe prefab binaries are built against the shared C++ runtime.
            // Match that runtime to avoid CXX1212 during CMake configuration.
            stl = "c++_shared"
        }
        externalNativeBuild { cmake { cppFlags += listOf("-std=c++17", "-O2"); arguments += listOf("-DANDROID_STL=c++_shared") } }
    }
    buildFeatures { prefab = true }
    externalNativeBuild { cmake { path = file("src/main/cpp/CMakeLists.txt"); version = "3.22.1" } }
    compileOptions {
        sourceCompatibility = JavaVersion.VERSION_17
        targetCompatibility = JavaVersion.VERSION_17
    }
    kotlinOptions { jvmTarget = "17" }
}
dependencies {
    implementation("com.google.oboe:oboe:1.9.3")
}
