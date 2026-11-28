plugins {
    alias(libs.plugins.android.application)
    alias(libs.plugins.kotlin.compose)
}

android {
    namespace = "com.yassernull.rootgameturbo"
    compileSdk {
        version = release(36) {
            minorApiLevel = 1
        }
    }

    defaultConfig {
        applicationId = "com.yassernull.rootgameturbo"
        minSdk = 23
        targetSdk = 36
        versionCode = 1
        versionName = "1.0.0"
        multiDexEnabled = true
        testInstrumentationRunner = "androidx.test.runner.AndroidJUnitRunner"
    }

    buildTypes {
        release {
            isMinifyEnabled = true
            isShrinkResources = true
        }
    }
    compileOptions {
        sourceCompatibility = JavaVersion.VERSION_17
        targetCompatibility = JavaVersion.VERSION_17
    }
    buildFeatures {
        compose = true
    }
    sourceSets["androidTest"].jniLibs.srcDir("build/virtual-blur-test-jni")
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

    testImplementation(libs.junit)
    androidTestImplementation(libs.androidx.junit)
    androidTestImplementation(libs.androidx.test.runner)
}

val virtualBlurTestLibrary by tasks.registering(Exec::class) {
    inputs.files("src/androidTest/cpp/build.py", "src/androidTest/cpp/blur_vulkan_test.cpp")
    outputs.dir(layout.buildDirectory.dir("virtual-blur-test-jni"))
    commandLine("python", file("src/androidTest/cpp/build.py"), "--output", layout.buildDirectory.dir("virtual-blur-test-jni").get().asFile)
}
tasks.configureEach {
    if (name.startsWith("merge") && name.endsWith("AndroidTestJniLibFolders")) dependsOn(virtualBlurTestLibrary)
}
