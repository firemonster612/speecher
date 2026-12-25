package app.speecher.android

/** Robolectric's stand-in for [SpeecherApplication]: a test decides when it starts. */
class TestSpeecherApplication : SpeecherApplication() {
    override fun onCreate() = Unit

    fun start() = super.onCreate()
}
