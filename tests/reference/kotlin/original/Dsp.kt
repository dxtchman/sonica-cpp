package com.andy.sonica

import kotlin.math.PI
import kotlin.math.abs
import kotlin.math.cos
import kotlin.math.exp
import kotlin.math.ln
import kotlin.math.log10
import kotlin.math.max
import kotlin.math.pow
import kotlin.math.roundToInt
import kotlin.math.sin
import kotlin.math.sqrt

// The sound chain every Sonica app uses (Android, Windows, macOS, Linux, iPhone): the same filters, the same
// clipping guard, limiter, stereo width, crossfeed and Automix effects, so a song sounds identical everywhere.
// Plain Kotlin with no platform code; each player hands it samples as floats.

/** RBJ audio EQ cookbook filters, stored as b0, b1, b2, a1, a2 (normalized by a0), and their response. */
object Biquad {
    fun lowpass(k: DoubleArray, f: Double, sr: Double) {
        val w = 2 * PI * f / sr
        val alpha = sin(w) / (2 / sqrt(2.0))
        val cw = cos(w)
        val a0 = 1 + alpha
        k[0] = (1 - cw) / 2 / a0
        k[1] = (1 - cw) / a0
        k[2] = (1 - cw) / 2 / a0
        k[3] = -2 * cw / a0
        k[4] = (1 - alpha) / a0
    }

    fun highpass(k: DoubleArray, f: Double, sr: Double) {
        val w = 2 * PI * f / sr
        val alpha = sin(w) / (2 / sqrt(2.0))
        val cw = cos(w)
        val a0 = 1 + alpha
        k[0] = (1 + cw) / 2 / a0
        k[1] = -(1 + cw) / a0
        k[2] = (1 + cw) / 2 / a0
        k[3] = -2 * cw / a0
        k[4] = (1 - alpha) / a0
    }

    fun peaking(k: DoubleArray, f: Double, q: Double, db: Double, sr: Double) {
        val a = 10.0.pow(db / 40.0)
        val w = 2 * PI * f / sr
        val alpha = sin(w) / (2 * q)
        val cw = cos(w)
        val a0 = 1 + alpha / a
        k[0] = (1 + alpha * a) / a0
        k[1] = (-2 * cw) / a0
        k[2] = (1 - alpha * a) / a0
        k[3] = (-2 * cw) / a0
        k[4] = (1 - alpha / a) / a0
    }

    /** q = 0.707 is the classic gentle shelf; AutoEQ gives its own Q per shelf. */
    fun shelf(k: DoubleArray, f: Double, db: Double, sr: Double, high: Boolean, q: Double = 1 / sqrt(2.0)) {
        val a = 10.0.pow(db / 40.0)
        val w = 2 * PI * f / sr
        val cw = cos(w)
        val alpha = sin(w) / (2 * q)
        val sa = 2 * sqrt(a) * alpha
        if (!high) {
            val a0 = (a + 1) + (a - 1) * cw + sa
            k[0] = a * ((a + 1) - (a - 1) * cw + sa) / a0
            k[1] = 2 * a * ((a - 1) - (a + 1) * cw) / a0
            k[2] = a * ((a + 1) - (a - 1) * cw - sa) / a0
            k[3] = -2 * ((a - 1) + (a + 1) * cw) / a0
            k[4] = ((a + 1) + (a - 1) * cw - sa) / a0
        } else {
            val a0 = (a + 1) - (a - 1) * cw + sa
            k[0] = a * ((a + 1) + (a - 1) * cw + sa) / a0
            k[1] = -2 * a * ((a - 1) + (a + 1) * cw) / a0
            k[2] = a * ((a + 1) + (a - 1) * cw - sa) / a0
            k[3] = 2 * ((a - 1) - (a + 1) * cw) / a0
            k[4] = ((a + 1) - (a - 1) * cw - sa) / a0
        }
    }

    /** How much one filter lifts or cuts frequency [f], in dB. */
    fun magDb(k: DoubleArray, f: Double, sr: Double): Double {
        val w = 2 * PI * f / sr
        val c1 = cos(w); val s1 = sin(w); val c2 = cos(2 * w); val s2 = sin(2 * w)
        val nr = k[0] + k[1] * c1 + k[2] * c2
        val ni = -(k[1] * s1 + k[2] * s2)
        val dr = 1 + k[3] * c1 + k[4] * c2
        val di = -(k[3] * s1 + k[4] * s2)
        return 10 * log10((nr * nr + ni * ni) / (dr * dr + di * di))
    }
}

/** The equalizer's layouts, presets and curve: what every app's EQ screen and player share. */
object EqMath {
    val defaultFreqs = floatArrayOf(31f, 62f, 125f, 250f, 500f, 1000f, 2000f, 4000f, 8000f, 16000f)
    const val DEFAULT_Q = 1.1f
    /** The most bands there can be. */
    const val MAX_BANDS = 32
    /** The layouts: 10 bands an octave apart, 15 two-thirds of an octave apart, 31 a third (the ISO standard). */
    val bandCounts = listOf(10, 15, 31)
    /** Every filter the chain can run: headphone correction, the bands, then the bass and treble shelves. */
    val FILTERS = AutoEqFormat.MAX_FILTERS + MAX_BANDS + 2
    // ISO 266 centre frequencies, the ones professional graphic EQs use.
    private val iso31 = floatArrayOf(20f, 25f, 31.5f, 40f, 50f, 63f, 80f, 100f, 125f, 160f, 200f, 250f, 315f, 400f, 500f, 630f, 800f,
        1000f, 1250f, 1600f, 2000f, 2500f, 3150f, 4000f, 5000f, 6300f, 8000f, 10000f, 12500f, 16000f, 20000f)
    private val iso15 = floatArrayOf(25f, 40f, 63f, 100f, 160f, 250f, 400f, 630f, 1000f, 1600f, 2500f, 4000f, 6300f, 10000f, 16000f)
    // The old 32-band layout, only to carry saved settings over to 31.
    val old32 = FloatArray(32) { nice(20.0 * 1000.0.pow(it / 31.0)) }
    val iso31Freqs: FloatArray get() = iso31.copyOf()

    /** The standard frequencies for a 10-, 15- or 31-band EQ. */
    fun defaultFreqsFor(n: Int): FloatArray = when (n) { 31 -> iso31.copyOf(); 15 -> iso15.copyOf(); 32 -> old32.copyOf(); else -> defaultFreqs.copyOf() }
    /** Each band's standard width: Q 1.1 an octave apart, 2.15 two-thirds apart, 4.32 a third apart. */
    fun defaultQ(n: Int): Float = when (n) { 31, 32 -> 4.32f; 15 -> 2.15f; else -> DEFAULT_Q }
    private fun nice(f: Double): Float = when {
        f < 100 -> f.roundToInt().toFloat()
        f < 1000 -> ((f / 5).roundToInt() * 5).toFloat()
        f < 10_000 -> ((f / 50).roundToInt() * 50).toFloat()
        else -> ((f / 500).roundToInt() * 500).toFloat()
    }

    /** "1.5" with one decimal, the same on every platform and language. */
    fun oneDecimal(v: Float): String {
        val r = (v * 10).roundToInt()
        val sign = if (r < 0) "-" else ""
        return "$sign${abs(r) / 10}.${abs(r) % 10}"
    }

    fun freqLabel(f: Float): String = when {
        f >= 10_000f -> "${(f / 1000f).roundToInt()}k"
        f >= 1000f -> if ((f / 100f).roundToInt() % 10 == 0) "${(f / 1000f).roundToInt()}k" else oneDecimal(f / 1000f).removeSuffix(".0") + "k"
        f < 100f && abs(f - f.roundToInt()) > 0.05f -> oneDecimal(f)
        else -> f.roundToInt().toString()
    }

    /** A curve made for one set of frequencies, read off at another (straight lines between bands, on a log scale). */
    fun resample(values: FloatArray, from: FloatArray, to: FloatArray): FloatArray = FloatArray(to.size) { i ->
        val f = to[i]
        when {
            values.isEmpty() -> 0f
            f <= from.first() -> values.first()
            f >= from.last() -> values.last()
            else -> {
                val j = from.indexOfFirst { it >= f }.coerceAtLeast(1)
                val t = (ln(f / from[j - 1]) / ln(from[j] / from[j - 1])).coerceIn(0f, 1f)
                values[j - 1] + (values[j] - values[j - 1]) * t
            }
        }
    }

    /** A preset (always written for the 10 standard bands) for however many bands are in use. */
    fun presetFor(values: FloatArray, n: Int): FloatArray =
        if (values.size == n) values.copyOf() else resample(values, defaultFreqsFor(values.size), defaultFreqsFor(n))

    /** "1.0,2.5,…": 10, 15 or 31 values (anything else reads as 10; the old 32-band layout becomes 31). */
    fun parseBands(s: String): FloatArray {
        val parts = s.split(',').mapNotNull { it.trim().toFloatOrNull() }
        return when (parts.size) {
            15, 31 -> parts.toFloatArray()
            32 -> resample(parts.toFloatArray(), old32, iso31)
            else -> FloatArray(10) { parts.getOrElse(it) { 0f } }
        }
    }

    /** A built-in preset, written for the 10 standard bands (31 Hz … 16 kHz) and stretched when there are more. */
    class Preset(val name: String, val group: String, val values: FloatArray)

    private fun p(name: String, group: String, vararg v: Float) = Preset(name, group, v)

    /**
     * The curves follow the well-known phone presets where there is one (Pop, Rock, Hip-hop, R&B, Jazz, Classical,
     * Acoustic, Dance, Electronic, Latin, Piano, Lounge, Bass/Treble boost and reducer, Small speakers, Spoken word,
     * Loudness), and each genre's sound otherwise: sub-bass and hats for trap, kick and snare for drum & bass,
     * low-mid cut and presence for metal, rolled-off highs for lo-fi.
     */
    val builtIn: List<Preset> = listOf(
        p("Flat", "Fix", 0f, 0f, 0f, 0f, 0f, 0f, 0f, 0f, 0f, 0f),
        p("Pop", "Genre", -1.5f, -1f, 0f, 2f, 4f, 4f, 2f, 0f, -1f, -1.5f),
        p("Rock", "Genre", 5f, 4f, 3f, 1.5f, -0.5f, -1f, 0.5f, 2.5f, 3.5f, 4.5f),
        p("Metal", "Genre", 4f, 4f, 2f, -1f, -2.5f, -1f, 2f, 3.5f, 3.5f, 2.5f),
        p("Hip-hop", "Genre", 5f, 4.5f, 1.5f, 3f, -1f, -1f, 1.5f, -0.5f, 2f, 3f),
        p("Trap", "Genre", 7f, 6f, 2.5f, 0f, -1.5f, -0.5f, 0.5f, 1f, 3f, 3.5f),
        p("R&B", "Genre", 2.5f, 6.5f, 5.5f, 1.5f, -2f, -1.5f, 2.5f, 2.5f, 3f, 3.5f),
        p("EDM", "Genre", 6f, 5f, 2f, 0f, -2f, 0f, 1f, 2f, 4f, 5f),
        p("House", "Genre", 4f, 5.5f, 3.5f, 0f, -1f, 0f, 1f, 1.5f, 2.5f, 2.5f),
        p("Trance", "Genre", 4f, 4f, 1.5f, 0f, -1f, 0f, 1f, 2.5f, 3.5f, 4.5f),
        p("Drum & bass", "Genre", 6f, 5.5f, 2f, -1f, -1.5f, 0f, 2f, 2.5f, 3f, 3f),
        p("Dubstep", "Genre", 7f, 6f, 3f, 0f, -2f, -1f, 1f, 2f, 3f, 3f),
        p("Electronic", "Genre", 4.5f, 4f, 1f, 0f, -2f, 2f, 1f, 1.5f, 4f, 5f),
        p("Dance", "Genre", 3.5f, 6.5f, 5f, 0f, 2f, 3.5f, 5f, 4.5f, 3.5f, 0f),
        p("Latin", "Genre", 4.5f, 3f, 0f, 0f, -1.5f, -1.5f, -1.5f, 0f, 3f, 4.5f),
        p("Reggae", "Genre", 5f, 4f, 2f, 0f, -2f, -1f, 0f, 1f, 2f, 2f),
        p("K-pop", "Genre", 2f, 2f, 1f, 0f, 0f, 1f, 2f, 3f, 3f, 3f),
        p("Country", "Genre", 2f, 2f, 1f, 0f, -1f, 1f, 3f, 3.5f, 2.5f, 2f),
        p("Jazz", "Genre", 4f, 3f, 1.5f, 2.5f, -1.5f, -1.5f, 0f, 1.5f, 3f, 4f),
        p("Classical", "Genre", 4.5f, 3.5f, 3f, 2.5f, -1.5f, -1.5f, 0f, 2f, 3f, 3.5f),
        p("Acoustic", "Genre", 5f, 5f, 4f, 1f, 2f, 2f, 3.5f, 4f, 3.5f, 2f),
        p("Piano", "Genre", 3f, 2f, 0f, 2.5f, 3f, 1.5f, 3.5f, 4.5f, 3f, 3.5f),
        p("Lounge", "Genre", -3f, -1.5f, -0.5f, 1.5f, 4f, 2.5f, 0f, -1.5f, 2f, 1f),
        p("Lo-fi", "Genre", 3f, 3f, 2f, 1f, 0f, 0f, -1f, -2f, -3f, -4f),
        p("Bass boost", "Sound", 5.5f, 4.5f, 3.5f, 2.5f, 1.25f, 0f, 0f, 0f, 0f, 0f),
        p("Deep bass", "Sound", 8f, 6f, 2f, 0f, 0f, 0f, 0f, 0f, 0f, 0f),
        p("Bass + treble", "Sound", 5f, 4f, 2f, 0f, -1f, -1f, 0f, 2f, 4f, 5f),
        p("Treble boost", "Sound", 0f, 0f, 0f, 0f, 0f, 1.25f, 2.5f, 3.5f, 4.25f, 5.5f),
        p("Vocal", "Sound", -1.5f, -3f, -3f, 1.5f, 3.75f, 3.75f, 3f, 1.5f, 0f, -1.5f),
        p("Warm", "Sound", 3f, 3f, 2f, 1f, 0f, 0f, -1f, -1.5f, -2f, -2.5f),
        p("Bright", "Sound", -1f, -1f, 0f, 0f, 0f, 1f, 2f, 3f, 4f, 4f),
        p("Loudness", "Sound", 5.5f, 4.25f, 0f, 0f, -2f, 0f, -1f, -5f, 5f, 1f),
        p("Bass reducer", "Fix", -5.5f, -4.25f, -3.5f, -2.5f, -1.25f, 0f, 0f, 0f, 0f, 0f),
        p("Treble reducer", "Fix", 0f, 0f, 0f, 0f, 0f, -1.25f, -2.5f, -3.5f, -4.25f, -5.5f),
        p("Small speakers", "Fix", 5.5f, 4.25f, 3.5f, 2.5f, 1.25f, 0f, -1.25f, -2.5f, -3.5f, -4.25f),
        p("Car", "Fix", 4f, 3f, 1f, -1f, -1f, 0f, 1f, 2f, 2f, 1f),
        p("Late night", "Fix", -3f, -2f, -1f, 0f, 1f, 2f, 2f, 1f, -1f, -2f),
        p("Spoken word", "Fix", -3.5f, -0.5f, 0f, 0.7f, 3.5f, 4.6f, 4.8f, 4.3f, 2.5f, 0f),
    )

    /** Every filter in order (headphone correction, the bands, bass shelf, treble shelf) into [coef]/[active]. */
    fun design(
        sr: Double, coef: Array<DoubleArray>, active: BooleanArray, on: Boolean, ap: AutoEqFormat.Profile?,
        bands: FloatArray, freqs: FloatArray, qs: FloatArray, bass: Float, treble: Float,
    ) {
        val auto = AutoEqFormat.MAX_FILTERS
        for (i in 0 until auto) {
            val f = ap?.filters?.getOrNull(i)
            active[i] = f != null && abs(f.gain) > 0.05 && f.fc < sr * 0.45
            if (f != null && active[i]) when (f.type) {
                "LSC" -> Biquad.shelf(coef[i], f.fc.toDouble(), f.gain.toDouble(), sr, high = false, q = f.q.toDouble())
                "HSC" -> Biquad.shelf(coef[i], f.fc.toDouble(), f.gain.toDouble(), sr, high = true, q = f.q.toDouble())
                else -> Biquad.peaking(coef[i], f.fc.toDouble(), f.q.toDouble(), f.gain.toDouble(), sr)
            }
        }
        val n = minOf(bands.size, freqs.size, qs.size, MAX_BANDS)
        for (i in 0 until MAX_BANDS) {
            val g = if (on && i < n) bands[i].toDouble() else 0.0
            active[auto + i] = abs(g) > 0.05 && i < n && freqs[i] < sr * 0.45
            if (active[auto + i]) Biquad.peaking(coef[auto + i], freqs[i].toDouble(), qs[i].toDouble(), g, sr)
        }
        val shelves = auto + MAX_BANDS
        val bs = if (on) bass.toDouble() else 0.0
        active[shelves] = abs(bs) > 0.05
        if (active[shelves]) Biquad.shelf(coef[shelves], 105.0, bs, sr, high = false)
        val tr = if (on) treble.toDouble() else 0.0
        active[shelves + 1] = abs(tr) > 0.05 && 7500.0 < sr * 0.45
        if (active[shelves + 1]) Biquad.shelf(coef[shelves + 1], 7500.0, tr, sr, high = true)
    }

    /** The loudest point of the whole curve, in dB (positive = some frequency is boosted). */
    fun peakDb(coef: Array<DoubleArray>, active: BooleanArray, sr: Double): Double {
        var peak = Double.NEGATIVE_INFINITY
        val top = minOf(20_000.0, sr * 0.45)
        val n = 160
        for (p in 0 until n) {
            val f = 20.0 * (top / 20.0).pow(p / (n - 1.0))
            var db = 0.0
            for (i in active.indices) if (active[i]) db += Biquad.magDb(coef[i], f, sr)
            peak = max(peak, db)
        }
        return if (peak.isFinite()) peak else 0.0
    }

    /** The curve in dB at each of [hz], for drawing it. */
    fun responseDb(s: SoundSettings, hz: FloatArray, sr: Double = 48_000.0, eq: Boolean = true, correction: Boolean = true): FloatArray {
        val coef = Array(FILTERS) { DoubleArray(5) }
        val act = BooleanArray(FILTERS)
        design(sr, coef, act, s.eqOn && eq, s.correction?.takeIf { correction }, s.bands, s.freqs, s.qs, s.bass, s.treble)
        return FloatArray(hz.size) { p -> var db = 0.0; for (i in 0 until FILTERS) if (act[i]) db += Biquad.magDb(coef[i], hz[p].toDouble(), sr); db.toFloat() }
    }

    /** How far "Prevent clipping" turns things down right now (0 or negative dB). */
    fun guardDb(s: SoundSettings, sr: Double = 48_000.0): Float {
        if (!s.autoHeadroom) return 0f
        val coef = Array(FILTERS) { DoubleArray(5) }
        val act = BooleanArray(FILTERS)
        design(sr, coef, act, s.eqOn, s.correction, s.bands, s.freqs, s.qs, s.bass, s.treble)
        val pre = if (s.eqOn) s.preamp.toDouble() else 0.0
        return (-max(0.0, peakDb(coef, act, sr) + pre)).toFloat()
    }
}

/** Everything the sound chain does, from the settings. The same on every platform. */
data class SoundSettings(
    val eqOn: Boolean = false,
    val bands: FloatArray = FloatArray(10),
    val freqs: FloatArray = EqMath.defaultFreqs.copyOf(),
    val qs: FloatArray = FloatArray(10) { EqMath.DEFAULT_Q },
    val bass: Float = 0f,
    val treble: Float = 0f,
    val preamp: Float = 0f,
    /** Headphone correction (AutoEQ or an imported EQ file), already filtered for "on". */
    val correction: AutoEqFormat.Profile? = null,
    /** Turn everything down by just enough that boosts never clip (instead of squashing the peaks). */
    val autoHeadroom: Boolean = true,
    /** Volume leveling for this song, in dB. */
    val replayGainDb: Float = 0f,
    val mono: Boolean = false,
    /** -1 = all left, 0 = centered, 1 = all right. */
    val balance: Float = 0f,
    /** 0 = mono, 1 = as recorded, 2 = extra wide. */
    val width: Float = 1f,
    /** Headphones: a little of each side blended into the other at low frequencies, like speakers in a room. */
    val crossfeed: Boolean = false,
    /** For 4-channel AI karaoke stems: how loud the vocals are, 0 (gone) to 1 (as recorded). */
    val vocals: Float = 1f,
    /** Bit-perfect output: nothing is changed at all. */
    val bitPerfect: Boolean = false,
)

/**
 * AutoEQ headphone correction (up to 16 filters), then the EQ bands plus bass/treble shelves, the clipping guard,
 * volume leveling, karaoke stems, mono, balance, stereo width, crossfeed, the Automix transition effects and a
 * real limiter. Works on interleaved float samples (any rate, 1–8 channels; 4 channels are karaoke stems, mixed
 * down to stereo). Single-threaded: one chain per playing song.
 */
class SoundChain {
    private val auto = AutoEqFormat.MAX_FILTERS
    private val count = EqMath.FILTERS
    private val coef = Array(count) { DoubleArray(5) }
    private val active = BooleanArray(count)
    private var state = Array(8) { DoubleArray(count * 2) }
    private var filtering = false
    private var gain = 1.0
    private var monoOn = false
    private var balL = 1.0
    private var balR = 1.0
    private val x = DoubleArray(8)
    private var configured = false

    // Stereo width (mid/side) and crossfeed (each side's lows blended into the other through a 700 Hz low-pass).
    private var widthNow = 1.0
    private var crossfeedOn = false
    private var cfA = 0.9
    private var cfL = 0.0
    private var cfR = 0.0
    // A real limiter instead of squashing each sample: one gain for all channels that dips instantly for a peak and
    // comes back over ~60 ms, so nothing goes over -0.3 dBFS and the stereo picture doesn't shift.
    private var limEnv = 0.0
    private var limRelease = 0.9999
    private var sr = 44_100.0

    // Karaoke stems (instrumental L/R, vocals L/R): the vocals glide to the Sing slider's level.
    private var vocalTarget = 1.0
    private var vocalNow = 1.0

    // ---------- Automix transition effects (the player sets these during a blend) ----------
    /** 0 = full bass, 1 = bass gone (bass swap). */
    var fxLowCut = 0f
    /** A high-pass sweeping up through the song (filter sweep); 0 = off. */
    var fxHighpassHz = 0f
    /** How much of the song feeds the echo (echo out), and the echo's time. */
    var fxEchoSend = 0f
    var fxEchoMs = 250f
    /** The song itself (1) or only its echo (0). */
    var fxDry = 1f
    fun resetFx() { fxLowCut = 0f; fxHighpassHz = 0f; fxEchoSend = 0f; fxDry = 1f }
    private val fxShelfK = DoubleArray(5)
    private val fxHpK = DoubleArray(5)
    private val fxS = Array(2) { DoubleArray(4) }
    private val echo = Array(2) { FloatArray(192_000) }
    private var echoPos = 0
    private var echoTail = 0

    /** True when the last [process] call changed the sound (so going back to integers needs dither). */
    var altered = false
        private set

    fun configure(s: SoundSettings, sampleRate: Double) {
        configured = true
        sr = sampleRate.takeIf { it > 0 } ?: 44_100.0
        val bp = s.bitPerfect
        val on = s.eqOn && !bp
        // Headphone correction is its own switch: it stays on even with the EQ off.
        val ap = s.correction?.takeIf { !bp }
        EqMath.design(sr, coef, active, on, ap, s.bands, s.freqs, s.qs, s.bass, s.treble)
        filtering = active.any { it }
        // Prevent clipping: turn down by exactly the curve's highest boost (the whole chain, so the headphone
        // correction's own preamp isn't counted twice). Off: the user's preamp and the correction's.
        val pre = if (on) s.preamp.toDouble() else 0.0
        val db = if (s.autoHeadroom) {
            s.replayGainDb + pre - max(0.0, (if (filtering) EqMath.peakDb(coef, active, sr) else 0.0) + pre)
        } else s.replayGainDb + pre + (ap?.preamp ?: 0f)
        gain = if (bp) 1.0 else 10.0.pow(db / 20.0)
        monoOn = s.mono && !bp
        val bal = if (bp) 0.0 else s.balance.coerceIn(-1f, 1f).toDouble()
        balL = if (bal > 0) 1.0 - bal else 1.0
        balR = if (bal < 0) 1.0 + bal else 1.0
        widthNow = if (bp) 1.0 else s.width.toDouble().coerceIn(0.0, 2.0)
        crossfeedOn = s.crossfeed && !bp
        cfA = exp(-2 * PI * 700.0 / sr)
        limRelease = exp(-1.0 / (0.06 * sr))
        vocalTarget = if (bp) 1.0 else s.vocals.toDouble().coerceIn(0.0, 1.0)
    }

    /** Forgets the filters' memory (after a seek, or a new song that doesn't follow on). */
    fun flush() {
        state.forEach { it.fill(0.0) }
        cfL = 0.0; cfR = 0.0; limEnv = 0.0
        fxS.forEach { it.fill(0.0) }; echo.forEach { it.fill(0f) }; echoTail = 0
    }

    private val fxOn: Boolean get() = fxLowCut > 0.001f || fxHighpassHz > 1f || fxEchoSend > 0.001f || fxDry < 0.999f || echoTail > 0

    /** Nothing to do for [channels]-channel sound: the samples can go through untouched. */
    fun isTransparent(channels: Int): Boolean {
        if (!configured) return true
        val widthOn = abs(widthNow - 1.0) > 0.01
        val stereoFx = channels >= 2 && (monoOn || balL != 1.0 || balR != 1.0 || widthOn || crossfeedOn)
        return channels != 4 && !filtering && abs(gain - 1.0) < 1e-4 && !stereoFx && !fxOn
    }

    /**
     * Processes [frames] frames of [inCh]-channel interleaved [input] into [out] (which may be the same array when
     * the channel count doesn't change). Returns the output's channel count: 2 for 4-channel stems, else [inCh].
     */
    fun process(input: FloatArray, inCh: Int, frames: Int, out: FloatArray): Int {
        val stems = inCh == 4
        val ch = if (stems) 2 else inCh.coerceIn(1, 8)
        val lowCut = fxLowCut.toDouble()
        val hp = fxHighpassHz.toDouble()
        val send = fxEchoSend.toDouble()
        val dry = fxDry.toDouble()
        if (send > 0.001) echoTail = (sr * 4).toInt()
        val fx = lowCut > 0.001 || hp > 1.0 || send > 0.001 || dry < 0.999 || echoTail > 0
        if (lowCut > 0.001) Biquad.shelf(fxShelfK, 180.0, -30.0 * lowCut, sr, high = false)
        if (hp > 1.0) Biquad.highpass(fxHpK, hp.coerceAtMost(sr * 0.4), sr)
        val delay = (fxEchoMs * sr / 1000).toInt().coerceIn(1, echo[0].size - 1)
        val widthOn = abs(widthNow - 1.0) > 0.01
        val stereoFx = ch >= 2 && (monoOn || balL != 1.0 || balR != 1.0 || widthOn || crossfeedOn)
        val g = gain
        val limit = filtering || g > 1.0 || stems || widthOn || crossfeedOn
        altered = filtering || abs(g - 1.0) > 1e-4 || stereoFx || stems || fx
        if (!altered) {
            if (out !== input) input.copyInto(out, 0, 0, frames * ch)
            return ch
        }
        var ip = 0
        var op = 0
        for (f in 0 until frames) {
            if (stems) {
                val il = input[ip].toDouble()
                val ir = input[ip + 1].toDouble()
                val vl = input[ip + 2].toDouble()
                val vr = input[ip + 3].toDouble()
                ip += 4
                vocalNow += (vocalTarget - vocalNow) * (22.0 / sr)
                x[0] = il + vocalNow * vl
                x[1] = ir + vocalNow * vr
            } else {
                for (c in 0 until ch) x[c] = input[ip + c].toDouble()
                ip += ch
            }
            if (monoOn && ch >= 2) {
                val m = (x[0] + x[1]) * 0.5
                x[0] = m
                x[1] = m
            }
            if (widthOn && ch >= 2) {
                val m = (x[0] + x[1]) * 0.5
                val sd = (x[0] - x[1]) * 0.5 * widthNow
                x[0] = m + sd
                x[1] = m - sd
            }
            if (crossfeedOn && ch >= 2) {
                // Lows of each side, a little into the other; mono content (same on both sides) is untouched.
                cfL = x[0] + cfA * (cfL - x[0])
                cfR = x[1] + cfA * (cfR - x[1])
                val d = 0.35 * (cfR - cfL)
                x[0] += d
                x[1] -= d
            }
            var peak = 0.0
            for (c in 0 until ch) {
                var v = x[c]
                if (filtering) {
                    val s = state[c]
                    for (i in 0 until count) {
                        if (!active[i]) continue
                        val k = coef[i]
                        val j = i * 2
                        val y = k[0] * v + s[j]
                        s[j] = k[1] * v - k[3] * y + s[j + 1]
                        s[j + 1] = k[2] * v - k[4] * y
                        v = y
                    }
                }
                if (fx && c < 2) {
                    val fs = fxS[c]
                    if (lowCut > 0.001) { val k = fxShelfK; val y = k[0] * v + fs[0]; fs[0] = k[1] * v - k[3] * y + fs[1]; fs[1] = k[2] * v - k[4] * y; v = y }
                    if (hp > 1.0) { val k = fxHpK; val y = k[0] * v + fs[2]; fs[2] = k[1] * v - k[3] * y + fs[3]; fs[3] = k[2] * v - k[4] * y; v = y }
                    if (echoTail > 0) {
                        val buf = echo[c]
                        val d = buf[(echoPos - delay + buf.size) % buf.size].toDouble()
                        buf[echoPos] = (v * send + d * 0.55).toFloat()
                        v = v * dry + d
                    } else v *= dry
                }
                v *= g
                if (ch >= 2) {
                    if (c == 0) v *= balL else if (c == 1) v *= balR
                }
                x[c] = v
                val a = abs(v)
                if (a > peak) peak = a
            }
            if (echoTail > 0) {
                echoPos = (echoPos + 1) % echo[0].size
                if (send <= 0.001) echoTail--
            }
            var lg = 1.0
            if (limit || fx) {
                limEnv = if (peak > limEnv) peak else limEnv * limRelease
                if (limEnv > LIMIT) lg = LIMIT / limEnv
            }
            for (c in 0 until ch) out[op + c] = (x[c] * lg).toFloat()
            op += ch
        }
        if (stems && vocalTarget >= 0.999 && vocalNow >= 0.9995) vocalNow = 1.0
        return ch
    }

    companion object {
        /** -0.3 dBFS: the limiter keeps everything under this. */
        const val LIMIT = 0.966
    }
}

/**
 * Going back from floats to whole numbers: TPDF dither (rounding alone leaves distortion in quiet passages), and
 * only when the sound was actually changed, so untouched samples stay bit-exact.
 */
class Dither {
    private var rng = 0x9E3779B9.toInt()

    fun rand(): Double {
        var x = rng
        x = x xor (x shl 13); x = x xor (x ushr 17); x = x xor (x shl 5)
        rng = x
        return (x.toLong() and 0xFFFFFFFFL) / 4294967296.0
    }

    /** One sample as 16-bit. */
    fun to16(v: Float, dither: Boolean): Short {
        val scaled = v * 32767.0 + if (dither) rand() + rand() - 1.0 else 0.0
        return scaled.roundToInt().coerceIn(-32768, 32767).toShort()
    }

    /** One sample as 24-bit (in an Int). Untouched 16- and 24-bit sources come back exactly. */
    fun to24(v: Float, dither: Boolean): Int {
        val scaled = v * 8388608.0 + if (dither) rand() + rand() - 1.0 else 0.0
        return scaled.roundToInt().coerceIn(-8388608, 8388607)
    }

    /** One sample as 32-bit (no dither needed: far below hearing). */
    fun to32(v: Float): Int {
        val scaled = v.toDouble() * 2147483648.0
        return if (scaled >= 2147483647.0) Int.MAX_VALUE else if (scaled <= -2147483648.0) Int.MIN_VALUE else scaled.roundToInt()
    }
}
