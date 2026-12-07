// Top-level build file where you can add configuration options common to all sub-projects/modules.
plugins {
    alias(libs.plugins.android.application) apply false
    alias(libs.plugins.android.library) apply false
    alias(libs.plugins.kotlin.compose) apply false
    alias(libs.plugins.spotless)
}

extra["compileSdkVersion"] = 36
extra["targetSdkVersion"] = 28
extra["minSdk"] = 24
extra["hiddenApiBypass"] = "4.3"

configure<com.diffplug.gradle.spotless.SpotlessExtension> {
    kotlin {
        target("app/src/**/*.kt")
        ktlint().editorConfigOverride(
            mapOf(
                "ktlint_standard_max-line-length" to "disabled",
                "max_line_length" to "off",
            ),
        )
        trimTrailingWhitespace()
        leadingTabsToSpaces(4)
        endWithNewline()
    }

    kotlinGradle {
        target("build.gradle.kts", "settings.gradle.kts", "app/build.gradle.kts")
        ktlint().editorConfigOverride(
            mapOf(
                "ktlint_standard_max-line-length" to "disabled",
                "max_line_length" to "off",
            ),
        )
    }

    format("xml") {
        target("app/src/**/*.xml")
        trimTrailingWhitespace()
        leadingTabsToSpaces(4)
        endWithNewline()
    }
}

subprojects {
    plugins.withId("com.android.application") {
        tasks.named("preBuild").configure {
            dependsOn(":spotlessApply")
        }
    }
}

// Native build of the Magisk/Zygisk module. It compiles the same shared graphics
// engine (shared/native/engine) as the virtual environment, with the build flag
// RGT_TARGET=MAGISK (the app's own build uses RGT_TARGET_VIRTUAL).
//   ./gradlew buildModule                         release zip, arm64-v8a
//   ./gradlew buildModule -PmoduleAbi=armeabi-v7a
//   ./gradlew buildModuleDebug
fun registerModuleTask(taskName: String, buildType: String) = tasks.register<Exec>(taskName) {
    group = "build"
    description = "Builds the Magisk module zip ($buildType) from the shared native engine"
    workingDir = layout.projectDirectory.dir("module").asFile
    val abi = providers.gradleProperty("moduleAbi").orElse("arm64-v8a").get()
    val sdk = System.getenv("ANDROID_HOME") ?: System.getenv("ANDROID_SDK_ROOT")
        ?: file("local.properties").takeIf { it.isFile }?.readLines()
            ?.firstOrNull { it.startsWith("sdk.dir=") }?.removePrefix("sdk.dir=")
    if (sdk != null) environment("ANDROID_HOME", sdk)
    commandLine("python3", "build.py", "-t", buildType, "zip", "-a", abi)
}
registerModuleTask("buildModule", "release")
registerModuleTask("buildModuleDebug", "debug")

tasks.named<Delete>("clean") {
    delete(layout.buildDirectory)

    project.allprojects.forEach { project ->
        delete(project.layout.buildDirectory)
    }
}
