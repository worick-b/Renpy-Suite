plugins {
    id 'com.android.application'
}

android {
    namespace 'com.worickb.renpysuite'
    compileSdk 34

    defaultConfig {
        applicationId 'com.worickb.renpysuite'
        minSdk 29
        targetSdk 34
        versionCode 1
        versionName '1.0'
        ndk {
            abiFilters 'arm64-v8a', 'armeabi-v7a'
        }
        externalNativeBuild {
            cmake {
                cppFlags '-std=c++17 -O3 -fexceptions -frtti'
            }
        }
    }

    packaging {
        jniLibs {
            useLegacyPackaging true
        }
    }

    externalNativeBuild {
        cmake {
            path file('src/main/cpp/CMakeLists.txt')
        }
    }

    compileOptions {
        sourceCompatibility JavaVersion.VERSION_17
        targetCompatibility JavaVersion.VERSION_17
    }
}
