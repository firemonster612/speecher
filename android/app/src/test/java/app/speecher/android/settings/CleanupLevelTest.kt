package app.speecher.android.settings

import app.speecher.protocol.CleanupStrength
import app.speecher.protocol.WritingProfile
import app.speecher.protocol.WritingProfileSettings
import org.junit.Assert.assertEquals
import org.junit.Test

/** The desktop's followDefaultCleanupLevel and editWritingProfile. */
class CleanupLevelTest {
    private val switches = mapOf("fillers" to false, "custom_rule_mine" to true)
    private val mine = mapOf("custom_rule_mine" to true)
    private val settings =
        SpeecherSettings(
            writingProfiles =
                SpeecherSettings().writingProfiles +
                    mapOf(
                        WritingProfile.Work to WritingProfileSettings(rules = switches),
                        WritingProfile.Email to
                            WritingProfileSettings(CleanupStrength.Balanced, rules = switches),
                    ),
        )

    private fun SpeecherSettings.rules(profile: WritingProfile) =
        writingProfiles.getValue(profile).rules

    @Test
    fun `changing the default drops the built-in switches of the profiles that follow it`() {
        val high = settings.withCleanupLevel(CleanupStrength.StrongPolish)
        assertEquals(
            listOf(CleanupStrength.StrongPolish to mine, CleanupStrength.Balanced to switches),
            listOf(WritingProfile.Work, WritingProfile.Email).map {
                high.cleanupLevel(it) to high.rules(it)
            },
        )
        assertEquals(settings, settings.withCleanupLevel(CleanupStrength.Balanced))
    }

    @Test
    fun `a profile's own level drops its built-in switches only when its level changes`() {
        val same = settings.withProfileCleanupLevel(WritingProfile.Email, null)
        assertEquals(
            WritingProfileSettings(rules = switches),
            same.writingProfiles[WritingProfile.Email],
        )
        val none = settings.withProfileCleanupLevel(WritingProfile.Work, CleanupStrength.None)
        assertEquals(
            WritingProfileSettings(CleanupStrength.None, rules = mine),
            none.writingProfiles[WritingProfile.Work],
        )
    }
}
