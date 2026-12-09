plugins {
    id("com.android.application")
}

android {
    namespace = "com.apacheos.link"
    compileSdk = 36

    defaultConfig {
        applicationId = "com.apacheos.link"
        minSdk = 31
        targetSdk = 36
        versionCode = 1
        versionName = "0.1"
    }

    buildTypes {
        release {
            isMinifyEnabled = false
            signingConfig = signingConfigs.getByName("debug")
        }
    }

    compileOptions {
        sourceCompatibility = JavaVersion.VERSION_17
        targetCompatibility = JavaVersion.VERSION_17
    }
}
