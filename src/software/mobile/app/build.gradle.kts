plugins {
    alias(libs.plugins.android.application)
    // Kotlin jest wbudowany w AGP 9, więc bez org.jetbrains.kotlin.android.
    alias(libs.plugins.kotlin.compose)
}

android {
    namespace = "com.foxsky.janus"
    compileSdk {
        version = release(37)
    }

    defaultConfig {
        applicationId = "com.foxsky.janus"
        // Od Androida 12 (API 31) BLE ma własne uprawnienia (BLUETOOTH_SCAN,
        // BLUETOOTH_CONNECT) i nie wymaga uprawnienia do lokalizacji.
        minSdk = 31
        targetSdk = 37
        versionCode = 1
        versionName = "1.0"

        testInstrumentationRunner = "androidx.test.runner.AndroidJUnitRunner"
    }

    buildTypes {
        release {
            optimization {
                enable = false
            }
        }
    }
    compileOptions {
        sourceCompatibility = JavaVersion.VERSION_11
        targetCompatibility = JavaVersion.VERSION_11
    }
    buildFeatures {
        compose = true
    }
}

dependencies {
    implementation(libs.androidx.core.ktx)
    implementation(libs.androidx.activity.compose)
    implementation(libs.androidx.compose.ui)
    implementation(libs.androidx.compose.ui.tooling.preview)
    implementation(libs.androidx.compose.material3)
    debugImplementation(libs.androidx.compose.ui.tooling)
    // session/ i transport/: funkcje suspend, Mutex, delay.
    implementation(libs.kotlinx.coroutines.core)
    // transport/BleTransport: BLE na korutynach zamiast callbacków BluetoothGatt.
    implementation(libs.kable)
    // ui/add: skan QR naklejki bez uprawnienia do aparatu.
    implementation(libs.play.services.code.scanner)
    // ui/qr: rysowanie kodów QR (klucz telefonu, zaproszenie). Sam koder, bez części Androida.
    implementation(libs.zxing.core)

    testImplementation(libs.junit)
    androidTestImplementation(libs.androidx.espresso.core)
    androidTestImplementation(libs.androidx.junit)
}
