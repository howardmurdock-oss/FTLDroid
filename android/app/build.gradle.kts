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
        // CI sets these from the release tag (.github/workflows/release.yml)
        versionCode = (System.getenv("FTLDROID_VERSION_CODE") ?: "2").toInt()
        versionName = System.getenv("FTLDROID_VERSION_NAME") ?: "0.2-test"
        ndk { abiFilters += "arm64-v8a" }
    }

    signingConfigs {
        // app/debug.keystore by default (not in the repository); CI passes its own
        create("local") {
            storeFile = file(System.getenv("FTLDROID_KEYSTORE") ?: "../../app/debug.keystore")
            storePassword = System.getenv("FTLDROID_KEYSTORE_PASSWORD") ?: "android"
            keyAlias = System.getenv("FTLDROID_KEY_ALIAS") ?: "ftldroid"
            keyPassword = System.getenv("FTLDROID_KEY_PASSWORD") ?: "android"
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
