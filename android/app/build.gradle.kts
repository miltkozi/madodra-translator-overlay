import java.security.MessageDigest

plugins {
    id("com.android.application")
    id("org.jetbrains.kotlin.android")
}

val ortVersion = "1.24.3"
val qnnVersion = "2.42.0" // onnxruntime-android-qnn 1.24.3 POM
val x86Ort by configurations.creating { isTransitive = false }
val hexagon by configurations.creating { isTransitive = false }

// The QNN AAR only contains arm64. Take just the x86_64 JNI pair from
// the matching CPU AAR, without adding a second copy of the Java API.
val extractEmulatorOrt by tasks.registering(Sync::class) {
    from(zipTree(x86Ort.elements.map { it.single().asFile })) {
        include("jni/x86_64/libonnxruntime*.so")
        eachFile { path = path.removePrefix("jni/") }
    }
    into(layout.buildDirectory.dir("generated/ortJni"))
}

// These are 32-bit Hexagon DSP programs, never loaded by Android's ELF
// loader. Keep them byte-exact, away from AGP stripping and APK lib/.
val extractQnnAssets by tasks.registering(Sync::class) {
    includeEmptyDirs = false
    from(zipTree(hexagon.elements.map { it.single().asFile })) {
        include("jni/arm64-v8a/libQnnHtpV*Skel.so", "NOTICE.txt", "LICENSE.pdf")
        exclude("**/*V68Skel.so")
        eachFile {
            path = if (name.endsWith(".so")) "hexagon/" + name.removeSuffix(".so") + ".bin"
                   else "qnn/$name"
        }
    }
    val output = layout.buildDirectory.dir("generated/qnnAssets")
    into(output)
    // Pin the exact packaged bytes without decompressing every APK asset
    // again just to validate a cache hit on the device.
    doLast {
        val dir = output.get().asFile
        val skels = dir.resolve("hexagon").listFiles().orEmpty().sortedBy { it.name }
        check(skels.isNotEmpty())
        dir.resolve("qnn/hexagon.sha256").printWriter().use { manifest ->
            for (skel in skels) {
                val hash = MessageDigest.getInstance("SHA-256").digest(skel.readBytes())
                manifest.println("${skel.name} ${skel.length()} ${hash.joinToString("") { "%02x".format(it) }}")
            }
        }
    }
}
val htpAssets = layout.buildDirectory.dir("generated/htpAssets")
val generateHtpManifest by tasks.registering {
    val dir = file("src/main/assets/htp")
    val target = htpAssets.map { it.file("htp/manifest.txt") }
    inputs.dir(dir)
    outputs.file(target)
    doLast {
        val names = listOf(73, 75, 79, 81).map { "libggml-htp-v$it.so" }
        check(dir.listFiles().orEmpty().map { it.name }.sorted() == names)
        target.get().asFile.printWriter().use { manifest ->
            for (name in names) {
                val skel = dir.resolve(name)
                check(skel.length() > 0)
                val hash = MessageDigest.getInstance("SHA-256").digest(skel.readBytes())
                manifest.println("$name ${skel.length()} ${hash.joinToString("") { "%02x".format(it) }}")
            }
        }
    }
}
val schemaDir = layout.buildDirectory.dir("generated/jniSchema")
val generateJniSchema by tasks.registering {
    val schema = file("src/main/cpp/jni_schema.def")
    inputs.file(schema)
    outputs.dir(schemaDir)
    doLast {
        val field = Regex("""FIELD\((\w+), (\d+)\)""")
        val target = schemaDir.get().file("JniSchema.kt").asFile
        val fields = schema.readLines().filter { it.startsWith("FIELD") }.associate { line ->
            val (name, value) = requireNotNull(field.matchEntire(line)).destructured
            name to value.toInt()
        }
        check(fields.getValue("VERSION") == 4 && fields.getValue("LENGTH") == fields.getValue("CANCELLED_TICKET") + 1)
        target.parentFile.mkdirs()
        target.printWriter().use { out ->
            out.println("package dev.miltkozi.madodra")
            out.println("internal object JniSchema {")
            fields.forEach { (name, value) ->
                out.println("    const val $name = $value")
            }
            out.println("}")
        }
    }
}
tasks.named("preBuild") { dependsOn(extractEmulatorOrt, extractQnnAssets, generateHtpManifest, generateJniSchema) }

// Unit tests run on the development machine. Do not load a cross-compiled
// Android .so or duplicate the provider contract in a JVM-only fallback.
val hostJni = layout.buildDirectory.dir("hostJni")
val hostLibrary = hostJni.map { it.file("lib/${System.mapLibraryName("madodra_android")}") }
val hostCmakeFiles = files("src/main/cpp/CMakeLists.txt", "../../CMakeLists.txt",
    "src/main/assets/glossaries/madoka_exedra.txt", "../../tests/glossary_cases.txt")
val hostCmakeCache = hostJni.map { it.file("CMakeCache.txt") }
val configureHostJni by tasks.registering(Exec::class) {
    val jdk = file(System.getProperty("java.home")).invariantSeparatorsPath
    inputs.files(hostCmakeFiles)
    inputs.property("jdk", jdk)
    inputs.property("architecture", System.getProperty("os.arch"))
    outputs.file(hostCmakeCache)
    commandLine("cmake", "-S", file("src/main/cpp"), "-B", hostJni.get().asFile,
        "-DCMAKE_BUILD_TYPE=Release", "-DJAVA_HOME=$jdk")
}
val buildHostJni by tasks.registering(Exec::class) {
    dependsOn(configureHostJni)
    // CMakeLists changes can alter build rules without changing CMakeCache.txt.
    inputs.files(hostCmakeFiles, hostCmakeCache)
    inputs.dir("src/main/cpp")
    inputs.files(fileTree("../../src") { include("**/*.cpp", "**/*.h", "**/*.hpp", "**/*.inc", "**/*.def") })
    outputs.file(hostLibrary)
    commandLine("cmake", "--build", hostJni.get().asFile, "--config", "Release",
        "--target", "madodra_android", "--parallel")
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
        versionCode = 90001
        versionName = "9.0.1"
        testInstrumentationRunner = "androidx.test.runner.AndroidJUnitRunner"
        ndk { abiFilters += listOf("arm64-v8a", "x86_64") }
        externalNativeBuild.cmake {
            arguments += "-DANDROID_STL=c++_shared"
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
    buildFeatures { buildConfig = true; aidl = true }
    sourceSets["main"].apply {
        aidl.srcDir("src/main/java")
        java.srcDir(schemaDir)
        jniLibs.srcDir(layout.buildDirectory.dir("generated/ortJni"))
        assets.srcDir(layout.buildDirectory.dir("generated/qnnAssets"))
        assets.srcDir(htpAssets)
    }
    packaging.jniLibs {
        // QNN and ggml dlopen their backends from nativeLibraryDir.
        useLegacyPackaging = true
        excludes += listOf("**/libQnnDsp*.so", "**/libQnnHtpV68*.so", "**/*Skel.so")
    }
    // Map only the selected detector and shared recognizer directly from the APK.
    androidResources { noCompress += "onnx" }
    testOptions.unitTests.all {
        it.dependsOn(buildHostJni)
        it.inputs.file(hostLibrary)
        it.systemProperty("java.library.path", hostJni.get().dir("lib").asFile.absolutePath)
        it.inputs.dir("src/main/assets/ocr_v6_small")
        it.inputs.dir("src/main/assets/ocr_5s")
        val qa = file(System.getenv("MADODRA_QA_DIR") ?: "../../qa")
        it.systemProperty("madodra.qa", qa.absolutePath)
        it.inputs.files(fileTree(qa) {
            include("s23u_story_half_translated_2026-12-30.png", "story_emiri_gasagasa_raw_2026-12-30.jpg")
        })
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
    implementation("com.microsoft.onnxruntime:onnxruntime-android-qnn:$ortVersion")
    implementation("com.qualcomm.qti:qnn-runtime:$qnnVersion")
    x86Ort("com.microsoft.onnxruntime:onnxruntime-android:$ortVersion@aar")
    hexagon("com.qualcomm.qti:qnn-runtime:$qnnVersion@aar")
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
