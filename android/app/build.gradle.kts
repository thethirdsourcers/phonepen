import java.util.Properties

plugins { id("com.android.application") version "9.5.0" }

val release = rootProject.file("../VERSION").readText().trim()
// The upload key for Google Play and the public APK, not in git: storeFile, password (one for both), keyAlias
val key = rootProject.file("keystore.properties").takeIf { it.exists() }?.let { f -> Properties().apply { f.inputStream().use(::load) } }


android {
    namespace = "com.phonepen"
    compileSdk = 37
    defaultConfig {
        applicationId = "com.thethirdsourcers.phonepen"
        minSdk = 30
        targetSdk = 36 // 37 blocks Wi-Fi access to the Mac until ACCESS_LOCAL_NETWORK is requested at runtime
        versionCode = release.split(".").fold(0) { n, part -> n * 100 + part.toInt() } // 1.2.3 is 10203
        versionName = release
    }
    if (key != null) {
        signingConfigs.create("upload") {
            storeFile = file(key.getProperty("storeFile"))
            storePassword = key.getProperty("password")
            keyAlias = key.getProperty("keyAlias")
            keyPassword = key.getProperty("password")
        }
        buildTypes.getByName("release").signingConfig = signingConfigs.getByName("upload")
    }
}

dependencies {
    implementation("com.google.zxing:core:3.6.0") // reads the QR code, offline; Android has no reader of its own
}
