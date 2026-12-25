package app.speecher.android.dictation

import java.util.PriorityQueue
import java.util.concurrent.Executor
import java.util.concurrent.Executors
import java.util.concurrent.Semaphore
import java.util.concurrent.TimeUnit
import kotlin.random.Random

/** Runs one thing at a time, on a clock of its own, in an order the [random] seed decides. */
internal class VirtualTime(private val random: Random) : Executor {
    private class Event(val at: Long, val order: Int, val run: () -> Unit)

    /** In milliseconds. */
    var now = 0L
        private set

    var failure: Throwable? = null
    private val events = PriorityQueue<Event>(compareBy({ it.at }, { it.order }))
    private val turn = Semaphore(0)
    private val sleeper = ThreadLocal<Semaphore>()

    fun after(millis: Long, first: Boolean = false, run: () -> Unit) {
        events += Event(now + millis, if (first) -1 else random.nextInt(0, Int.MAX_VALUE), run)
    }

    override fun execute(task: Runnable) =
        after(0) {
            threads.execute {
                sleeper.set(Semaphore(0))
                try {
                    task.run()
                } catch (error: Throwable) {
                    failure = error
                } finally {
                    turn.release()
                }
            }
            awaitTurn()
        }

    /** Lets everything else run for [millis]; only for what [execute] runs. */
    fun sleep(millis: Long) {
        val me = sleeper.get() ?: error("Waited on a thread that may not")
        after(millis) {
            me.release()
            awaitTurn()
        }
        turn.release()
        me.acquire()
    }

    private fun awaitTurn() = check(turn.tryAcquire(5, TimeUnit.MINUTES)) { "Deadlock" }

    /** Runs what is due in the next [millis], and [check] after each. */
    fun pass(millis: Long, check: () -> Unit) {
        val until = now + millis
        while (events.isNotEmpty() && events.peek()!!.at <= until) {
            val event = events.remove()
            now = event.at
            event.run()
            failure?.let { throw it }
            check()
        }
        now = until
    }

    private companion object {
        val threads = Executors.newCachedThreadPool { Thread(it).apply { isDaemon = true } }
    }
}
