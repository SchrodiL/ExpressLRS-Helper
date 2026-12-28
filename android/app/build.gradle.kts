import org.gradle.api.tasks.Sync

plugins {
    id("com.android.application")
    id("org.jetbrains.kotlin.android")
}

val repoRoot = rootProject.projectDir.parentFile
val themeEditorAssetsDir = layout.buildDirectory.dir("generated/themeEditorAssets")

// The web theme editor in tools/simulator is the single source of truth. Copy
// the runtime files into the APK assets at build time, omitting PWA-only files
// and the WebSerial/esptool bundle that the app's export-only editor never uses.
val syncThemeEditorAssets by tasks.registering(Sync::class) {
    from(repoRoot.resolve("tools/simulator")) {
        exclude(
            "test/**",
            "README.md",
            "package.json",
            "sw.js",
            "flash.html",
            "js/flasher.js",
            "firmware/**",
            "update.json",
            "vendor/ui.wasm",
            "vendor/esptool-js-0.7.1.js",
            "vendor/LICENSE-esptool-js.txt",
        )
    }
    into(themeEditorAssetsDir.map { it.dir("theme_editor") })
}

android {
    namespace = "com.elrshelper.remote"
    compileSdk = 35

    defaultConfig {
        applicationId = "com.elrshelper.remote"
        minSdk = 26
        targetSdk = 35
        versionCode = 1
        versionName = "1.0.0"
    }

    buildTypes {
        release {
            isMinifyEnabled = false
            proguardFiles(
                getDefaultProguardFile("proguard-android-optimize.txt"),
                "proguard-rules.pro"
            )
        }
    }

    compileOptions {
        sourceCompatibility = JavaVersion.VERSION_17
        targetCompatibility = JavaVersion.VERSION_17
    }

    kotlinOptions {
        jvmTarget = "17"
    }

    androidResources {
        // Keep the fixed WAV voice clips uncompressed so SoundPool and the WAV
        // duration parser can use them directly.
        noCompress += listOf("wav")
    }

    sourceSets {
        getByName("main") {
            assets.srcDir(themeEditorAssetsDir)
        }
    }

    testOptions {
        unitTests.isReturnDefaultValues = true
    }
}

tasks.configureEach {
    if (name.startsWith("merge") && name.endsWith("Assets")) {
        dependsOn(syncThemeEditorAssets)
    }
}
tasks.named("preBuild") {
    dependsOn(syncThemeEditorAssets)
}

dependencies {
    // Intentionally no AndroidX / Material / coroutines / network libraries.
    // Only the Kotlin stdlib and Android framework APIs are used.
    testImplementation("junit:junit:4.13.2")
}
