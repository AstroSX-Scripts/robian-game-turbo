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

    // Our own Java only; vendored trees (blackbox, lsplant, arm32-runtime) keep their upstream style.
    java {
        target("app/src/**/*.java", "engine/java/**/*.java", "module/java/**/*.java", "tools/apk_patch/java/**/*.java")
        googleJavaFormat("1.24.0").aosp().reorderImports(true)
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
// engine (engine/) as the virtual environment, with the build flag
// ENGINE_TARGET=MAGISK (the app's own build uses ENGINE_TARGET_VIRTUAL).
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

// Tests that must run on the phone itself (tests/device): they use the phone's
// own GPU driver and need no app. Run Gradle on the phone (Termux), or run
// tests/device/run.sh directly, which this calls.
//   ./gradlew framegenDeviceTests
//   ./gradlew framegenDeviceTests -PdeviceTestArgs="--group=perf --root"
tasks.register<Exec>("framegenDeviceTests") {
    group = "device"
    description = "Builds and runs the frame generation tests on this phone's GPU (Termux, no app)"
    workingDir = layout.projectDirectory.asFile
    val extra = providers.gradleProperty("deviceTestArgs").orElse("").get()
        .split(" ").filter { it.isNotBlank() }
    commandLine(listOf("bash", "tests/device/run.sh") + extra)
    val onPhone = java.io.File("/system/build.prop").exists()
    doFirst {
        if (!onPhone) {
            throw GradleException("framegenDeviceTests must run on the phone (Termux); this machine is not Android")
        }
    }
}

tasks.named<Delete>("clean") {
    delete(layout.buildDirectory)

    project.allprojects.forEach { project ->
        delete(project.layout.buildDirectory)
    }
}
