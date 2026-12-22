package dev.ps5tools.remote.desktop

import dev.ps5tools.remote.ResourceNames
import java.io.FileNotFoundException
import java.io.InputStream
import java.util.Locale
import javax.xml.parsers.DocumentBuilderFactory
import org.w3c.dom.Element

class Texts(private val language: String, private val open: (String) -> InputStream?) {
    private val values: Map<String, String> = FOLDERS.map { read("$it/values") + read("$it/values-$language") }.fold(emptyMap()) { all, next -> all + next }

    operator fun get(name: String): String = values.getValue(name)

    private fun read(folder: String): Map<String, String> = open("$folder/strings.xml")?.use(::entries).orEmpty()

    companion object {
        private val FOLDERS = listOf("res", "desktop")
        private val ESCAPE = Regex("""\\(u[0-9a-fA-F]{4}|.)""")

        fun entries(input: InputStream, tag: String = "string"): Map<String, String> {
            val nodes = DocumentBuilderFactory.newInstance().newDocumentBuilder().parse(input).getElementsByTagName(tag)
            return (0 until nodes.length).map { nodes.item(it) as Element }.associate { it.getAttribute("name") to plain(it.textContent) }
        }

        fun plain(raw: String): String = ESCAPE.replace(raw.trim()) { found ->
            val code = found.groupValues[1]
            when {
                code.length == 5 -> code.drop(1).toInt(16).toChar().toString()
                code == "n" -> "\n"
                code == "t" -> "\t"
                else -> code
            }
        }
    }
}

object Resources {
    private val texts by lazy { Texts(Locale.getDefault().language, ::find) }
    private val colors by lazy { open("res/values/colors.xml").use { Texts.entries(it, "color") } }

    fun find(path: String): InputStream? = Resources::class.java.getResourceAsStream("/$path")

    fun open(path: String): InputStream = find(path) ?: throw FileNotFoundException(path)

    fun text(id: Int, vararg args: Any): String = texts[ResourceNames.string[id]].let { if (args.isEmpty()) it else String.format(Locale.getDefault(), it, *args) }

    fun color(id: Int): Long = colors.getValue(ResourceNames.color[id]).removePrefix("#").toLong(16)

    fun drawable(id: Int): String {
        val path = "drawable/${ResourceNames.drawable[id]}.xml"
        val text = (find("desktop/$path") ?: open("res/$path")).use { it.readBytes() }.decodeToString()
        return text.replace("@android:color/white", "#FFFFFFFF")
    }
}
