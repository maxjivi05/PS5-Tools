import java.awt.Image
import java.awt.image.BufferedImage
import java.io.ByteArrayOutputStream
import java.nio.ByteBuffer
import java.nio.ByteOrder
import javax.imageio.ImageIO
import javax.inject.Inject
import javax.xml.parsers.DocumentBuilderFactory
import org.gradle.api.file.SourceDirectorySet
import org.gradle.process.ExecOperations
import org.jetbrains.compose.desktop.application.dsl.TargetFormat
import org.jetbrains.kotlin.gradle.dsl.JvmTarget

plugins {
    alias(libs.plugins.kotlin.jvm)
    alias(libs.plugins.kotlin.compose)
    alias(libs.plugins.kotlin.serialization)
    alias(libs.plugins.compose.multiplatform)
}

val ps5tVersion: String by rootProject.extra
val jailbreakLimits: Map<String, Int> by rootProject.extra
val repoRoot: File = rootProject.file("..")
val appMain: File = rootProject.file("app/src/main")
val linuxBuild: File = repoRoot.resolve("build/linux")
val onWindows: Boolean = System.getProperty("os.name").startsWith("Windows")
val windowsFiles: File = repoRoot.resolve("build/windows/files")

abstract class ResourceTables : DefaultTask() {
    @get:InputFiles
    @get:PathSensitive(PathSensitivity.RELATIVE)
    abstract val values: ConfigurableFileCollection

    @get:InputFiles
    @get:PathSensitive(PathSensitivity.RELATIVE)
    abstract val drawables: ConfigurableFileCollection

    @get:Input
    abstract val version: Property<String>

    @get:Input
    abstract val limits: MapProperty<String, Int>

    @get:OutputDirectory
    abstract val output: DirectoryProperty

    private fun names(tag: String): List<String> = values.files.filter { it.isFile }.flatMap { file ->
        val nodes = DocumentBuilderFactory.newInstance().newDocumentBuilder().parse(file).getElementsByTagName(tag)
        (0 until nodes.length).map { nodes.item(it).attributes.getNamedItem("name").nodeValue }
    }.distinct().sorted()

    @TaskAction
    fun write() {
        val tables = listOf("string" to names("string"), "color" to names("color"), "drawable" to drawables.files.map { it.nameWithoutExtension }.sorted())
        val source = buildString {
            appendLine("@file:Suppress(\"ClassName\", \"ConstPropertyName\")\n\npackage dev.ps5tools.remote\n\nobject R {")
            tables.forEach { (table, names) ->
                appendLine("    object $table {")
                names.forEachIndexed { index, name -> appendLine("        const val $name = $index") }
                appendLine("    }")
            }
            appendLine("}\n\nobject ResourceNames {")
            tables.forEach { (table, names) -> appendLine("    val $table: List<String> = \"${names.joinToString(" ")}\".split(' ')") }
            appendLine("}\n\nobject BuildConfig {\n    const val VERSION_NAME = \"${version.get()}\"")
            limits.get().forEach { (name, value) -> appendLine("    const val $name = $value") }
            appendLine("}")
        }
        output.get().asFile.resolve("dev/ps5tools/remote/Resources.kt").apply { parentFile.mkdirs() }.writeText(source)
    }
}

abstract class NativeLibraries @Inject constructor(private val exec: ExecOperations) : DefaultTask() {
    @get:InputFiles
    @get:PathSensitive(PathSensitivity.RELATIVE)
    abstract val sources: ConfigurableFileCollection

    @get:Internal
    abstract val repo: DirectoryProperty

    @get:Internal
    abstract val work: DirectoryProperty

    @get:OutputDirectory
    abstract val output: DirectoryProperty

    @TaskAction
    fun build() {
        val h264 = work.get().dir("h264").asFile
        val native = work.get().dir("native").asFile
        val run = { args: List<String> -> exec.exec { commandLine(args) } }
        run(listOf(repo.file("tools/build_h264.sh").get().asFile.path, h264.path))
        run(listOf("cmake", "-S", repo.dir("android/desktop/src/main/cpp").get().asFile.path, "-B", native.path, "-DCMAKE_BUILD_TYPE=Release", "-DH264_DIR=$h264"))
        run(listOf("cmake", "--build", native.path, "--parallel"))
        val libraries = listOf(native.resolve("libps5tools_rp.so"), h264.resolve("lib/libavcodec.so.61"), h264.resolve("lib/libavutil.so.59"))
        libraries.forEach { run(listOf("strip", "--strip-unneeded", "-o", output.get().dir("linux-x64").asFile.apply { mkdirs() }.resolve(it.name).path, it.path)) }
    }
}

val resourceTables by tasks.registering(ResourceTables::class) {
    values.from(appMain.resolve("res/values/strings.xml"), appMain.resolve("res/values/colors.xml"), file("src/main/res/values/strings.xml"))
    drawables.from(fileTree(appMain.resolve("res/drawable")))
    version = ps5tVersion
    limits = jailbreakLimits
    output = layout.buildDirectory.dir("generated/tables")
}

val packResources by tasks.registering(Sync::class) {
    from(appMain.resolve("res")) {
        include("values/strings.xml", "values/colors.xml", "values-??/strings.xml", "drawable/*.xml")
        into("res")
    }
    from("src/main/res") { into("desktop") }
    from(repoRoot.resolve("dist/homebrew/PS5-Tools")) { into("payload") }
    from(repoRoot.resolve("VERSION")) {
        into("payload")
        rename { "version" }
    }
    from(repoRoot.resolve("art/icon0.png")) { rename { "icon.png" } }
    from(repoRoot.resolve("web/i18n")) { into("web") }
    into(layout.buildDirectory.dir("generated/resources"))
}

val nativeLibraries by tasks.registering(NativeLibraries::class) {
    sources.from(
        fileTree("src/main/cpp"),
        fileTree("src/test/cpp"),
        appMain.resolve("cpp/rp_core.cmake"),
        appMain.resolve("cpp/rp_jni.c"),
        fileTree(repoRoot.resolve("src/rp")),
        repoRoot.resolve("tools/build_h264.sh"),
    )
    repo = rootProject.layout.projectDirectory.dir("..")
    work = linuxBuild
    output = layout.buildDirectory.dir("native")
}

abstract class WindowsIcon : DefaultTask() {
    @get:InputFile
    @get:PathSensitive(PathSensitivity.NONE)
    abstract val picture: RegularFileProperty

    @get:OutputFile
    abstract val icon: RegularFileProperty

    @TaskAction
    fun write() {
        val source = ImageIO.read(picture.get().asFile)
        val images = listOf(16, 32, 48, 256).map { side ->
            val image = BufferedImage(side, side, BufferedImage.TYPE_INT_ARGB)
            image.createGraphics().apply { drawImage(source.getScaledInstance(side, side, Image.SCALE_SMOOTH), 0, 0, null) }.dispose()
            side to ByteArrayOutputStream().also { ImageIO.write(image, "png", it) }.toByteArray()
        }
        val out = ByteBuffer.allocate(6 + 16 * images.size + images.sumOf { it.second.size }).order(ByteOrder.LITTLE_ENDIAN)
        out.putShort(0).putShort(1).putShort(images.size.toShort())
        var offset = 6 + 16 * images.size
        images.forEach { (side, png) ->
            out.put(side.toByte()).put(side.toByte()).putShort(0).putShort(1).putShort(32).putInt(png.size).putInt(offset)
            offset += png.size
        }
        images.forEach { out.put(it.second) }
        icon.get().asFile.writeBytes(out.array())
    }
}

val windowsIcon by tasks.registering(WindowsIcon::class) {
    picture = repoRoot.resolve("art/icon0.png")
    icon = layout.buildDirectory.file("app-icon/icon.ico")
}

val appFiles by tasks.registering(Sync::class) {
    if (onWindows) from(windowsFiles) { into("windows-x64") } else from(nativeLibraries)
    from(repoRoot.resolve("tools/disc-fix")) {
        into("common/disc-fix")
        exclude("**/__pycache__", "blu-point/tools", "blu-point/vuln_test.py", "**/*.c", "**/*.ld", "**/Makefile", "**/*.sh")
        includeEmptyDirs = false
    }
    into(layout.buildDirectory.dir("app-files"))
}

val pictureTest by tasks.registering(Exec::class) {
    dependsOn(nativeLibraries)
    commandLine(linuxBuild.resolve("native/picture_test").path)
}

val netTest by tasks.registering(Exec::class) {
    dependsOn(nativeLibraries)
    commandLine(linuxBuild.resolve("native/net_test").path)
}

val sharedSources = listOf(
    "data/ConsoleProbe.kt",
    "data/ConsoleStore.kt",
    "data/Http.kt",
    "data/Installer.kt",
    "data/Jailbreak.kt",
    "data/JailbreakRun.kt",
    "data/Lan.kt",
    "data/LanScanner.kt",
    "data/Model.kt",
    "data/PayloadManager.kt",
    "data/Power.kt",
    "data/RemotePlay.kt",
    "data/Routes.kt",
    "data/Versions.kt",
    "play/ConsolePilot.kt",
    "play/NativeButton.kt",
    "play/Png.kt",
    "play/RpNative.kt",
    "play/ScreenMatch.kt",
    "play/YuvPicture.kt",
    "tailnet/NodeStatus.kt",
    "ui/AboutScreen.kt",
    "ui/ConsoleHome.kt",
    "ui/ConsoleRows.kt",
    "ui/HomeList.kt",
    "ui/HomeScreen.kt",
    "ui/LinkDialog.kt",
    "ui/Motion.kt",
    "ui/Theme.kt",
)

val sharedTests = listOf(
    "data/DiscoverTest.kt",
    "data/InstallerTest.kt",
    "data/JailbreakRunTest.kt",
    "data/JailbreakTest.kt",
    "data/LanTest.kt",
    "data/RemotePlayTest.kt",
    "data/RoutesTest.kt",
    "data/VersionsTest.kt",
    "play/Frames.kt",
    "play/ScreenMatchTest.kt",
    "ui/HomeListTest.kt",
    "ui/InstallProgressTest.kt",
)

fun SourceDirectorySet.share(root: File, files: List<String>) {
    val wanted = files.map(root::resolve).toSet()
    srcDir(root)
    include { it.isDirectory || !it.file.startsWith(root) || it.file in wanted }
}

kotlin {
    compilerOptions {
        jvmTarget = JvmTarget.JVM_17
        allWarningsAsErrors = true
    }
    sourceSets {
        main {
            kotlin.share(appMain.resolve("java/dev/ps5tools/remote"), sharedSources)
            kotlin.srcDir(resourceTables)
            resources.srcDir(packResources)
        }
        test {
            kotlin.share(rootProject.file("app/src/test/java/dev/ps5tools/remote"), sharedTests)
        }
    }
}

java {
    sourceCompatibility = JavaVersion.VERSION_17
    targetCompatibility = JavaVersion.VERSION_17
}

dependencies {
    implementation(if (onWindows) compose.desktop.windows_x64 else compose.desktop.linux_x64)
    implementation(compose.material3)
    implementation(libs.jetbrains.material.icons.core)
    implementation(libs.jetbrains.lifecycle.runtime.compose)
    implementation(libs.kotlinx.coroutines.swing)
    implementation(libs.kotlinx.serialization.json)
    testImplementation(libs.junit)
}

tasks.test {
    if (onWindows) environment("PATH", windowsFiles.path + ";" + System.getenv("PATH")) else dependsOn(pictureTest, netTest)
    systemProperty("java.library.path", (if (onWindows) windowsFiles else layout.buildDirectory.dir("native/linux-x64").get().asFile).path)
}

compose.desktop {
    application {
        mainClass = "dev.ps5tools.remote.desktop.MainKt"
        jvmArgs("-Djava.library.path=\$APPDIR/resources", "-Xmx512m")
        nativeDistributions {
            packageName = "ps5-tools-remote"
            packageVersion = ps5tVersion
            appResourcesRootDir = layout.buildDirectory.dir("app-files")
            modules("jdk.unsupported")
            if (onWindows) {
                packageName = "PS5-Tools Remote"
                targetFormats(TargetFormat.Msi)
                vendor = "PS5-Tools"
                description = "PS5-Tools Remote"
                windows {
                    iconFile = layout.buildDirectory.file("app-icon/icon.ico")
                    menu = true
                    shortcut = true
                    perUserInstall = true
                    dirChooser = true
                    upgradeUuid = "6f0b8f39-3f0e-4c55-9a53-0f6a1c5d7e21"
                }
            }
        }
    }
}

tasks.matching { it.name == "prepareAppResources" }.configureEach { dependsOn(appFiles) }
tasks.matching { it.name in listOf("createDistributable", "packageMsi") }.configureEach { dependsOn(windowsIcon) }
