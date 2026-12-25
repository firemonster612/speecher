plugins {
    alias(libs.plugins.android.application)
    alias(libs.plugins.kotlin.compose)
    alias(libs.plugins.kotlin.serialization)
    alias(libs.plugins.ktfmt)
}

android {
    namespace = "app.speecher.android"
    compileSdk { version = release(37) { minorApiLevel = 2 } }

    defaultConfig {
        applicationId = "app.speecher.android"
        minSdk = 31
        targetSdk = 37
        versionCode = 20
        versionName = "0.2.0"
    }

    buildFeatures {
        compose = true
        buildConfig = true
    }

    packaging { resources { excludes += "META-INF/{LICENSE.md,NOTICE.md,versions/**}" } }

    // The release key lives outside the repo; see docs/android/releasing.md.
    val releaseKey = file("${System.getProperty("user.home")}/.config/speecher-android/release.jks")
    signingConfigs {
        if (releaseKey.exists()) {
            create("release") {
                storeFile = releaseKey
                storePassword = releaseKey.resolveSibling("release.password").readText()
                keyAlias = "speecher"
                keyPassword = storePassword
            }
        }
    }

    buildTypes {
        // Debug builds can point speech at a local fake server for emulator tests:
        // ./gradlew assembleDebug -PfakeSpeech=http://10.0.2.2:8765
        debug {
            buildConfigField(
                "String",
                "FAKE_SPEECH_BASE",
                "\"${providers.gradleProperty("fakeSpeech").getOrElse("")}\"",
            )
        }
        release {
            buildConfigField("String", "FAKE_SPEECH_BASE", "\"\"")
            isMinifyEnabled = true
            isShrinkResources = true
            proguardFiles(getDefaultProguardFile("proguard-android-optimize.txt"), "rules.pro")
            signingConfig = signingConfigs.findByName("release")
        }
    }
    sourceSets.named("main") { res.directories.add("src/engine/res") }

    // Robolectric reads the merged manifest (SDK level, the Compose test activity) from here. Its
    // Android 17 runtime reaches into the JDK's file descriptors, which Java 21 only allows when
    // exported.
    testOptions {
        unitTests.isIncludeAndroidResources = true
        unitTests.all {
            it.jvmArgs("--add-exports=java.base/jdk.internal.access=ALL-UNNAMED")
            // RandomDictationTest reads these, so another number of runs is another test.
            listOf("SPEECHER_DICTATION_RUNS", "SPEECHER_DICTATION_SEED").forEach { name ->
                it.inputs.property(name, providers.environmentVariable(name).orElse(""))
            }
        }
    }

    lint {
        warningsAsErrors = true
        abortOnError = true
        // lint.xml carries the only exemption, scoped to BouncyCastle's bctls jar: its bytecode
        // trips TrustAllX509TrustManager (a false positive; our TLS code validates properly).
        // Every other check stays strict. See AGENTS.md.
        lintConfig = file("lint.xml")
    }
}

kotlin {
    jvmToolchain(21)
    compilerOptions { allWarningsAsErrors = true }
}

ktfmt { kotlinLangStyle() }

dependencies {
    implementation(project(":protocol"))
    implementation(platform(libs.compose.bom))
    implementation(libs.activity.compose)
    implementation(libs.compose.ui)
    implementation(libs.compose.material3)
    implementation(libs.compose.ui.tooling.preview)
    debugImplementation(libs.compose.ui.tooling)
    implementation(libs.browser)
    implementation(libs.okhttp)
    implementation(libs.okhttp.brotli)
    implementation(libs.lifecycle)
    implementation(libs.lifecycle.compose)
    implementation(libs.savedstate)
    implementation(libs.navigation3.ui)
    implementation(libs.serialization.json)
    implementation(libs.code.scanner)
    // The scanner alone brings a Fragment older than 1.3, which mishandles activity results.
    implementation(libs.fragment)
    testImplementation(libs.junit4)
    testImplementation(libs.mockwebserver)
    testImplementation(libs.robolectric)
    testImplementation(platform(libs.compose.bom))
    testImplementation(libs.compose.ui.test.junit4)
    // Compose's test rule brings Espresso 3.5, which calls an InputManager method Android 17
    // removed.
    testImplementation(libs.espresso.core)
    debugImplementation(libs.compose.ui.test.manifest)
}
