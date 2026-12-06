plugins {
    alias(libs.plugins.android.application)
    alias(libs.plugins.kotlin.compose)
}

val bionicRuntime = providers.gradleProperty("gow3Bionic").orNull == "true"
val bionicUboTest = providers.gradleProperty("gow3BionicUboTest").orNull == "true"
val thorIndependent = providers.gradleProperty("thorIndependent").orNull == "true"
val thorNativeStability = providers.gradleProperty("thorNativeStability").orNull == "true"
val thorCommit = providers.gradleProperty("thorCommit").orNull ?: "local-unversioned"
require(thorCommit.matches(Regex("[a-zA-Z0-9-]{7,64}"))) { "Invalid Thor commit identifier" }
require(!thorIndependent || (bionicRuntime && bionicUboTest)) { "Thor requires the native UB2 runtime" }
require(!thorNativeStability || thorIndependent) { "The stability candidate requires Thor Independent" }

android {
    namespace = "com.gow3.android"
    compileSdk {
        version = release(37)
    }

    defaultConfig {
        applicationId = "com.gow3.android"
        minSdk = 28
        targetSdk = 28
        versionCode = 2010800
        versionName = "2.1.8"
        manifestPlaceholders["appLabel"] = "@string/app_name"
        manifestPlaceholders["appIcon"] = "@drawable/icon"
        if (bionicRuntime) {
            applicationId = "com.gow3.android.bionic"
            minSdk = 30
            versionCode = 2010801
            versionName = "2.1.8-bionic"
            manifestPlaceholders["appLabel"] = "God of War III — Daedalus Fork"
            if (bionicUboTest) {
                applicationId = "com.gow3.android.bionic.ub2"
                versionCode = 2010843
                versionName = "3.0.0 - Bionic"
                manifestPlaceholders["appLabel"] = "God of War III — Daedalus Fork"
            }
        }

        testInstrumentationRunner = "androidx.test.runner.AndroidJUnitRunner"
        buildConfigField("boolean", "BIONIC_RUNTIME", bionicRuntime.toString())
        buildConfigField("boolean", "NATIVE_AOT", (bionicRuntime && bionicUboTest).toString())
        buildConfigField("boolean", "THOR_INDEPENDENT", thorIndependent.toString())
        buildConfigField("boolean", "THOR_NATIVE_STABILITY", thorNativeStability.toString())
        buildConfigField("String", "THOR_COMMIT", "\"$thorCommit\"")
        if (thorIndependent) {
            applicationId = "com.thor.gow3.android"
            manifestPlaceholders["appIcon"] = "@drawable/ic_thor"
            versionCode = if (thorNativeStability) 40003 else 40002
            versionName = if (thorNativeStability) "0.4.0-alpha03" else "0.4.0-alpha02"
            manifestPlaceholders["appLabel"] = "Thor — Performance Edition"
        }
    }

    buildTypes {
        release {
            optimization {
                enable = false
            }
        }
    }
    splits {
        abi {
            isEnable = true
            reset()
            include("arm64-v8a")
            isUniversalApk = false
        }
    }
    compileOptions {
        sourceCompatibility = JavaVersion.VERSION_11
        targetCompatibility = JavaVersion.VERSION_11
    }
    lint {
        // targetSdk 28 是本移植的硬性运行约束（Android 不变量）；它是
        // 侧载的游戏 APK，而非 Play Store 提交。
        disable += "ExpiredTargetSdkVersion"
    }
    buildFeatures {
        compose = true
        buildConfig = true
    }
    packaging {
        jniLibs {
            useLegacyPackaging = true
        }
    }
    sourceSets {
        getByName("main") {
            jniLibs.srcDir("../../tools/android/bridges")
            if (bionicRuntime) jniLibs.srcDir("../../out/bionic/apk-jni")
        }
        getByName("debug") {
            assets.srcDir("../../out/android-debug/assets")
        }
        getByName("release") {
            assets.srcDir("../../out/android-release/assets")
        }
    }
}

// 调试运行时 payload 不是源文件：它由仓库工具生成。
// 在任何 debug 构建之前（幂等地）暂存它，以便 Android Studio 一键构建携带
// 匹配的无游戏运行时，与 tools/android/debug/build_debug_apk.sh 的做法一致。
val stageDebugRuntime by tasks.registering(Exec::class) {
    workingDir = rootProject.projectDir.parentFile
    commandLine("bash", "tools/android/debug/stage_debug_runtime.sh")
    // 没有可靠的 up-to-date 输入：总是重新执行（运行时缓存新鲜时很快）。
    outputs.upToDateWhen { false }
}
tasks.matching { it.name == "preDebugBuild" }.configureEach {
    dependsOn(stageDebugRuntime)
}

dependencies {
    implementation(platform(libs.androidx.compose.bom))
    implementation(libs.androidx.activity.compose)
    implementation(libs.androidx.compose.material3)
    implementation(libs.androidx.compose.ui)
    implementation(libs.androidx.compose.ui.graphics)
    implementation(libs.androidx.compose.ui.tooling.preview)
    implementation(libs.androidx.core.ktx)
    implementation(libs.androidx.lifecycle.runtime.ktx)
    testImplementation(libs.junit)
    androidTestImplementation(platform(libs.androidx.compose.bom))
    androidTestImplementation(libs.androidx.compose.ui.test.junit4)
    androidTestImplementation(libs.androidx.espresso.core)
    androidTestImplementation(libs.androidx.junit)
    debugImplementation(libs.androidx.compose.ui.test.manifest)
    debugImplementation(libs.androidx.compose.ui.tooling)

}
