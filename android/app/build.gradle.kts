plugins {
    id("com.android.application")
    id("org.jetbrains.kotlin.android")
}

android {
    namespace = "dev.miltkozi.madodra"
    compileSdk = 35
    buildToolsVersion = "35.0.1"
    ndkVersion = "29.0.14206865"
    defaultConfig {
        applicationId = "dev.miltkozi.madodra"
        minSdk = 31
        targetSdk = 35
        versionCode = 80201
        versionName = "8.2.1"
        testInstrumentationRunner = "androidx.test.runner.AndroidJUnitRunner"
        ndk { abiFilters += listOf("arm64-v8a", "x86_64") }
        externalNativeBuild.cmake {
            arguments += "-DANDROID_STL=c++_static"
            targets += "madodra_android"
        }
    }
    val releaseKey = signingConfigs.create("release") {
        storeFile = System.getenv("MADODRA_KEYSTORE_PATH")?.takeIf { it.isNotBlank() }?.let { file(it) }
        storePassword = System.getenv("MADODRA_KEYSTORE_PASSWORD")
        keyAlias = System.getenv("MADODRA_KEY_ALIAS")
        keyPassword = System.getenv("MADODRA_KEY_PASSWORD")
        enableV2Signing = true
        enableV3Signing = true
    }
    buildTypes {
        release {
            isMinifyEnabled = false
            signingConfig = releaseKey
        }
    }
    buildFeatures { buildConfig = true }
    // Map the two models directly from the APK on the first v6 OCR request.
    androidResources { noCompress += "onnx" }
    testOptions.unitTests.all {
        it.inputs.dir("src/main/assets/ocr_v6_small")
        it.inputs.files(fileTree("../../qa") { include("s23u_story_half_translated_2026-12-30.png") })
    }
    externalNativeBuild.cmake {
        path = file("src/main/cpp/CMakeLists.txt")
        version = "3.31.6"
    }
    compileOptions {
        sourceCompatibility = JavaVersion.VERSION_17
        targetCompatibility = JavaVersion.VERSION_17
    }
}

// Inspect the resolved graph so aggregate tasks and abbreviated task names are covered too.
val releasePackaging = setOf("assembleRelease", "packageRelease", "bundleRelease",
    "packageReleaseBundle", "signReleaseBundle")
gradle.taskGraph.whenReady {
    if (allTasks.any { it.project == project && it.name in releasePackaging }) {
        val required = listOf("MADODRA_KEYSTORE_PATH", "MADODRA_KEYSTORE_PASSWORD",
            "MADODRA_KEY_ALIAS", "MADODRA_KEY_PASSWORD")
        val missing = required.filter { System.getenv(it).isNullOrBlank() }
        if (missing.isNotEmpty()) {
            throw GradleException("Release signing requires non-blank environment variables: ${missing.joinToString()}")
        }
        if (android.signingConfigs.getByName("release").storeFile?.isFile != true) {
            throw GradleException("Release signing requires MADODRA_KEYSTORE_PATH to point to an existing file.")
        }
    }
}

kotlin { compilerOptions { jvmTarget.set(org.jetbrains.kotlin.gradle.dsl.JvmTarget.JVM_17) } }

dependencies {
    val ortVersion = "1.24.3"
    implementation("com.microsoft.onnxruntime:onnxruntime-android:$ortVersion")
    testRuntimeOnly("com.microsoft.onnxruntime:onnxruntime:$ortVersion")
    implementation("com.google.android.material:material:1.12.0")
    implementation("com.google.mlkit:text-recognition-japanese:16.0.1")
    implementation("com.squareup.okhttp3:okhttp:4.12.0")
    testImplementation("junit:junit:4.13.2")
    testImplementation("org.json:json:20240303")
    testImplementation("com.squareup.okhttp3:mockwebserver:4.12.0")
    androidTestImplementation("androidx.test.ext:junit:1.2.1")
    androidTestImplementation("androidx.test:runner:1.6.2")
}
