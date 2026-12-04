package com.andy.sonica.engine

import java.nio.ByteBuffer

/**
 * The Sonica C++ engine (libsonica.so), as Kotlin sees it: one `external fun` for each JNI function in
 * apps/android/jni/sonica_jni.cpp, with the same name and the same arguments in the same order.
 *
 * Most code should use [SoundChainNative], which wraps a chain handle with the same calls as the Kotlin
 * `SoundChain`. These raw functions are for when the wrapper is in the way.
 *
 * Loading: the library is loaded the first time anything here is touched. If it can't be (an ABI the APK has no
 * library for, or a library that doesn't match this file), [isAvailable] is false, [loadError] says why, and every
 * external function throws [UnsatisfiedLinkError]. The app can check [isAvailable] once and keep using the Kotlin
 * sound chain otherwise.
 *
 * Threads: the `chain*` calls for one handle (configure, process, flush, isTransparent, altered) must come from one
 * thread at a time, the one that plays the sound. [chainSetFx] may be called from any thread. [chainFree] only once
 * nothing can use the handle any more. The other functions may be called from any thread; [probe] blocks on the
 * disk, so not from the main thread.
 *
 * Nothing on the sound path allocates: ByteBuffers must be direct (as Media3's are) and FloatArrays are reached
 * without copying. Failures come back as negative [ERR_HANDLE].. codes instead of exceptions.
 */
object SonicaNative {

    // ---------- the settings array: the same layout as namespace S in sonica_jni.cpp ----------

    /** Bumped whenever the layout changes; the library's own number must match ([settingsLayout]). */
    const val S_VERSION = 1
    const val S_EQ_ON = 0
    /** How many of the bands/freqs/qs values are used. */
    const val S_BAND_COUNT = 1
    const val S_BASS = 2
    const val S_TREBLE = 3
    const val S_PREAMP = 4
    const val S_AUTO_HEADROOM = 5
    const val S_REPLAY_GAIN_DB = 6
    const val S_MONO = 7
    const val S_BALANCE = 8
    const val S_WIDTH = 9
    const val S_CROSSFEED = 10
    const val S_VOCALS = 11
    const val S_BIT_PERFECT = 12
    /** 1 when a headphone correction profile is in use (even one without filters: its preamp still counts). */
    const val S_CORRECTION_ON = 13
    const val S_CORRECTION_PREAMP = 14
    const val S_CORRECTION_COUNT = 15
    const val MAX_BANDS = 32
    const val MAX_FILTERS = 16
    const val S_BANDS = 16
    const val S_FREQS = S_BANDS + MAX_BANDS
    const val S_QS = S_FREQS + MAX_BANDS
    /** [MAX_FILTERS] groups of 4 floats: type ([FILTER_PK], [FILTER_LSC], [FILTER_HSC]), fc Hz, gain dB, q. */
    const val S_CORRECTION = S_QS + MAX_BANDS
    /** Floats in a settings array. */
    const val S_SIZE = S_CORRECTION + MAX_FILTERS * 4

    /** AutoEQ filter types: peaking ("PK"), low shelf ("LSC"), high shelf ("HSC"). */
    const val FILTER_PK = 0
    const val FILTER_LSC = 1
    const val FILTER_HSC = 2

    // ---------- error codes the process and configure calls return ----------

    /** No chain: the handle is 0 or was freed. */
    const val ERR_HANDLE = -1
    /** Channels not 1..8, or frames or a position negative. */
    const val ERR_ARGS = -2
    /** Not a direct ByteBuffer (or a missing array), or too small for the frames asked for. */
    const val ERR_BUFFER = -3
    /** Samples not on a 2-byte (16-bit) or 4-byte (float) boundary. */
    const val ERR_ALIGN = -4
    /** The visualizer array is shorter than the frames. */
    const val ERR_VIZ = -5

    /** Why the library couldn't be used, or null when it can. */
    val loadError: Throwable?

    val isAvailable: Boolean get() = loadError == null

    init {
        loadError = try {
            System.loadLibrary("sonica")
            val l = settingsLayout()
            val mine = intArrayOf(S_VERSION, S_SIZE, S_BANDS, S_FREQS, S_QS, S_CORRECTION, MAX_BANDS, MAX_FILTERS)
            check(l.contentEquals(mine)) {
                "libsonica.so settings layout ${l.contentToString()} doesn't match SonicaNative.kt ${mine.contentToString()}"
            }
            null
        } catch (t: Throwable) {
            t
        }
    }

    /** What a negative result code means, for an exception message. */
    fun describe(code: Int): String = when (code) {
        ERR_HANDLE -> "no sound chain (0 or already freed)"
        ERR_ARGS -> "channels must be 1..8, frames and positions 0 or more"
        ERR_BUFFER -> "buffer missing, not direct, or too small"
        ERR_ALIGN -> "samples not aligned to their size"
        ERR_VIZ -> "visualizer array shorter than the frames"
        else -> "error $code"
    }

    // ---------- the library ----------

    /** The engine's version, "0.1.0". */
    @JvmStatic external fun version(): String

    /** "sonica 0.1.0; ffmpeg 8.1.3; output miniaudio": what this library was built with. */
    @JvmStatic external fun buildInfo(): String

    /** The library's settings layout: version, size, bands, freqs, qs and correction offsets, max bands, max filters. */
    @JvmStatic external fun settingsLayout(): IntArray

    // ---------- presets and the EQ curve ----------

    /** How many built-in EQ presets there are. */
    @JvmStatic external fun presetCount(): Int

    /** Preset number [preset]'s name ("Rock"), or "" for a bad number. */
    @JvmStatic external fun presetName(preset: Int): String

    /** Preset number [preset]'s group ("Genre"), or "" for a bad number. */
    @JvmStatic external fun presetGroup(preset: Int): String

    /**
     * Preset number [preset] stretched to a [bandCount]-band EQ (10, 15 or 31), into [out] in dB. Returns the band
     * count, or -1 for a bad preset or band count or an [out] that is too short.
     */
    @JvmStatic external fun presetValues(preset: Int, bandCount: Int, out: FloatArray): Int

    /** How far "Prevent clipping" turns the sound down for these [settings] (0 or negative dB); NaN for a bad array. */
    @JvmStatic external fun guardDb(settings: FloatArray, sampleRate: Double): Float

    /**
     * The curve in dB at each frequency of [hz], into [out] (at least as long), for drawing it: [eq] the bands and
     * shelves, [correction] the headphone correction. Returns the points written, or -1 for bad arrays.
     */
    @JvmStatic external fun responseDb(
        settings: FloatArray, hz: FloatArray, out: FloatArray, sampleRate: Double, eq: Boolean, correction: Boolean,
    ): Int

    // ---------- the sound chain ----------

    /** A new sound chain; 0 if there was no memory. Free it with [chainFree]. */
    @JvmStatic external fun chainNew(): Long

    @JvmStatic external fun chainFree(handle: Long)

    /** New [settings] (an [S_SIZE] array) at [sampleRate]. Returns 0, [ERR_HANDLE] or [ERR_BUFFER]. */
    @JvmStatic external fun chainConfigure(handle: Long, settings: FloatArray, sampleRate: Double): Int

    /** Forgets the filters' memory (after a seek, or a song that doesn't follow on). */
    @JvmStatic external fun chainFlush(handle: Long)

    /**
     * Automix transition effects, from any thread: bass cut 0..1, high-pass Hz (0 off), echo send 0..1, echo time
     * in ms, dry 0..1 (the song itself; 0 = only its echo). The next process call picks them up.
     */
    @JvmStatic external fun chainSetFx(handle: Long, lowCut: Float, highpassHz: Float, echoSend: Float, echoMs: Float, dry: Float)

    /** Nothing to do for this many channels: samples can go through untouched (bit-perfect). */
    @JvmStatic external fun chainIsTransparent(handle: Long, channels: Int): Boolean

    /** True when the last process call changed the sound. */
    @JvmStatic external fun chainAltered(handle: Long): Boolean

    /**
     * The phone's sound path, what `EqProcessor.queueInput` does: [frames] frames of [channels]-channel interleaved
     * 16-bit samples in native byte order, from direct buffer [input] at byte [inPos] to direct buffer [output] at
     * byte [outPos]. When the chain has nothing to do (no [viz], not 4-channel stems) the bytes are copied untouched;
     * otherwise samples / 32768 go through the chain and come back as 16-bit, dithered only if the chain changed them.
     * [viz], when not null (at least [frames] long), gets the output's mid for each frame, for the visualizer.
     * Returns the output's channel count (2 for 4-channel karaoke stems, else [channels]), or an ERR_ code.
     * The buffers' positions are not touched.
     */
    @JvmStatic external fun chainProcessPcm16(
        handle: Long, input: ByteBuffer, inPos: Int, output: ByteBuffer, outPos: Int, channels: Int, frames: Int, viz: FloatArray?,
    ): Int

    /**
     * The same for float samples (native byte order), with no conversion and no dither. [input] and [output] may be
     * the same buffer at the same position, unless the input is 4-channel stems.
     */
    @JvmStatic external fun chainProcessFloat(
        handle: Long, input: ByteBuffer, inPos: Int, output: ByteBuffer, outPos: Int, channels: Int, frames: Int, viz: FloatArray?,
    ): Int

    /** The same for FloatArrays, with offsets in floats (the Kotlin `SoundChain.process` shape). */
    @JvmStatic external fun chainProcessFloatArray(
        handle: Long, input: FloatArray, inOff: Int, output: FloatArray, outOff: Int, channels: Int, frames: Int, viz: FloatArray?,
    ): Int

    // ---------- decoding ----------

    /**
     * What the engine's FFmpeg decoder makes of a song: a file path, or "pipe:<fd>" for an open file descriptor
     * (this FFmpeg build has no network). Reads the start of the file, so not on the main thread.
     * Returns "label\trate\tchannels\tdurationMs\tcodec\tbits\tkbps\tlossless", or "!" and why it can't be played.
     * [probeInfo] reads it.
     */
    @JvmStatic external fun probe(url: String): String

    /** What [probe] found. */
    data class ProbeInfo(
        /** "FLAC 24-bit 96 kHz", "MP3 320 kbps". */
        val label: String,
        val rate: Int,
        /** 2, or 4 for karaoke stems. */
        val channels: Int,
        val durationMs: Long,
        val codec: String,
        val bits: Int,
        val kbps: Int,
        val lossless: Boolean,
    )

    /** [probe], read. Throws [java.io.IOException] with the decoder's reason when the song can't be played. */
    fun probeInfo(url: String): ProbeInfo {
        val s = probe(url)
        if (s.startsWith("!")) throw java.io.IOException(s.substring(1))
        val p = s.split('\t')
        if (p.size < 8) throw java.io.IOException("Unexpected answer from the decoder: $s")
        return ProbeInfo(
            label = p[0], rate = p[1].toIntOrNull() ?: 0, channels = p[2].toIntOrNull() ?: 0,
            durationMs = p[3].toLongOrNull() ?: 0L, codec = p[4], bits = p[5].toIntOrNull() ?: 0,
            kbps = p[6].toIntOrNull() ?: 0, lossless = p[7] == "1",
        )
    }
}
