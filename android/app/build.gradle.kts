plugins { id("com.android.application") }

android {
    namespace = "ch.plum.mewgenics"
    compileSdk = 35
    ndkVersion = "27.3.13750724"   // the NDK tools/build_android_so.sh uses
    buildToolsVersion = "35.0.0"
    defaultConfig {
        // Own id, so that it installs next to the original port. MEW_APP_ID picks another one;
        // the namespace (Java package, JNI names) stays as in the original.
        applicationId = System.getenv("MEW_APP_ID")?.ifEmpty { null } ?: "io.github.ysosrsss.mewgenics"
        minSdk = 29
        targetSdk = 35
        versionCode = 17
        versionName = "0.4.2-test1"
        ndk { abiFilters += "arm64-v8a" }
        val libMain = file("src/main/jniLibs/arm64-v8a/libmain.so")
        val isLazy = System.getenv("MEW_LAZY_JIT") == "1" ||
            (System.getenv("MEW_LAZY_JIT") != "0" && libMain.exists() && libMain.length() < 30_000_000L)
        buildConfigField("boolean", "LAZY_JIT", isLazy.toString())
        // the menu translates the game again when the format of the translated code changes
        val cacheRs = file("../../jit/src/cache.rs").readText()
        buildConfigField("int", "JIT_CACHE", Regex("CACHE_VERSION: u32 = (\\d+)").find(cacheRs)!!.groupValues[1])
    }
    buildFeatures { buildConfig = true }
    // libmain.so (runtime + lifted game code) and libSDL3.so are prebuilt with the NDK from the
    // player's own Mewgenics.exe by tools/build.sh (tools/build_android_so.sh).
    packaging { jniLibs { useLegacyPackaging = true } }
    // Release signing: your own key via MEW_KEYSTORE (+ _PASSWORD, MEW_KEY_ALIAS, MEW_KEY_PASSWORD),
    // otherwise the SDK debug key, which is fine for sideloading.
    val ks = System.getenv("MEW_KEYSTORE")
    signingConfigs {
        if (ks != null) create("own") {
            storeFile = file(ks)
            storePassword = System.getenv("MEW_KEYSTORE_PASSWORD")
            keyAlias = System.getenv("MEW_KEY_ALIAS")
            keyPassword = System.getenv("MEW_KEY_PASSWORD")
        }
    }
    buildTypes {
        getByName("debug") { isDebuggable = true }
        getByName("release") {
            isMinifyEnabled = false
            signingConfig = signingConfigs.getByName(if (ks != null) "own" else "debug")
        }
    }
    compileOptions {
        sourceCompatibility = JavaVersion.VERSION_17
        targetCompatibility = JavaVersion.VERSION_17
    }
}
