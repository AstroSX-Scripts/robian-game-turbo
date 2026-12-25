plugins {
    alias(libs.plugins.android.application)
    alias(libs.plugins.kotlin.compose)
}

android {
    namespace = "com.yassernull.robiangameturbo"
    ndkVersion = "29.0.14206865"
    compileSdk {
        version = release(36) {
            minorApiLevel = 1
        }
    }

    defaultConfig {
        // Older than the code's package: a new id would install as another app, without the settings of this one.
        applicationId = "com.yassernull.nullgameturbo"
        minSdk = 23
        targetSdk = 36
        versionCode = 1
        versionName = "1.0.0"
        multiDexEnabled = true
        testInstrumentationRunner = "androidx.test.runner.AndroidJUnitRunner"
    }

    buildTypes {
        debug {
            // Virtual guests share this process. A debuggable host enables ART CheckJNI
            // for release games and can abort on JNI calls they normally make successfully.
            isDebuggable = false
        }
        release {
            isMinifyEnabled = true
            isShrinkResources = true
            proguardFiles(getDefaultProguardFile("proguard-android-optimize.txt"), "proguard-rules.pro")
        }
    }
    compileOptions {
        sourceCompatibility = JavaVersion.VERSION_17
        targetCompatibility = JavaVersion.VERSION_17
    }
    buildFeatures {
        compose = true
        aidl = true
    }
    packaging {
        jniLibs {
            useLegacyPackaging = true
        }
    }
    sourceSets["androidTest"].jniLibs.srcDir("build/virtual-blur-test-jni")
    sourceSets["main"].jniLibs.srcDir("build/rgt-tracer-jni")
}

dependencies {
    implementation(project(":Bcore"))
    implementation(platform(libs.androidx.compose.bom))
    implementation(libs.androidx.activity.compose)
    implementation(libs.androidx.compose.material3)
    implementation(libs.androidx.compose.material.icons.core)
    implementation(libs.androidx.compose.material.icons.extended)
    implementation(libs.androidx.compose.ui)
    implementation(libs.androidx.compose.ui.graphics)
    implementation(libs.androidx.compose.ui.tooling.preview)
    implementation(libs.androidx.core.ktx)
    implementation(libs.androidx.lifecycle.runtime.ktx)
    // libsu
    implementation(libs.libsu.core)
    implementation(libs.libsu.service)
    implementation(libs.libsu.nio)
    implementation(libs.shizuku.api)
    implementation(libs.shizuku.provider)
    // Glass look of the in-game menu
    implementation(libs.backdrop)

    testImplementation(libs.junit)
    androidTestImplementation(platform(libs.androidx.compose.bom))
    androidTestImplementation(libs.androidx.compose.ui.test.junit4)
    debugImplementation(libs.androidx.compose.ui.test.manifest)
    androidTestImplementation(libs.androidx.junit)
    androidTestImplementation(libs.androidx.test.runner)
}

val virtualBlurTestLibrary by tasks.registering(Exec::class) {
    inputs.files("src/androidTest/cpp/build.py", "src/androidTest/cpp/blur_vulkan_test.cpp")
    outputs.dir(layout.buildDirectory.dir("virtual-blur-test-jni"))
    commandLine("python", file("src/androidTest/cpp/build.py"), "--output", layout.buildDirectory.dir("virtual-blur-test-jni").get().asFile)
}
val rgtTracerExecutable by tasks.registering(Exec::class) {
    inputs.dir("src/main/cpp/tracer")
    outputs.dir(layout.buildDirectory.dir("rgt-tracer-jni"))
    commandLine("python", file("src/main/cpp/tracer/build.py"), "--output", layout.buildDirectory.dir("rgt-tracer-jni").get().asFile)
}
val rgtTracerNativeTest by tasks.registering(Exec::class) {
    inputs.dir("src/main/cpp/tracer")
    inputs.file("src/test/cpp/tracer_test.cpp")
    commandLine("python", file("src/main/cpp/tracer/build.py"), "--test")
}
tasks.configureEach {
    if (name.startsWith("merge") && name.endsWith("AndroidTestJniLibFolders")) dependsOn(virtualBlurTestLibrary)
    if (name.startsWith("merge") && name.endsWith("JniLibFolders") && !name.endsWith("AndroidTestJniLibFolders")) dependsOn(rgtTracerExecutable)
}
