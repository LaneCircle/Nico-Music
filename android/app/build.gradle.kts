plugins {
    id("com.android.application") version "8.7.3"
    id("org.jetbrains.kotlin.android") version "2.0.21"
}

android {
    namespace = "com.nicomusic"
    compileSdk = 35

    defaultConfig {
        applicationId = "com.nicomusic"
        minSdk = 26
        targetSdk = 35
        versionCode = 1
        versionName = "1.0.0"
        ndk { abiFilters += listOf("arm64-v8a") }
    }

    buildTypes {
        release {
            isMinifyEnabled = false
        }
    }

    buildFeatures { buildConfig = true }

    compileOptions {
        sourceCompatibility = JavaVersion.VERSION_17
        targetCompatibility = JavaVersion.VERSION_17
    }
    kotlinOptions { jvmTarget = "17" }

    // The UI is shared with the desktop build; copy it into assets at package time.
    sourceSets["main"].assets.srcDirs("src/main/assets")
}

dependencies {
    implementation("androidx.webkit:webkit:1.12.1")
    implementation("androidx.core:core-ktx:1.13.1")
    implementation("androidx.media:media:1.7.0")
}

// Keep the bundled ui/ in sync with the desktop client.
tasks.register<Copy>("syncUi") {
    from(rootProject.file("../ui"))
    into(layout.projectDirectory.dir("src/main/assets/ui"))
}

// Copy the native libraries built by scripts/build-android-native.sh.
tasks.register<Copy>("syncNative") {
    val mpv = System.getenv("MPV_ANDROID_LIBS") ?: "${System.getProperty("user.home")}/Android/mpv"
    from("$mpv/lib/arm64-v8a") { include("*.so"); exclude("libplayer.so") }
    from(rootProject.file("../build/android/arm64-v8a")) { include("*.so") }
    into(layout.projectDirectory.dir("src/main/jniLibs/arm64-v8a"))
}

tasks.named("preBuild") {
    dependsOn("syncUi", "syncNative")
}
