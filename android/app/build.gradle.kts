plugins {
    id("com.android.application")
    id("org.jetbrains.kotlin.android")
}

android {
    namespace = "com.yotakon.pes6recomp"
    compileSdk = 34
    ndkVersion = "27.2.12479018"

    defaultConfig {
        applicationId = "com.yotakon.pes6recomp"
        minSdk = 26
        targetSdk = 34
        // CI (repo publico PES6-Recomp-CI) pasa el numero de run; cada APK
        // publicado es distinto y creciente. En local queda 1.0.0 / 1.
        val buildNumber = System.getenv("PES6_BUILD_NUMBER")?.toIntOrNull() ?: 0
        versionCode = if (buildNumber > 0) buildNumber else 1
        versionName = if (buildNumber > 0) "1.0.$buildNumber" else "1.0.0"

        ndk {
            // PES6_ABI=x86_64 solo para el emulador de pruebas en CI.
            abiFilters += listOf(System.getenv("PES6_ABI") ?: "arm64-v8a")
        }

        externalNativeBuild {
            cmake {
                cppFlags += listOf("-std=c++20", "-O2")
                arguments += listOf("-DANDROID_STL=c++_static")
            }
        }
    }

    androidResources {
        // El ELF descifrado se copia a filesDir sin descomprimir.
        noCompress += listOf("ELF", "elf")
    }

    externalNativeBuild {
        cmake {
            path = file("src/main/cpp/CMakeLists.txt")
        }
    }

    packaging {
        jniLibs {
            // Las .so se comprimen y se extraen al instalar; asi el APK baja
            // de ~500 MB (sin comprimir) a un tamano manejable.
            useLegacyPackaging = true
        }
    }

    val keystoreFile = System.getenv("KEYSTORE_FILE")
    signingConfigs {
        if (!keystoreFile.isNullOrEmpty()) {
            create("release") {
                storeFile = file(keystoreFile)
                storePassword = System.getenv("KEYSTORE_PASSWORD")
                keyAlias = System.getenv("KEY_ALIAS")
                keyPassword = System.getenv("KEY_PASSWORD")
            }
        }
    }

    buildTypes {
        release {
            isMinifyEnabled = false
            // Sin simbolos de depuracion en el APK (el corpus AOT es enorme).
            ndk {
                debugSymbolLevel = "none"
            }
            signingConfigs.findByName("release")?.let { signingConfig = it }
        }
    }

    compileOptions {
        sourceCompatibility = JavaVersion.VERSION_17
        targetCompatibility = JavaVersion.VERSION_17
    }

    kotlinOptions {
        jvmTarget = "17"
    }
}

dependencies {
}
