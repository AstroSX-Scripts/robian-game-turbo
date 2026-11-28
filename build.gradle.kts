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

tasks.named<Delete>("clean") {
    delete(layout.buildDirectory)

    project.allprojects.forEach { project ->
        delete(project.layout.buildDirectory)
    }
}
