plugins {
    id("com.android.application")
}

android {
    namespace = "com.ftldroid.launcher"
    compileSdk = 36

    defaultConfig {
        applicationId = "com.ftldroid.launcher"
        minSdk = 29
        targetSdk = 34
        versionCode = 2
        versionName = "0.2-test"
        ndk { abiFilters += "arm64-v8a" }
    }

    signingConfigs {
        create("local") {
            storeFile = file("D:/FTLDroid/app/debug.keystore")
            storePassword = "android"
            keyAlias = "ftldroid"
            keyPassword = "android"
        }
    }

    buildTypes {
        getByName("debug") {
            signingConfig = signingConfigs.getByName("local")
        }
        getByName("release") {
            signingConfig = signingConfigs.getByName("local")
            isMinifyEnabled = false
        }
    }

    compileOptions {
        sourceCompatibility = JavaVersion.VERSION_17
        targetCompatibility = JavaVersion.VERSION_17
    }

    packaging {
        // native libraries must exist as files: the launcher symlinks the shim
        // under the Linux library names Box64 looks for
        jniLibs { useLegacyPackaging = true }
        resources {
            excludes += setOf(
                "META-INF/INDEX.LIST", "META-INF/DEPENDENCIES", "META-INF/*.kotlin_module",
                "META-INF/versions/**", "META-INF/LICENSE*", "META-INF/NOTICE*",
                "META-INF/io.netty.versions.properties",
            )
        }
    }
}

dependencies {
    implementation("in.dragonbra:javasteam:1.8.0")
    implementation("in.dragonbra:javasteam-depotdownloader:1.8.0")
    // JavaSteam needs BouncyCastle for Steam's crypto (manifest decryption etc.)
    implementation("org.bouncycastle:bcprov-jdk18on:1.86")
    // JavaSteam's optional decompressors for Steam content (LZMA, Zstandard)
    implementation("org.tukaani:xz:1.12")
    implementation("com.github.luben:zstd-jni:1.5.7-6@aar")
    implementation("com.google.zxing:core:3.5.3")
    implementation("androidx.documentfile:documentfile:1.1.0")
}
