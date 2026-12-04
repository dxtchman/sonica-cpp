package com.andy.sonica

import kotlin.math.PI
import kotlin.math.abs
import kotlin.math.ceil
import kotlin.math.floor
import kotlin.math.max
import kotlin.math.min
import kotlin.math.sin
import kotlin.math.sqrt

/**
 * Studio-quality sample-rate conversion: a polyphase windowed-sinc filter (Kaiser window, β 11, 64 zero crossings
 * a side, 512 phases interpolated), flat to about 0.9 of the lower Nyquist (19.8 kHz at 44.1 kHz) and over 110 dB
 * down past it, the class of converter SoX's "very high quality" mode is. Streaming: [push] input, [pull] output.
 * The rates can change on the fly (pitch), within one song. Interleaved float samples, any number of channels.
 */
class Resampler(val channels: Int) {
    private var inRate = 48_000.0
    private var outRate = 48_000.0
    /** Input frames per output frame. */
    private var step = 1.0
    private var cutoff = 0.0
    private var half = 0
    private var width = 0
    private var table = FloatArray(0)
    private var buf = FloatArray(0)
    private var frames = 0
    private var pos = 0.0
    private var primed = false

    /** True when the rates are equal: samples can skip this altogether. */
    val passthrough: Boolean get() = abs(inRate - outRate) < 1e-9

    fun setRates(input: Double, output: Double) {
        inRate = input
        outRate = output
        step = input / output
        // Downsampling: the filter's cutoff drops to the output's Nyquist so nothing folds back.
        val c = 0.95 * min(1.0, output / input)
        if (abs(c - cutoff) > cutoff * 0.005 || table.isEmpty()) build(c)
    }

    private fun build(c: Double) {
        cutoff = c
        val oldHalf = half
        half = ceil(ZERO_CROSSINGS / c).toInt()
        width = 2 * half
        table = FloatArray((PHASES + 1) * width)
        val i0b = bessel0(BETA)
        for (p in 0..PHASES) {
            val frac = p.toDouble() / PHASES
            var sum = 0.0
            val row = p * width
            for (k in 0 until width) {
                // Tap k reads input sample (i0 - half + 1 + k); its distance from the output point is t.
                val t = (k - half + 1) - frac
                val x = t / half
                val w = if (abs(x) >= 1.0) 0.0 else bessel0(BETA * sqrt(1 - x * x)) / i0b
                val s = if (abs(t) < 1e-12) 1.0 else sin(PI * c * t) / (PI * c * t)
                val v = c * s * w
                table[row + k] = v.toFloat()
                sum += v
            }
            // Exactly unity gain at every phase (no ripple at DC from the phase grid).
            if (sum != 0.0) for (k in 0 until width) table[row + k] = (table[row + k] / sum).toFloat()
        }
        if (primed && half != oldHalf) {
            // The history window changed size: keep the newest samples, pad or trim the start.
            val need = half + 1
            val i0 = floor(pos).toInt()
            if (i0 < need) {
                val pad = need - i0
                ensure(frames + pad)
                buf.copyInto(buf, pad * channels, 0, frames * channels)
                buf.fill(0f, 0, pad * channels)
                frames += pad
                pos += pad
            }
        }
    }

    private fun ensure(n: Int) {
        if (buf.size < n * channels) buf = buf.copyOf(max(n * channels, buf.size * 2))
    }

    /** Starts over (a new song that doesn't follow on, or a seek). */
    fun reset() {
        frames = 0
        pos = 0.0
        primed = false
    }

    private fun prime() {
        if (table.isEmpty()) build(0.95 * min(1.0, outRate / inRate))
        ensure(half + 4096)
        buf.fill(0f, 0, half * channels)
        frames = half
        pos = half.toDouble()
        primed = true
    }

    /** Adds [n] frames from [src] starting at frame [from]. */
    fun push(src: FloatArray, n: Int, from: Int = 0) {
        if (!primed) prime()
        ensure(frames + n)
        src.copyInto(buf, frames * channels, from * channels, (from + n) * channels)
        frames += n
    }

    /** The end of the stream: lets the last samples out. */
    fun drain() {
        if (!primed) return
        ensure(frames + half + 1)
        buf.fill(0f, frames * channels, (frames + half + 1) * channels)
        frames += half + 1
    }

    /** Output frames that are ready right now. */
    fun available(): Int {
        if (!primed) return 0
        val last = frames - half - 1
        if (pos > last) return 0
        return floor((last - pos) / step).toInt() + 1
    }

    /** Writes up to [max] frames to [dst] at frame [at]; returns how many. */
    fun pull(dst: FloatArray, max: Int, at: Int = 0): Int {
        if (!primed) return 0
        val ch = channels
        var n = 0
        var o = at * ch
        val last = frames - half - 1
        while (n < max && pos <= last) {
            val i0 = floor(pos).toInt()
            val f = (pos - i0) * PHASES
            val p = f.toInt()
            val t = (f - p).toFloat()
            val r0 = p * width
            val r1 = r0 + width
            val base = (i0 - half + 1) * ch
            for (c in 0 until ch) {
                var acc0 = 0f
                var acc1 = 0f
                var idx = base + c
                for (k in 0 until width) {
                    val x = buf[idx]
                    acc0 += x * table[r0 + k]
                    acc1 += x * table[r1 + k]
                    idx += ch
                }
                dst[o + c] = acc0 + (acc1 - acc0) * t
            }
            o += ch
            n++
            pos += step
        }
        // Drop what no future output needs.
        val keepFrom = floor(pos).toInt() - half
        if (keepFrom > 8192) {
            buf.copyInto(buf, 0, keepFrom * ch, frames * ch)
            frames -= keepFrom
            pos -= keepFrom
        }
        return n
    }

    private companion object {
        const val PHASES = 512
        const val ZERO_CROSSINGS = 64.0
        const val BETA = 11.0

        fun bessel0(x: Double): Double {
            var sum = 1.0
            var term = 1.0
            val q = x * x / 4
            var k = 1
            while (k < 200) {
                term *= q / (k.toDouble() * k)
                sum += term
                if (term < sum * 1e-17) break
                k++
            }
            return sum
        }
    }
}

/**
 * Changing a song's tempo without changing its pitch (Automix beat-matching, and the Speed setting): WSOLA, the
 * time-domain method SoundTouch uses. Short pieces of the song are joined where their waveforms line up best, so
 * the beat moves faster or slower but voices and instruments keep their pitch. At tempo 1 it puts the song back
 * together sample for sample. Interleaved float samples, any number of channels.
 */
class TimeStretch(val channels: Int, sampleRate: Int) {
    var tempo = 1.0

    private val seq = (sampleRate * 0.075).toInt()
    private val seek = (sampleRate * 0.020).toInt()
    private val ovl = (sampleRate * 0.008).toInt()
    private val mid = FloatArray(ovl * channels)
    private var midReady = false
    private var inBuf = FloatArray(channels * (seq + seek) * 4)
    private var inFrames = 0
    private var skipFract = 0.0
    private var lastOffset = 0
    private var out = FloatArray(channels * seq * 4)
    private var outFrames = 0
    private var outRead = 0

    fun reset() {
        inFrames = 0
        outFrames = 0
        outRead = 0
        skipFract = 0.0
        midReady = false
        lastOffset = 0
    }

    /** How much input is held back right now (frames), for working out where the song is. */
    val latencyFrames: Int get() = inFrames + (outFrames - outRead)

    fun push(src: FloatArray, n: Int, from: Int = 0) {
        val need = (inFrames + n) * channels
        if (inBuf.size < need) inBuf = inBuf.copyOf(max(need, inBuf.size * 2))
        src.copyInto(inBuf, inFrames * channels, from * channels, (from + n) * channels)
        inFrames += n
        process()
    }

    fun available(): Int = outFrames - outRead

    fun pull(dst: FloatArray, max: Int, at: Int = 0): Int {
        val n = min(max, outFrames - outRead)
        out.copyInto(dst, at * channels, outRead * channels, (outRead + n) * channels)
        outRead += n
        if (outRead == outFrames) { outRead = 0; outFrames = 0 }
        return n
    }

    /** The end of the song: lets everything held back out, continuing the song naturally. */
    fun drain() {
        if (midReady) {
            val off = min(lastOffset, max(0, inFrames - ovl))
            if (inFrames >= off + ovl) {
                writeOverlap(off)
                appendOut(inBuf, off + ovl, inFrames - off - ovl)
            } else {
                appendOut(mid, 0, ovl)
            }
        } else {
            appendOut(inBuf, 0, inFrames)
        }
        inFrames = 0
        midReady = false
    }

    private fun appendOut(src: FloatArray, from: Int, n: Int) {
        if (n <= 0) return
        if (outRead > 0) {
            out.copyInto(out, 0, outRead * channels, outFrames * channels)
            outFrames -= outRead
            outRead = 0
        }
        val need = (outFrames + n) * channels
        if (out.size < need) out = out.copyOf(max(need, out.size * 2))
        src.copyInto(out, outFrames * channels, from * channels, (from + n) * channels)
        outFrames += n
    }

    private fun writeOverlap(off: Int) {
        val ch = channels
        val need = (outFrames - outRead + ovl) * ch
        if (outRead > 0) {
            out.copyInto(out, 0, outRead * ch, outFrames * ch)
            outFrames -= outRead
            outRead = 0
        }
        if (out.size < need + ch) out = out.copyOf(max(need + ch, out.size * 2))
        var o = outFrames * ch
        for (i in 0 until ovl) {
            val w = i.toFloat() / ovl
            for (c in 0 until ch) {
                out[o + c] = mid[i * ch + c] * (1 - w) + inBuf[(off + i) * ch + c] * w
            }
            o += ch
        }
        outFrames += ovl
    }

    private fun bestOffset(): Int {
        val ch = channels
        fun score(off: Int): Double {
            var corr = 0.0
            var norm = 1e-9
            var i = off * ch
            var m = 0
            val end = ovl * ch
            while (m < end) {
                val x = inBuf[i]
                corr += x * mid[m]
                norm += x * x
                i++; m++
            }
            return corr / sqrt(norm)
        }
        // At tempo 1 the natural continuation scores best and the song comes back together exactly.
        var best = lastOffset.coerceIn(0, seek - 1)
        var bestScore = score(best)
        var o = 0
        while (o < seek) {
            val s = score(o)
            if (s > bestScore) { bestScore = s; best = o }
            o += 4
        }
        val lo = max(0, best - 3)
        val hi = min(seek - 1, best + 3)
        for (f in lo..hi) {
            val s = score(f)
            if (s > bestScore) { bestScore = s; best = f }
        }
        return best
    }

    private fun process() {
        val ch = channels
        while (true) {
            val skip = tempo * (seq - ovl)
            val req = max(skip.toInt() + ovl, seq) + seek
            if (inFrames < req) return
            if (!midReady) {
                // Start: the first piece goes straight out.
                appendOut(inBuf, 0, seq - ovl)
                inBuf.copyInto(mid, 0, (seq - ovl) * ch, seq * ch)
                midReady = true
                lastOffset = 0
                skipFract += skip
                val s = skipFract.toInt()
                skipFract -= s
                consume(s)
                continue
            }
            val off = bestOffset()
            writeOverlap(off)
            val body = seq - 2 * ovl
            appendOut(inBuf, off + ovl, body)
            inBuf.copyInto(mid, 0, (off + ovl + body) * ch, (off + ovl + body + ovl) * ch)
            skipFract += skip
            val s = skipFract.toInt()
            skipFract -= s
            // Where the natural continuation of [mid] will be after the skip.
            lastOffset = (off + seq - ovl - s).coerceIn(0, seek - 1)
            consume(s)
        }
    }

    private fun consume(n: Int) {
        val k = min(n, inFrames)
        inBuf.copyInto(inBuf, 0, k * channels, inFrames * channels)
        inFrames -= k
    }
}
