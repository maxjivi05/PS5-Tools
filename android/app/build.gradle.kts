plugins {
    alias(libs.plugins.android.application)
    alias(libs.plugins.kotlin.android)
    alias(libs.plugins.kotlin.compose)
    alias(libs.plugins.kotlin.serialization)
}

val payloadSource = rootProject.file("../dist/homebrew/PS5-Tools")
val payloadAssets = layout.buildDirectory.dir("generated/payload")

val bundlePayload by tasks.registering(Sync::class) {
    from(payloadSource) { into("payload") }
    from(rootProject.file("../VERSION")) {
        into("payload")
        rename { "version" }
    }
    into(payloadAssets)
}

tasks.named("preBuild") { dependsOn(bundlePayload) }

gradle.taskGraph.whenReady {
    val packaging = allTasks.any { t -> listOf("assemble", "install", "bundleDebug", "bundleRelease").any { t.name.startsWith(it) } }
    if (packaging && !payloadSource.resolve("eboot.elf").isFile) {
        throw GradleException("dist/homebrew/PS5-Tools/eboot.elf is missing: run make homebrew first")
    }
}

val webClientId: String = providers.environmentVariable("GDRIVE_WEB_CLIENT_ID").orNull
    ?: providers.gradleProperty("GDRIVE_WEB_CLIENT_ID").orNull
    ?: rootProject.file("../oauth.mk").takeIf { it.isFile }?.readLines()
        ?.firstNotNullOfOrNull { Regex("""^\s*GDRIVE_WEB_CLIENT_ID\s*[:?]?=\s*(\S+)""").find(it)?.groupValues?.get(1) }
    ?: ""

val jailbreakRanges = Regex("""\{"id": "\w+".*"min": ([\d.]+), "max": ([\d.]+)(.*)""").findAll(rootProject.file("../tools/gen_launcher.py").readText())
    .map { Triple(it.groupValues[1].toBigDecimal().movePointRight(2).toInt(), it.groupValues[2].toBigDecimal().movePointRight(2).toInt(), "experimental" in it.groupValues[3]) }
    .toList()

val ps5tVersion = rootProject.file("../VERSION").readText().trim()
val ps5tVersionCode = ps5tVersion.split(".").map { it.toInt() }.let { (a, b, c) -> a * 10000 + b * 100 + c }

android {
    namespace = "dev.ps5tools.remote"
    compileSdk = 36
    ndkVersion = "27.3.13750724"

    defaultConfig {
        applicationId = "dev.ps5tools.remote"
        minSdk = 26
        targetSdk = 35
        versionCode = ps5tVersionCode
        versionName = ps5tVersion
        buildConfigField("String", "GDRIVE_WEB_CLIENT_ID", "\"$webClientId\"")
        jailbreakRanges.filterNot { it.third }.let { stable ->
            buildConfigField("int", "JAILBREAK_MIN", stable.minOf { it.first }.toString())
            buildConfigField("int", "JAILBREAK_MAX", stable.maxOf { it.second }.toString())
        }
        buildConfigField("int", "JAILBREAK_KNOWN_MAX", jailbreakRanges.maxOf { it.second }.toString())
        ndk {
            abiFilters += listOf("arm64-v8a", "x86_64")
        }
        externalNativeBuild {
            cmake {
                arguments += listOf("-DANDROID_STL=c++_static")
            }
        }
    }

    buildTypes {
        release {
            isMinifyEnabled = false
        }
    }

    externalNativeBuild {
        cmake {
            path = file("src/main/cpp/CMakeLists.txt")
            version = "3.22.1"
        }
    }

    compileOptions {
        sourceCompatibility = JavaVersion.VERSION_17
        targetCompatibility = JavaVersion.VERSION_17
    }

    kotlinOptions {
        jvmTarget = "17"
        allWarningsAsErrors = true
    }

    sourceSets {
        getByName("main") {
            assets.srcDir(payloadAssets)
        }
    }

    buildFeatures {
        compose = true
        buildConfig = true
    }

    packaging {
        jniLibs {
            useLegacyPackaging = false
        }
    }
}

dependencies {
    implementation(libs.androidx.core.ktx)
    implementation(libs.androidx.activity.compose)
    implementation(libs.androidx.lifecycle.runtime.compose)
    implementation(libs.androidx.lifecycle.viewmodel.compose)
    implementation(libs.androidx.navigation.compose)
    implementation(libs.androidx.datastore.preferences)
    implementation(libs.androidx.browser)
    implementation(platform(libs.androidx.compose.bom))
    implementation(libs.androidx.compose.ui)
    implementation(libs.androidx.compose.foundation)
    implementation(libs.androidx.compose.material3)
    implementation(libs.androidx.compose.material.icons.core)
    implementation(libs.kotlinx.coroutines.android)
    implementation(libs.kotlinx.serialization.json)
    implementation(libs.play.services.auth)
    testImplementation(libs.junit)
}
