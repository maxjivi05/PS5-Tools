package dev.ps5tools.remote.desktop

import androidx.compose.ui.res.vector
import androidx.compose.ui.unit.Density
import dev.ps5tools.remote.R
import dev.ps5tools.remote.ResourceNames
import java.io.InputStream
import org.junit.Assert.assertEquals
import org.junit.Assert.assertTrue
import org.junit.Test

class ResourcesTest {
    private val languages = listOf("de", "es", "fr", "ja")

    private fun entries(folder: String, language: String?): Map<String, String> {
        val input: InputStream = Resources.open("$folder/values${language?.let { "-$it" }.orEmpty()}/strings.xml")
        return input.use(Texts::entries)
    }

    @Test
    fun undoesAndroidEscapes() {
        assertEquals("Couldn't\nfinish \"it\" é", Texts.plain("""  Couldn\'t\nfinish \"it\" é """))
    }

    @Test
    fun everyLanguageHasEveryDesktopText() {
        val fixed = Regex("^(credit|author|lic)_")
        val english = entries("desktop", null).keys.filterNot { fixed.containsMatchIn(it) }.toSet()
        languages.forEach { assertEquals(it, english, entries("desktop", it).keys) }
    }

    @Test
    fun placeholdersMatchInEveryLanguage() {
        val holder = Regex("""%\d\$[sd]""")
        for (folder in listOf("res", "desktop")) {
            val english = entries(folder, null)
            for (language in languages) entries(folder, language).forEach { (name, text) ->
                assertEquals("$language $name", holder.findAll(english.getValue(name)).map { it.value }.toSet(), holder.findAll(text).map { it.value }.toSet())
            }
        }
    }

    @Test
    fun desktopWordingWinsAndMissingTextsFallBack() {
        val german = Texts("de", Resources::find)
        assertEquals(entries("desktop", "de")["lan_no_wifi"], german["lan_no_wifi"])
        assertEquals(entries("res", "de")["jailbreak_running"], german["jailbreak_running"])
        assertEquals("PS5-Tools Remote", Texts("xx", Resources::find)["app_name"])
    }

    @Test
    fun namesFollowTheirNumbers() {
        assertEquals("app_name", ResourceNames.string[R.string.app_name])
        assertEquals(0xFF0A0B0D, Resources.color(R.color.launcher_background))
        assertTrue(DesktopCredits.all.all { Resources.text(it.name).isNotEmpty() })
    }

    @Test
    fun everyIconLoads() {
        ResourceNames.drawable.forEachIndexed { id, name -> assertTrue(name, vector(id, Density(1f)).defaultWidth.value > 0f) }
    }
}
