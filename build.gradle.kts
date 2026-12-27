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

// The installed clang-format's version, or null when there is none.
fun clangFormatVersion(): String? = runCatching {
    val output =
        providers
            .exec { commandLine("clang-format", "--version") }
            .standardOutput.asText
            .get()
    Regex("""clang-format version (\d+\.\d+\.\d+)""").find(output)?.groupValues?.get(1)
}.getOrNull()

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
        target("app/src/**/*.java", "engine/java/**/*.java", "tools/apk_patch/java/**/*.java", "tests/**/*.java")
        googleJavaFormat("1.24.0").aosp().reorderImports(true)
    }

    // Our own C and C++ with the style in .clang-format, when clang-format is installed: its
    // version is the one Spotless asks for. Generated shader headers, SMAA's tables and the
    // Zygisk header are left as they are, like the vendored trees.
    val clangFormat = clangFormatVersion()
    if (clangFormat != null) {
        cpp {
            target(
                "engine/**/*.c",
                "engine/**/*.cpp",
                "engine/**/*.h",
                "module/native/**/*.c",
                "module/native/**/*.cpp",
                "module/native/**/*.h",
                "module/native/**/*.hpp",
                "app/src/**/*.c",
                "app/src/**/*.cpp",
                "app/src/**/*.h",
                "tests/**/*.c",
                "tests/**/*.cpp",
                "tests/**/*.h",
                "tools/apk_patch/native/**/*.c",
                "tools/apk_patch/native/**/*.cpp",
                "tools/apk_patch/native/**/*.h",
            )
            targetExclude("engine/effects/*_spirv.h", "engine/effects/shaders.h", "engine/effects/smaa/**", "module/native/zygisk.hpp")
            // Given inline: Spotless passes clang-format the file on its standard input.
            val style = file(".clang-format").readLines().map { it.trim() }.filter { it.isNotEmpty() && !it.startsWith("#") }
            clangFormat(clangFormat).style(style.joinToString(", ", "{", "}"))
        }
    } else {
        logger.warn("clang-format is not installed: C and C++ files are not formatted")
    }

    // Languages with no formatter here: only trailing spaces and the last newline, tabs kept.
    format("other") {
        val kinds = listOf("glsl", "py", "sh", "cmake", "mk", "aidl", "txt", "toml", "pro", "prop")
        val folders = listOf("app/src", "engine", "module/native", "module/template", "module/scripts", "tests", "tools", "gradle")
        target(folders.flatMap { folder -> kinds.map { "$folder/**/*.$it" } } + "module/build.py")
        trimTrailingWhitespace()
        endWithNewline()
    }

    format("xml") {
        target("app/src/**/*.xml")
        trimTrailingWhitespace()
        leadingTabsToSpaces(4)
        endWithNewline()
    }
}

tasks.register("format") {
    group = "formatting"
    description = "Formats all of the project's own code (vendored trees are left as they are)"
    dependsOn("spotlessApply")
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
//   ./gradlew buildModule                         release zip, every architecture
//   ./gradlew buildModule -PmoduleAbi=arm64-v8a   only that one
//   ./gradlew buildModuleDebug
fun registerModuleTask(
    taskName: String,
    buildType: String,
) = tasks.register<Exec>(taskName) {
    group = "build"
    dependsOn("spotlessApply")
    description = "Builds the Magisk module zip ($buildType) from the shared native engine"
    workingDir = layout.projectDirectory.dir("module").asFile
    val abi = providers.gradleProperty("moduleAbi").orNull
    val sdk =
        System.getenv("ANDROID_HOME") ?: System.getenv("ANDROID_SDK_ROOT")
            ?: file("local.properties")
                .takeIf { it.isFile }
                ?.readLines()
                ?.firstOrNull { it.startsWith("sdk.dir=") }
                ?.removePrefix("sdk.dir=")
    if (sdk != null) environment("ANDROID_HOME", sdk)
    val only = if (abi != null) listOf("-a", abi) else emptyList()
    commandLine(listOf("python3", "build.py", "-t", buildType, "zip") + only)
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
    val extra =
        providers
            .gradleProperty("deviceTestArgs")
            .orElse("")
            .get()
            .split(" ")
            .filter { it.isNotBlank() }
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
    // The module's build and the zips it made.
    delete("module/build", "module/output", "module/release")

    project.allprojects.forEach { project ->
        delete(project.layout.buildDirectory)
    }
}
