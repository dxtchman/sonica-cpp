package com.andy.sonica

import kotlin.math.PI
import kotlin.math.abs
import kotlin.math.cos
import kotlin.math.exp
import kotlin.math.ln
import kotlin.math.log10
import kotlin.math.max
import kotlin.math.min
import kotlin.math.pow
import kotlin.math.roundToInt
import kotlin.math.sin
import kotlin.math.sqrt

// Shared by every app: the sweep and the maths. Each app records with its own microphone code.

/**
 * Room tuning, for speakers (like Sonos Trueplay): a sweep from 20 Hz to 20 kHz is played through whatever is playing
 * now and recorded with the phone's microphone. Comparing the two shows what the speaker and the room do to the sound
 * (a boomy bass note, a harsh or dull range), and a gentle correction evens it out. It becomes the "correction" for
 * this output, like a headphone's AutoEQ profile.
 *
 * Careful by design: boosts are capped at +4 dB (a room's dead spots can't be filled by pushing more sound into them),
 * nothing is boosted below where the speaker stops playing, bands buried in background noise are left alone, and
 * above 8 kHz the correction fades out (phone microphones aren't reliable up there).
 */
object RoomTune {
    const val SR = 48_000
    private const val SWEEP_S = 6.0
    private const val MAX_BOOST = 4.0
    private const val MAX_CUT = -12.0
    private const val MAX_FILTERS = 12

    class Result(
        /** On the EQ graph's grid (120 points, 20 Hz–20 kHz): what was measured, and with the correction. */
        val measured: FloatArray,
        val corrected: FloatArray,
        val profile: AutoEqFormat.Profile,
        val summary: String,
    )

    class TooQuiet : Exception("Couldn't hear the sweep. Turn the volume up, bring the phone closer and try again.")

    /** The EQ graph's frequencies (1/12 octave apart). */
    val grid = FloatArray(120) { (20.0 * 1000.0.pow(it / 119.0)).toFloat() }

    /** A logarithmic sine sweep, 20 Hz to 20 kHz, at about -9 dBFS with short fades at both ends. */
    fun sweep(): DoubleArray {
        val n = (SWEEP_S * SR).toInt()
        val f1 = 20.0
        val f2 = 20_000.0
        val k = ln(f2 / f1)
        val fade = SR / 20
        return DoubleArray(n) { i ->
            val t = i.toDouble() / SR
            val phase = 2 * PI * f1 * SWEEP_S / k * (exp(t / SWEEP_S * k) - 1)
            val env = min(1.0, min(i.toDouble() / fade, (n - 1 - i).toDouble() / fade))
            0.35 * env * sin(phase)
        }
    }

    // ------------------------------------------------------------------ working out the correction

    /** From a recording and the sweep that was played: the room's response and the correction for it. */
    fun analyze(recording: DoubleArray, played: DoubleArray, routeName: String): Result {
        val pre = SR
        var size = 1
        while (size < recording.size) size *= 2
        val r = power(recording, size)
        val s = power(played, size)
        val noiseLen = (pre * 0.9).toInt()
        var nSize = 1
        while (nSize < noiseLen) nSize *= 2
        val noise = power(recording.copyOfRange(0, noiseLen), nSize)
        val binHz = SR.toDouble() / size
        val nBinHz = SR.toDouble() / nSize
        val measured = DoubleArray(grid.size)
        val snr = DoubleArray(grid.size)
        for ((k, f) in grid.withIndex()) {
            val lo = f / 2.0.pow(1 / 12.0)
            val hi = f * 2.0.pow(1 / 12.0)
            var rp = 0.0; var sp = 0.0
            for (b in (lo / binHz).toInt().coerceAtLeast(1)..(hi / binHz).toInt().coerceAtMost(size / 2 - 1)) { rp += r[b]; sp += s[b] }
            var np = 0.0
            for (b in (lo / nBinHz).toInt().coerceAtLeast(1)..(hi / nBinHz).toInt().coerceAtMost(nSize / 2 - 1)) np += noise[b]
            // Noise power over the whole recording's length, in the same units as the recording's.
            // (An FFT's band energy is its length times the signal's energy in that band: scale the noise sample up
            // to the recording's FFT length and to the recording's duration.)
            val npAll = np * (size.toDouble() / nSize) * (recording.size.toDouble() / noiseLen)
            measured[k] = 10 * log10(max(rp, 1e-20) / max(sp, 1e-20))
            snr[k] = 10 * log10(max(rp, 1e-20) / max(npAll, 1e-20))
        }
        // 0 dB = the average from 250 Hz to 2.5 kHz.
        val ref = grid.indices.filter { grid[it] in 250f..2500f }.map { measured[it] }.average()
        for (k in measured.indices) measured[k] -= ref
        val heard = grid.indices.filter { grid[it] in 200f..4000f }.map { snr[it] }.average()
        if (heard < 12) throw TooQuiet()
        val shown = smooth(measured, 2)

        // What to aim for: flat, easing down a little above 1 kHz (how a good speaker sounds in a room).
        val target = DoubleArray(grid.size) { k -> val f = grid[k]; if (f > 1000f) -0.8 * ln(f / 1000.0) / ln(2.0) else 0.0 }
        // Where the speaker runs out of bass: the first point from the bottom that's within 10 dB of the reference.
        val lowest = grid.indices.firstOrNull { grid[it] >= 30f && shown[it] > -10 } ?: 0
        val want = DoubleArray(grid.size) { k ->
            val f = grid[k]
            var c = (target[k] - shown[k]).coerceIn(MAX_CUT, MAX_BOOST)
            if (k < lowest || f < 35f) c = 0.0
            if (snr[k] < 10) c = 0.0
            if (f > 8000f) c *= (1 - ln(f / 8000.0) / ln(2.0)).coerceIn(0.0, 1.0)
            c
        }
        val goal = smooth(want, 2)
        val filters = fit(goal)
        val applied = DoubleArray(grid.size) { k -> filters.sumOf { response(it, grid[k].toDouble()) } }
        val peak = applied.maxOrNull() ?: 0.0
        val profile = AutoEqFormat.Profile(
            "Room tuning: " + routeName.replace(Regex("[\\t;,\\n]"), " "), "measured in your room",
            (-max(0.0, peak)).toFloat(), filters,
        )
        val corrected = FloatArray(grid.size) { (shown[it] + applied[it]).toFloat() }
        return Result(FloatArray(grid.size) { shown[it].toFloat() }, corrected, profile, describe(shown, lowest))
    }

    /** "Your room boosts 80 Hz by 7 dB and dips around 2.5 kHz by 4 dB." */
    private fun describe(m: DoubleArray, lowest: Int): String {
        val usable = m.indices.filter { it >= lowest && grid[it] in 35f..8000f }
        if (usable.isEmpty()) return "Measured."
        val up = usable.maxBy { m[it] }
        val down = usable.minBy { m[it] }
        fun hz(k: Int) = EqMath.freqLabel(grid[k]) + " Hz"
        val parts = ArrayList<String>()
        if (m[up] > 2.5) parts += "a ${m[up].roundToInt()} dB bump around ${hz(up)}"
        if (m[down] < -2.5) parts += "a ${(-m[down]).roundToInt()} dB dip around ${hz(down)}"
        val bass = if (lowest > 0) " Your speaker plays down to about ${hz(lowest)}." else ""
        return (if (parts.isEmpty()) "Your speaker and room already sound quite even." else "Found " + parts.joinToString(" and ") + ". Evening it out.") + bass
    }

    /** Peaking filters that follow [goal] (dB on the grid): the biggest difference first, each as wide as it is. */
    fun fit(goal: DoubleArray, maxFilters: Int = MAX_FILTERS, minDb: Double = 1.0): List<AutoEqFormat.Filter> {
        val left = goal.copyOf()
        val out = ArrayList<AutoEqFormat.Filter>()
        repeat(maxFilters) {
            val k = left.indices.maxBy { abs(left[it]) }
            val g = left[k]
            if (abs(g) < minDb) return out
            val sign = if (g > 0) 1 else -1
            var lo = k
            var hi = k
            while (lo > 0 && left[lo - 1] * sign >= abs(g) / 2) lo--
            while (hi < left.size - 1 && left[hi + 1] * sign >= abs(g) / 2) hi++
            val octaves = max((hi - lo + 1) / 12.0, 1 / 6.0)
            val q = sqrt(2.0.pow(octaves)) / (2.0.pow(octaves) - 1)
            val f = AutoEqFormat.Filter("PK", grid[k], g.toFloat(), q.toFloat().coerceIn(0.4f, 8f))
            out += f
            for (i in left.indices) left[i] -= response(f, grid[i].toDouble())
        }
        return out
    }

    private fun response(f: AutoEqFormat.Filter, hz: Double): Double {
        val k = DoubleArray(5)
        Biquad.peaking(k, f.fc.toDouble(), f.q.toDouble(), f.gain.toDouble(), 48_000.0)
        return Biquad.magDb(k, hz, 48_000.0)
    }

    private fun smooth(a: DoubleArray, r: Int) = DoubleArray(a.size) { i ->
        var sum = 0.0; var n = 0
        for (j in (i - r).coerceAtLeast(0)..(i + r).coerceAtMost(a.size - 1)) { sum += a[j]; n++ }
        sum / n
    }

    /** |FFT|² of [x], zero-padded to [size] (a power of two). */
    fun power(x: DoubleArray, size: Int): DoubleArray {
        val re = DoubleArray(size)
        val im = DoubleArray(size)
        x.copyInto(re, 0, 0, min(x.size, size))
        fft(re, im)
        return DoubleArray(size / 2) { re[it] * re[it] + im[it] * im[it] }
    }

    /** In-place radix-2 FFT. */
    fun fft(re: DoubleArray, im: DoubleArray) {
        val n = re.size
        var j = 0
        for (i in 1 until n) {
            var bit = n shr 1
            while (j and bit != 0) { j = j xor bit; bit = bit shr 1 }
            j = j xor bit
            if (i < j) { var t = re[i]; re[i] = re[j]; re[j] = t; t = im[i]; im[i] = im[j]; im[j] = t }
        }
        var len = 2
        while (len <= n) {
            val ang = -2 * PI / len
            val wr = cos(ang)
            val wi = sin(ang)
            var i = 0
            while (i < n) {
                var cr = 1.0
                var ci = 0.0
                for (k in 0 until len / 2) {
                    val a = i + k
                    val b = a + len / 2
                    val tr = re[b] * cr - im[b] * ci
                    val ti = re[b] * ci + im[b] * cr
                    re[b] = re[a] - tr; im[b] = im[a] - ti
                    re[a] += tr; im[a] += ti
                    val nr = cr * wr - ci * wi
                    ci = cr * wi + ci * wr
                    cr = nr
                }
                i += len
            }
            len = len shl 1
        }
    }
}
