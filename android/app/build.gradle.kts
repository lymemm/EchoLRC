plugins {
    id("com.android.application")
}

android {
    namespace = "com.lymemm.echolrc"
    compileSdk = 37
    buildToolsVersion = "36.0.0"

    defaultConfig {
        applicationId = "com.lymemm.echolrc"
        minSdk = 26
        targetSdk = 36
        versionCode = 15
        versionName = "0.6.5.1"
        ndk {
            abiFilters += listOf("arm64-v8a")
        }
    }

    compileOptions {
        sourceCompatibility = JavaVersion.VERSION_17
        targetCompatibility = JavaVersion.VERSION_17
    }

    // 正式版签名：密钥库路径与口令由仓库外的 Gradle 属性 / 环境变量提供，不提交到仓库。
    //   环境变量：ECHOLRC_RELEASE_STORE_FILE、ECHOLRC_RELEASE_STORE_PASSWORD、ECHOLRC_RELEASE_KEY_ALIAS、ECHOLRC_RELEASE_KEY_PASSWORD
    //   或命令行 -PecholrcReleaseStoreFile=... 等（详见 docs/ANDROID_BUILD.md）
    val releaseStoreFile = (findProperty("echolrcReleaseStoreFile") as String?) ?: System.getenv("ECHOLRC_RELEASE_STORE_FILE")
    val releaseStorePassword = (findProperty("echolrcReleaseStorePassword") as String?) ?: System.getenv("ECHOLRC_RELEASE_STORE_PASSWORD")
    val releaseKeyAlias = (findProperty("echolrcReleaseKeyAlias") as String?) ?: System.getenv("ECHOLRC_RELEASE_KEY_ALIAS") ?: "echolrc"
    val releaseKeyPassword = (findProperty("echolrcReleaseKeyPassword") as String?) ?: System.getenv("ECHOLRC_RELEASE_KEY_PASSWORD")

    signingConfigs {
        if (!releaseStoreFile.isNullOrBlank() && !releaseStorePassword.isNullOrBlank()) {
            create("release") {
                storeFile = file(releaseStoreFile)
                storePassword = releaseStorePassword
                keyAlias = releaseKeyAlias
                keyPassword = releaseKeyPassword ?: releaseStorePassword
                enableV1Signing = true
                enableV2Signing = true
                enableV3Signing = true
            }
        }
    }

    buildTypes {
        release {
            isMinifyEnabled = false
            isDebuggable = false
            isJniDebuggable = false
            isPseudoLocalesEnabled = false
            // 正式版必须使用正式签名；绝不回退 debug 签名。缺少发布签名时 release 任务在下方的 taskGraph 检查中直接失败。
            signingConfig = signingConfigs.findByName("release")
            ndk {
                // 正式包去掉调试符号，减小 APK 体积（JNI 源码调试请使用 debug 构建）
                debugSymbolLevel = "NONE"
            }
        }
        debug {
            isDebuggable = true
        }
    }

    // 直接使用 CMake 构建好的 JNI 库和预编译 FFmpeg（见 docs/ANDROID_BUILD.md）
    sourceSets {
        getByName("main") {
            jniLibs.srcDirs("src/main/jniLibs")
            // v0.6.4：根目录 model-manifest 是内置模型的单一事实源，作为 assets 根合并（ModelStore 读 builtin-model.json）。
            assets.srcDirs("src/main/assets", "../../model-manifest")
        }
    }

    packaging {
        jniLibs {
            useLegacyPackaging = true
            pickFirsts += listOf("lib/**/libc++_shared.so")
        }
    }

    androidResources {
        // 音频与模型通过 SAF 选择，应用不申请网络权限
        noCompress += listOf("bin", "gguf")
    }
}

dependencies {
    implementation("androidx.appcompat:appcompat:1.8.0")
    implementation("com.google.android.material:material:1.14.0")
    implementation("androidx.core:core:1.19.1")
    implementation("androidx.activity:activity:1.12.4")
    implementation("androidx.documentfile:documentfile:1.0.1")
}

// 正式版发布守卫：只要执行 release 相关任务（assembleRelease / bundleRelease 等）而缺少正式签名配置，即失败退出，避免产出未签名或 debug 签名的“正式包”。
gradle.taskGraph.whenReady {
    val needsRelease = allTasks.any { it.name.contains("Release") && (it.name.startsWith("assemble") || it.name.startsWith("bundle") || it.name.startsWith("package") || it.name.startsWith("validateSigning")) }
    val hasReleaseSigning = !((findProperty("echolrcReleaseStoreFile") as String?) ?: System.getenv("ECHOLRC_RELEASE_STORE_FILE")).isNullOrBlank() &&
            !((findProperty("echolrcReleaseStorePassword") as String?) ?: System.getenv("ECHOLRC_RELEASE_STORE_PASSWORD")).isNullOrBlank()
    if (needsRelease && !hasReleaseSigning) {
        throw GradleException("正式版构建缺少发布签名：请设置 ECHOLRC_RELEASE_STORE_FILE / ECHOLRC_RELEASE_STORE_PASSWORD / ECHOLRC_RELEASE_KEY_ALIAS / ECHOLRC_RELEASE_KEY_PASSWORD（或 -PecholrcReleaseStoreFile=... 等），详见 docs/ANDROID_BUILD.md")
    }
}
