package app.speecher.android

import android.app.Application
import android.content.Context
import app.speecher.android.history.HistoryStore
import app.speecher.android.history.TranscribeSaved
import java.util.concurrent.Executors
import okhttp3.OkHttpClient
import okhttp3.brotli.BrotliInterceptor

// The HTTP client and worker pool every feature shares.

// Brotli lets the OAuth requests advertise the same compressions Claude Code's Axios client does
// (br included) and still decode the reply, so the sign-in traffic looks native to Cloudflare.
val sharedHttp = OkHttpClient.Builder().addInterceptor(BrotliInterceptor).build()
val sharedExecutor = Executors.newCachedThreadPool()

/** Holds what the process has one of, which goes on while screens and services come and go. */
open class SpeecherApplication : Application() {
    val history by lazy { HistoryStore(this) }
    val transcribeSaved by lazy { TranscribeSaved(this, history) }

    override fun onCreate() {
        super.onCreate()
        // Retention starts with the process, which may be here for the dictation button alone.
        history
    }
}

/** The process's [SpeecherApplication]. */
val Context.speecher: SpeecherApplication
    get() = applicationContext as SpeecherApplication
