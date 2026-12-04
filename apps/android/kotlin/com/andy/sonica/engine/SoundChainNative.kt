package com.andy.sonica.engine

import java.nio.ByteBuffer
import java.nio.ByteOrder

/**
 * Everything the sound chain does, as the C++ engine takes it. The same fields, in the same order and with the same
 * defaults, as the app's `SoundSettings` (shared/common/com/andy/sonica/Dsp.kt), so the app maps one onto the other
 * in one line (see apps/android/README.md):
 *
 *     fun SoundSettings.toNative() = NativeSoundSettings(eqOn, bands, freqs, qs, bass, treble, preamp,
 *         correction?.let { c -> NativeCorrection(c.preamp, c.filters.map { NativeFilter(it.type, it.fc, it.gain, it.q) }) },
 *         autoHeadroom, replayGainDb, mono, balance, width, crossfeed, vocals, bitPerfect)
 *
 * Kept free of the app's own types so this file builds on its own.
 */
data class NativeSoundSettings(
    val eqOn: Boolean = false,
    val bands: FloatArray = FloatArray(10),
    val freqs: FloatArray = floatArrayOf(31f, 62f, 125f, 250f, 500f, 1000f, 2000f, 4000f, 8000f, 16000f),
    val qs: FloatArray = FloatArray(10) { 1.1f },
    val bass: Float = 0f,
    val treble: Float = 0f,
    val preamp: Float = 0f,
    /** Headphone correction (AutoEQ or an imported EQ file), already filtered for "on". */
    val correction: NativeCorrection? = null,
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
    /** For 4-channel karaoke stems (vocals split from the music): how loud the vocals are, 0 (gone) to 1 (as recorded). */
    val vocals: Float = 1f,
    /** Bit-perfect output: nothing is changed at all. */
    val bitPerfect: Boolean = false,
) {
    /** Writes these settings into [out] ([SonicaNative.S_SIZE] floats), the layout the library reads. */
    fun packInto(out: FloatArray): FloatArray {
        require(out.size >= SonicaNative.S_SIZE) { "settings array needs ${SonicaNative.S_SIZE} floats" }
        out.fill(0f)
        val n = minOf(bands.size, freqs.size, qs.size, SonicaNative.MAX_BANDS)
        out[SonicaNative.S_EQ_ON] = if (eqOn) 1f else 0f
        out[SonicaNative.S_BAND_COUNT] = n.toFloat()
        out[SonicaNative.S_BASS] = bass
        out[SonicaNative.S_TREBLE] = treble
        out[SonicaNative.S_PREAMP] = preamp
        out[SonicaNative.S_AUTO_HEADROOM] = if (autoHeadroom) 1f else 0f
        out[SonicaNative.S_REPLAY_GAIN_DB] = replayGainDb
        out[SonicaNative.S_MONO] = if (mono) 1f else 0f
        out[SonicaNative.S_BALANCE] = balance
        out[SonicaNative.S_WIDTH] = width
        out[SonicaNative.S_CROSSFEED] = if (crossfeed) 1f else 0f
        out[SonicaNative.S_VOCALS] = vocals
        out[SonicaNative.S_BIT_PERFECT] = if (bitPerfect) 1f else 0f
        System.arraycopy(bands, 0, out, SonicaNative.S_BANDS, n)
        System.arraycopy(freqs, 0, out, SonicaNative.S_FREQS, n)
        System.arraycopy(qs, 0, out, SonicaNative.S_QS, n)
        val c = correction
        if (c != null) {
            val m = minOf(c.filters.size, SonicaNative.MAX_FILTERS)
            out[SonicaNative.S_CORRECTION_ON] = 1f
            out[SonicaNative.S_CORRECTION_PREAMP] = c.preamp
            out[SonicaNative.S_CORRECTION_COUNT] = m.toFloat()
            for (i in 0 until m) {
                val f = c.filters[i]
                val o = SonicaNative.S_CORRECTION + i * 4
                out[o] = when (f.type) {
                    "LSC" -> SonicaNative.FILTER_LSC.toFloat()
                    "HSC" -> SonicaNative.FILTER_HSC.toFloat()
                    else -> SonicaNative.FILTER_PK.toFloat()
                }
                out[o + 1] = f.fc
                out[o + 2] = f.gain
                out[o + 3] = f.q
            }
        }
        return out
    }

    /** These settings as a new array, for [SonicaNative.guardDb] and [SonicaNative.responseDb]. */
    fun pack(): FloatArray = packInto(FloatArray(SonicaNative.S_SIZE))

    // FloatArray fields compare by identity in a data class; compare their contents instead.
    override fun equals(other: Any?): Boolean = other is NativeSoundSettings && pack().contentEquals(other.pack())
    override fun hashCode(): Int = pack().contentHashCode()
}

/** A headphone correction profile: like the app's `AutoEqFormat.Profile`, without the name and source. */
data class NativeCorrection(val preamp: Float, val filters: List<NativeFilter>)

/** One correction filter: [type] "PK" (peaking), "LSC" (low shelf) or "HSC" (high shelf), as AutoEQ writes them. */
data class NativeFilter(val type: String, val fc: Float, val gain: Float, val q: Float)

/**
 * The sound chain in the C++ engine, with the same calls as the Kotlin `SoundChain` (configure, process, flush,
 * isTransparent, altered and the Automix effects), plus the ByteBuffer calls a Media3 AudioProcessor needs.
 * Swapping it into the app's `EqProcessor` is: `SoundChain()` -> `SoundChainNative()`, and
 * `chain.configure(Eq.soundSettings(), sr)` -> `chain.configure(Eq.soundSettings().toNative(), sr)`.
 *
 * Threads: configure, process*, flush, isTransparent and altered from the thread that plays the sound; the effect
 * properties from any thread. [close] frees the native chain (the app's processors live as long as the app, so
 * they never need to).
 */
class SoundChainNative : AutoCloseable {
    @Volatile private var handle: Long = SonicaNative.chainNew().also { if (it == 0L) throw OutOfMemoryError("No memory for a sound chain") }
    private val packed = FloatArray(SonicaNative.S_SIZE)

    // Only for buffers Media3 never hands over (not direct, or not in the phone's byte order): staged through these.
    private var stageIn: ByteBuffer? = null
    private var stageOut: ByteBuffer? = null

    // ---------- Automix transition effects (the player sets these during a blend, from any thread) ----------
    @Volatile private var lowCut = 0f
    @Volatile private var highpassHz = 0f
    @Volatile private var echoSend = 0f
    @Volatile private var echoMs = 250f
    @Volatile private var dry = 1f

    /** 0 = full bass, 1 = bass gone (bass swap). */
    var fxLowCut: Float get() = lowCut; set(v) { lowCut = v; pushFx() }
    /** A high-pass sweeping up through the song (filter sweep); 0 = off. */
    var fxHighpassHz: Float get() = highpassHz; set(v) { highpassHz = v; pushFx() }
    /** How much of the song feeds the echo (echo out), and the echo's time. */
    var fxEchoSend: Float get() = echoSend; set(v) { echoSend = v; pushFx() }
    var fxEchoMs: Float get() = echoMs; set(v) { echoMs = v; pushFx() }
    /** The song itself (1) or only its echo (0). */
    var fxDry: Float get() = dry; set(v) { dry = v; pushFx() }

    /** All effects off (the echo time stays), as `SoundChain.resetFx`: one update for the library. */
    fun resetFx() {
        lowCut = 0f
        highpassHz = 0f
        echoSend = 0f
        dry = 1f
        pushFx()
    }

    /** Hands the current five values to the library (it takes them at the start of its next buffer). */
    @Synchronized private fun pushFx() {
        val h = handle
        if (h != 0L) SonicaNative.chainSetFx(h, lowCut, highpassHz, echoSend, echoMs, dry)
    }

    // ---------- the chain ----------

    fun configure(s: NativeSoundSettings, sampleRate: Double) {
        s.packInto(packed)
        configurePacked(packed, sampleRate)
    }

    /** Settings already packed ([NativeSoundSettings.packInto]): no allocation at all. */
    fun configurePacked(settings: FloatArray, sampleRate: Double) = check(SonicaNative.chainConfigure(live(), settings, sampleRate))

    /** Forgets the filters' memory (after a seek, or a new song that doesn't follow on). */
    fun flush() = SonicaNative.chainFlush(live())

    /** Nothing to do for this many channels: the samples can go through untouched. */
    fun isTransparent(channels: Int): Boolean = SonicaNative.chainIsTransparent(live(), channels)

    /** True when the last process call changed the sound (so going back to integers needs dither). */
    val altered: Boolean get() = SonicaNative.chainAltered(live())

    /**
     * As `SoundChain.process`: [frames] frames of [inCh]-channel interleaved floats from [input] into [out] (which may
     * be [input] when the channel count doesn't change). Returns the output's channel count: 2 for 4-channel stems.
     */
    fun process(input: FloatArray, inCh: Int, frames: Int, out: FloatArray): Int =
        check(SonicaNative.chainProcessFloatArray(live(), input, 0, out, 0, inCh, frames, null))

    /**
     * What `EqProcessor.queueInput` does with a buffer: 16-bit samples from [input] (position to limit) through the
     * chain into [output] at its position, dithered back to 16-bit only when the chain changed them, or copied
     * untouched when there is nothing to do. [input] ends at its limit, [output]'s position moves past what was
     * written (flip it afterwards, as usual). [viz], when given, gets the output's mid for each frame (at least as
     * many floats as frames). Returns the output's channel count (2 for 4-channel stems, else [channels]).
     */
    fun processPcm16(input: ByteBuffer, output: ByteBuffer, channels: Int, viz: FloatArray? = null): Int =
        processBuffers(input, output, channels, viz, 2)

    /** The same for float samples: no conversion, no dither. */
    fun processFloat(input: ByteBuffer, output: ByteBuffer, channels: Int, viz: FloatArray? = null): Int =
        processBuffers(input, output, channels, viz, 4)

    private fun processBuffers(input: ByteBuffer, output: ByteBuffer, channels: Int, viz: FloatArray?, size: Int): Int {
        require(channels in 1..8) { "channels must be 1..8" }
        val frames = input.remaining() / (channels * size)
        val outCh = if (channels == 4) 2 else channels
        val inBytes = frames * channels * size
        val outBytes = frames * outCh * size
        val native = ByteOrder.nativeOrder()

        var src = input
        var srcPos = input.position()
        if (!input.isDirect || input.order() != native) {
            src = stage(stageIn, inBytes).also { stageIn = it }
            copySamples(input, input.position(), src, 0, inBytes, size)
            srcPos = 0
        }
        val direct = output.isDirect && output.order() == native
        val dst = if (direct) output else stage(stageOut, outBytes).also { stageOut = it }
        val dstPos = if (direct) output.position() else 0
        require(output.remaining() >= outBytes) { "output has room for ${output.remaining()} bytes, needs $outBytes" }

        val ch = check(
            if (size == 2) SonicaNative.chainProcessPcm16(live(), src, srcPos, dst, dstPos, channels, frames, viz)
            else SonicaNative.chainProcessFloat(live(), src, srcPos, dst, dstPos, channels, frames, viz),
        )
        if (!direct) copySamples(dst, 0, output, output.position(), outBytes, size)
        input.position(input.limit())
        output.position(output.position() + frames * ch * size)
        return ch
    }

    private fun stage(old: ByteBuffer?, bytes: Int): ByteBuffer =
        if (old != null && old.capacity() >= bytes) old
        else ByteBuffer.allocateDirect(maxOf(bytes, 16384)).order(ByteOrder.nativeOrder())

    /** Sample by sample, so each buffer's own byte order is respected. */
    private fun copySamples(from: ByteBuffer, fromPos: Int, to: ByteBuffer, toPos: Int, bytes: Int, size: Int) {
        var i = 0
        if (size == 2) {
            while (i < bytes) { to.putShort(toPos + i, from.getShort(fromPos + i)); i += 2 }
        } else {
            while (i < bytes) { to.putFloat(toPos + i, from.getFloat(fromPos + i)); i += 4 }
        }
    }

    /** Frees the native chain. Using it afterwards throws. */
    @Synchronized override fun close() {
        val h = handle
        handle = 0L
        if (h != 0L) SonicaNative.chainFree(h)
    }

    private fun live(): Long = handle.also { check(it != 0L) { "SoundChainNative used after close()" } }

    private fun check(code: Int): Int {
        if (code < 0) throw IllegalStateException("libsonica: ${SonicaNative.describe(code)}")
        return code
    }
}
