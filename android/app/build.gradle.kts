plugins {
    id("com.android.application")
    id("org.jetbrains.kotlin.android")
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

    testOptions {
        unitTests.isReturnDefaultValues = true
    }
}

dependencies {
    // Intentionally no AndroidX / Material / coroutines / network libraries.
    // Only the Kotlin stdlib and Android framework APIs are used.
    testImplementation("junit:junit:4.13.2")
}
