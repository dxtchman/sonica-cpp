// Checks libsonica's JNI layer on the computer's own JVM, against the ORIGINAL Kotlin sound code
// (tests/reference/kotlin/original, copied unchanged from the Sonica app).
//
// The Android app's EqProcessor (app/src/main/java/com/andy/sonica/Equalizer.kt) is copied below step for step,
// minus Media3, as KotlinEqProcessor. The same 16-bit buffers go through it and through SoundChainNative
// (SonicaNative.kt -> sonica_jni.cpp -> the C++ engine), and every output byte and every visualizer value must be
// the same. Also checked: the float paths, the Automix effects over time, flushes and settings changes mid-song,
// karaoke stems, headphone correction, presets, the guard, the EQ curve, the error codes, and the decoder probe.
//
// Usage: run.sh (builds the host library, compiles this with the Kotlin compiler and runs it).
package com.andy.sonica.engine.hosttest

import com.andy.sonica.AutoEqFormat
import com.andy.sonica.Dither
import com.andy.sonica.EqMath
import com.andy.sonica.SoundChain
import com.andy.sonica.SoundSettings
import com.andy.sonica.engine.NativeCorrection
import com.andy.sonica.engine.NativeFilter
import com.andy.sonica.engine.NativeSoundSettings
import com.andy.sonica.engine.SonicaNative
import com.andy.sonica.engine.SoundChainNative
import java.io.File
import java.nio.ByteBuffer
import java.nio.ByteOrder
import kotlin.math.PI
import kotlin.math.sin
import kotlin.system.exitProcess

var failures = 0
var checks = 0

fun ok(what: String) { checks++; println("ok    $what") }
fun fail(what: String) { checks++; failures++; println("FAIL  $what") }
fun expect(cond: Boolean, what: String) = if (cond) ok(what) else fail(what)

/** The app's mapping, as README.md shows it. */
fun SoundSettings.toNative() = NativeSoundSettings(
    eqOn, bands, freqs, qs, bass, treble, preamp,
    correction?.let { c -> NativeCorrection(c.preamp, c.filters.map { NativeFilter(it.type, it.fc, it.gain, it.q) }) },
    autoHeadroom, replayGainDb, mono, balance, width, crossfeed, vocals, bitPerfect,
)

/** EqProcessor.queueInput from Equalizer.kt, without Media3: the same steps in the same order. */
class KotlinEqProcessor(private val feedsVisualizer: Boolean) {
    val chain = SoundChain()
    private val dither = Dither()
    private var vizSkip = false
    private var inBuf = FloatArray(0)
    private var outBuf = FloatArray(0)
    val viz = ArrayList<Float>()

    fun queueInput(input: ShortArray, inCh: Int): ShortArray {
        val stems = inCh == 4
        val vizOn = feedsVisualizer
        if (!stems && !vizOn && chain.isTransparent(inCh)) return input.copyOf()
        val frames = input.size / inCh
        val n = frames * inCh
        if (inBuf.size < n) inBuf = FloatArray(n)
        if (outBuf.size < n) outBuf = FloatArray(n)
        for (i in 0 until n) inBuf[i] = input[i] / 32768f
        val ch = chain.process(inBuf, inCh, frames, outBuf)
        val dith = chain.altered
        val out = ShortArray(frames * ch) { dither.to16(outBuf[it], dith) }
        if (vizOn) {
            var i = 0
            for (f in 0 until frames) {
                vizSkip = !vizSkip
                if (vizSkip) viz.add(if (ch >= 2) (outBuf[i] + outBuf[i + 1]) * 0.5f else outBuf[i])
                i += ch
            }
        }
        return out
    }
}

/** The same through the C++ engine, the way the app's EqProcessor would call it. */
class NativeEqProcessor(private val feedsVisualizer: Boolean) {
    val chain = SoundChainNative()
    private var vizSkip = false
    private var vizBuf = FloatArray(0)
    val viz = ArrayList<Float>()
    private var inBuf = ByteBuffer.allocateDirect(0)
    private var outBuf = ByteBuffer.allocateDirect(0)

    fun queueInput(input: ShortArray, inCh: Int): ShortArray {
        val bytes = input.size * 2
        if (inBuf.capacity() < bytes) inBuf = ByteBuffer.allocateDirect(bytes).order(ByteOrder.nativeOrder())
        if (outBuf.capacity() < bytes) outBuf = ByteBuffer.allocateDirect(bytes).order(ByteOrder.nativeOrder())
        inBuf.clear(); inBuf.asShortBuffer().put(input); inBuf.limit(bytes)
        outBuf.clear()
        val frames = input.size / inCh
        if (feedsVisualizer && vizBuf.size < frames) vizBuf = FloatArray(frames)
        val ch = chain.processPcm16(inBuf, outBuf, inCh, if (feedsVisualizer) vizBuf else null)
        check(inBuf.position() == inBuf.limit())
        outBuf.flip()
        val out = ShortArray(outBuf.remaining() / 2)
        outBuf.asShortBuffer().get(out)
        check(out.size == frames * ch)
        if (feedsVisualizer) {
            for (f in 0 until frames) {
                vizSkip = !vizSkip
                if (vizSkip) viz.add(vizBuf[f])
            }
        }
        return out
    }
}

/** A test song: a few sines, some noise and a loud stretch that makes the limiter work. Same every run. */
fun signal(frames: Int, ch: Int, sr: Int, seed: Int): ShortArray {
    var rng = seed
    val out = ShortArray(frames * ch)
    for (f in 0 until frames) {
        val t = f.toDouble() / sr
        val loud = if ((f / (sr / 4)) % 3 == 2) 1.0 else 0.45
        for (c in 0 until ch) {
            rng = rng * 1103515245 + 12345
            val noise = ((rng ushr 8) and 0xFFFF) / 65536.0 - 0.5
            val v = loud * (0.5 * sin(2 * PI * (110.0 + 37 * c) * t) + 0.3 * sin(2 * PI * 2500.0 * t + c) + 0.15 * noise)
            out[f * ch + c] = (v * 32767).toInt().coerceIn(-32768, 32767).toShort()
        }
    }
    return out
}

/** Buffer sizes that change all the time, as decoders' do. */
val blockSizes = intArrayOf(4096, 1, 7, 512, 1000, 2048, 333, 4608, 64, 8192)

fun profile(preamp: Float, filters: List<AutoEqFormat.Filter>) = AutoEqFormat.Profile("test", "test", preamp, filters)

val correction = profile(-6.2f, listOf(
    AutoEqFormat.Filter("LSC", 105f, 5.5f, 0.71f),
    AutoEqFormat.Filter("PK", 180f, -3.1f, 0.9f),
    AutoEqFormat.Filter("PK", 2900f, 4.4f, 2.2f),
    AutoEqFormat.Filter("PK", 6100f, -5.0f, 4.0f),
    AutoEqFormat.Filter("HSC", 10000f, -2.5f, 0.71f),
))

fun preset(name: String, n: Int) = EqMath.presetFor(EqMath.builtIn.first { it.name == name }.values, n)

/** The settings cases. */
val cases: List<Triple<String, SoundSettings, Int>> = listOf(
    Triple("defaults (nothing to do)", SoundSettings(), 2),
    Triple("EQ Rock 10 bands, bass, treble, preamp", SoundSettings(eqOn = true, bands = preset("Rock", 10), bass = 3f, treble = -2f, preamp = 1.5f), 2),
    Triple("EQ 31 bands, Prevent clipping off, ReplayGain -6", SoundSettings(
        eqOn = true, bands = preset("Trap", 31), freqs = EqMath.defaultFreqsFor(31), qs = FloatArray(31) { EqMath.defaultQ(31) },
        autoHeadroom = false, replayGainDb = -6f), 2),
    Triple("EQ 15 bands, moved frequencies and widths", SoundSettings(
        eqOn = true, bands = preset("Vocal", 15), freqs = EqMath.defaultFreqsFor(15).map { it * 1.07f }.toFloatArray(),
        qs = FloatArray(15) { 0.6f + it * 0.2f }), 2),
    Triple("headphone correction, EQ off", SoundSettings(correction = correction), 2),
    Triple("headphone correction + EQ, Prevent clipping off", SoundSettings(eqOn = true, bands = preset("Pop", 10), correction = correction, autoHeadroom = false), 2),
    Triple("correction with no filters (its preamp only)", SoundSettings(correction = profile(-4f, emptyList()), autoHeadroom = false), 2),
    Triple("mono, balance, width, crossfeed", SoundSettings(mono = false, balance = 0.3f, width = 1.6f, crossfeed = true), 2),
    Triple("mono on", SoundSettings(mono = true, balance = -0.5f), 2),
    Triple("karaoke stems, vocals 0.3, EQ", SoundSettings(eqOn = true, bands = preset("Rock", 10), vocals = 0.3f), 4),
    Triple("karaoke stems, vocals 1", SoundSettings(), 4),
    Triple("bit-perfect with the EQ on (nothing changed)", SoundSettings(eqOn = true, bands = preset("Rock", 10), bitPerfect = true), 2),
    Triple("mono song, EQ", SoundSettings(eqOn = true, bands = preset("Metal", 10), width = 1.8f), 1),
    Triple("5.1 song, EQ and ReplayGain +4", SoundSettings(eqOn = true, bands = preset("Hip-hop", 10), replayGainDb = 4f), 6),
)

fun compareStream(name: String, s: SoundSettings, ch: Int, sr: Int, viz: Boolean, script: ((Int, KotlinEqProcessor, NativeEqProcessor) -> Unit)? = null) {
    val k = KotlinEqProcessor(viz)
    val n = NativeEqProcessor(viz)
    k.chain.configure(s, sr.toDouble())
    n.chain.configure(s.toNative(), sr.toDouble())
    val song = signal(sr * 3, ch, sr, 0x5EED + ch)
    var pos = 0
    var block = 0
    var bytes = 0L
    var firstDiff = -1L
    while (pos < song.size / ch) {
        script?.invoke(block, k, n)
        val frames = minOf(blockSizes[block % blockSizes.size], song.size / ch - pos)
        val buf = song.copyOfRange(pos * ch, (pos + frames) * ch)
        val a = k.queueInput(buf, ch)
        val b = n.queueInput(buf, ch)
        if (firstDiff < 0 && !a.contentEquals(b)) {
            val i = a.indices.firstOrNull { it >= b.size || a[it] != b[it] } ?: minOf(a.size, b.size)
            firstDiff = bytes / 2 + i
        }
        bytes += a.size * 2L
        pos += frames
        block++
    }
    val vizSame = k.viz.size == n.viz.size && k.viz.indices.all { k.viz[it].toRawBits() == n.viz[it].toRawBits() }
    val label = "pcm16 $name, ${ch}ch ${sr / 1000.0} kHz${if (viz) ", visualizer" else ""}: $bytes bytes"
    when {
        firstDiff >= 0 -> fail("$label differ from sample $firstDiff")
        !vizSame -> fail("$label same, visualizer values differ (${k.viz.size} vs ${n.viz.size})")
        else -> ok("$label identical${if (viz) ", ${k.viz.size} visualizer values identical" else ""}")
    }
    n.chain.close()
}

fun floatPaths(name: String, s: SoundSettings, ch: Int, sr: Int) {
    val k = SoundChain().apply { configure(s, sr.toDouble()) }
    val viaBuffer = SoundChainNative().apply { configure(s.toNative(), sr.toDouble()) }
    val viaArray = SoundChainNative().apply { configure(s.toNative(), sr.toDouble()) }
    val song = signal(sr * 2, ch, sr, 77 + ch)
    val outCh = if (ch == 4) 2 else ch
    var pos = 0
    var block = 0
    var same = true
    var count = 0L
    while (pos < song.size / ch) {
        val frames = minOf(blockSizes[block % blockSizes.size], song.size / ch - pos)
        val input = FloatArray(frames * ch) { song[pos * ch + it] / 32768f }
        val kOut = FloatArray(frames * ch)
        val kc = k.process(input, ch, frames, kOut)
        // FloatArray, in place when the channel count stays the same (the Kotlin chain allows that too).
        val arr = input.copyOf()
        val arrOut = if (ch == 4) FloatArray(frames * outCh) else arr
        val ac = viaArray.process(arr, ch, frames, arrOut)
        // Direct ByteBuffer, in place too.
        val bb = ByteBuffer.allocateDirect(frames * ch * 4).order(ByteOrder.nativeOrder())
        bb.asFloatBuffer().put(input)
        val ob = if (ch == 4) ByteBuffer.allocateDirect(frames * outCh * 4).order(ByteOrder.nativeOrder()) else bb.duplicate().order(ByteOrder.nativeOrder())
        ob.clear()
        val bc = viaBuffer.processFloat(bb, ob, ch, null)
        ob.flip()
        val bOut = FloatArray(frames * bc).also { ob.asFloatBuffer().get(it) }
        if (kc != ac || kc != bc) same = false
        for (i in 0 until frames * kc) {
            val r = kOut[i].toRawBits()
            if (r != arrOut[i].toRawBits() || r != bOut[i].toRawBits()) { same = false; break }
        }
        count += frames * kc
        pos += frames
        block++
    }
    expect(same, "float $name, ${ch}ch: $count samples identical (FloatArray in place, direct ByteBuffer in place)")
    viaBuffer.close(); viaArray.close()
}

fun main(args: Array<String>) {
    if (!SonicaNative.isAvailable) {
        println("FAIL  library not loaded: ${SonicaNative.loadError}")
        exitProcess(1)
    }
    println("libsonica ${SonicaNative.version()} (${SonicaNative.buildInfo()})")
    expect(SonicaNative.settingsLayout().size == 8, "settings layout matches SonicaNative.kt (S_SIZE ${SonicaNative.S_SIZE})")

    // ---------- the phone's sound path, against EqProcessor ----------
    for ((name, s, ch) in cases) compareStream(name, s, ch, 44100, viz = false)
    compareStream("EQ Rock", cases[1].second, 2, 48000, viz = false)
    compareStream("EQ 31 bands", cases[2].second, 2, 96000, viz = false)
    compareStream("headphone correction + EQ", cases[5].second, 2, 96000, viz = false)
    compareStream("defaults (flat, but processed for the visualizer)", SoundSettings(), 2, 44100, viz = true)
    compareStream("EQ Rock", cases[1].second, 2, 44100, viz = true)
    compareStream("karaoke stems", cases[9].second, 4, 44100, viz = true)
    compareStream("mono song", cases[12].second, 1, 44100, viz = true)

    // Automix: a bass swap, a filter sweep, an echo-out with the dry signal fading, then everything reset; the echo
    // tail rings on after the send stops. Effects change between buffers, as the blend timer does in the app.
    val fxScript: (Int, KotlinEqProcessor, NativeEqProcessor) -> Unit = { b, k, n ->
        val x = b / 40f
        when {
            b in 5..40 -> { k.chain.fxLowCut = x; n.chain.fxLowCut = x }
            b in 41..80 -> {
                val hp = (30.0 * Math.pow(2000.0 / 30.0, ((b - 41) / 40.0))).toFloat()
                k.chain.fxHighpassHz = hp; n.chain.fxHighpassHz = hp
            }
            b == 81 -> { k.chain.fxEchoMs = 375f; n.chain.fxEchoMs = 375f; k.chain.fxEchoSend = 1f; n.chain.fxEchoSend = 1f }
            b in 82..100 -> { val d = 1f - ((b - 82) / 18f).coerceIn(0f, 1f); k.chain.fxDry = d; n.chain.fxDry = d }
            b == 101 -> { k.chain.fxEchoSend = 0f; n.chain.fxEchoSend = 0f }
            b == 140 -> { k.chain.resetFx(); n.chain.resetFx() }
        }
    }
    compareStream("Automix effects over time", cases[1].second, 2, 44100, viz = false, script = fxScript)
    compareStream("Automix effects over time, flat EQ", SoundSettings(), 2, 44100, viz = false, script = fxScript)

    // A seek (flush) and settings that change mid-song (ReplayGain of the next song, the EQ switched on and off).
    compareStream("flush and new settings mid-song", SoundSettings(), 2, 44100, viz = false) { b, k, n ->
        val s = when (b % 30) {
            10 -> SoundSettings(eqOn = true, bands = preset("Rock", 10), replayGainDb = -3f)
            20 -> SoundSettings(eqOn = true, bands = preset("Rock", 10), replayGainDb = 2f, correction = correction)
            0 -> SoundSettings()
            else -> null
        }
        if (s != null) { k.chain.configure(s, 44100.0); n.chain.configure(s.toNative(), 44100.0) }
        if (b % 17 == 16) { k.chain.flush(); n.chain.flush() }
    }

    // ---------- float paths, against SoundChain.process ----------
    for ((name, s, ch) in cases) floatPaths(name, s, ch, 44100)

    // ---------- isTransparent and altered, against SoundChain, with and without an effect ----------
    var flagsSame = true
    for ((_, s, ch) in cases) for (fx in listOf(false, true)) {
        val k = SoundChain().apply { configure(s, 44100.0) }
        val n = SoundChainNative().apply { configure(s.toNative(), 44100.0) }
        if (fx) { k.fxLowCut = 0.5f; n.fxLowCut = 0.5f }
        val buf = FloatArray(256 * ch) { ((it * 37) % 200 - 100) / 150f }
        if (k.isTransparent(ch) != n.isTransparent(ch)) flagsSame = false
        k.process(buf.copyOf(), ch, 256, FloatArray(256 * ch))
        n.process(buf.copyOf(), ch, 256, FloatArray(256 * ch))
        if (k.altered != n.altered) flagsSame = false
        n.close()
    }
    expect(flagsSame, "isTransparent and altered agree with SoundChain for every case, with and without an effect")

    // ---------- presets, guard, curve ----------
    expect(SonicaNative.presetCount() == EqMath.builtIn.size, "preset count ${SonicaNative.presetCount()}")
    var presetsSame = true
    val vals = FloatArray(32)
    for ((i, p) in EqMath.builtIn.withIndex()) {
        if (SonicaNative.presetName(i) != p.name || SonicaNative.presetGroup(i) != p.group) presetsSame = false
        for (n in intArrayOf(10, 15, 31)) {
            val got = SonicaNative.presetValues(i, n, vals)
            val want = EqMath.presetFor(p.values, n)
            if (got != n || (0 until n).any { vals[it].toRawBits() != want[it].toRawBits() }) presetsSame = false
        }
    }
    expect(presetsSame, "preset names, groups and values at 10/15/31 bands identical")
    expect(SonicaNative.presetValues(-1, 10, vals) == -1 && SonicaNative.presetValues(0, 12, vals) == -1 && SonicaNative.presetName(999) == "",
        "bad preset numbers and band counts refused")

    var guardSame = true
    var curveSame = true
    val hz = FloatArray(200) { (20.0 * Math.pow(1000.0, it / 199.0)).toFloat() }
    val curve = FloatArray(200)
    for ((_, s, _) in cases) for (sr in doubleArrayOf(44100.0, 48000.0, 96000.0)) {
        val packed = s.toNative().pack()
        if (SonicaNative.guardDb(packed, sr).toRawBits() != EqMath.guardDb(s, sr).toRawBits()) guardSame = false
        for ((eq, corr) in listOf(true to true, true to false, false to true)) {
            SonicaNative.responseDb(packed, hz, curve, sr, eq, corr)
            val want = EqMath.responseDb(s, hz, sr, eq, corr)
            if ((hz.indices).any { curve[it].toRawBits() != want[it].toRawBits() }) curveSame = false
        }
    }
    expect(guardSame, "guard dB identical for every case at 44.1/48/96 kHz")
    expect(curveSame, "EQ curve identical for every case, rate and eq/correction switch")

    // ---------- errors come back as codes, not crashes ----------
    val h = SonicaNative.chainNew()
    val d = ByteBuffer.allocateDirect(64).order(ByteOrder.nativeOrder())
    val heap = ByteBuffer.allocate(64)
    expect(SonicaNative.chainProcessPcm16(0L, d, 0, d, 0, 2, 4, null) == SonicaNative.ERR_HANDLE, "handle 0 -> ERR_HANDLE")
    expect(SonicaNative.chainProcessPcm16(h, d, 0, d, 0, 9, 4, null) == SonicaNative.ERR_ARGS, "9 channels -> ERR_ARGS")
    expect(SonicaNative.chainProcessPcm16(h, heap, 0, d, 0, 2, 4, null) == SonicaNative.ERR_BUFFER, "heap ByteBuffer -> ERR_BUFFER")
    expect(SonicaNative.chainProcessPcm16(h, d, 0, d, 0, 2, 17, null) == SonicaNative.ERR_BUFFER, "too many frames for the buffer -> ERR_BUFFER")
    expect(SonicaNative.chainProcessFloat(h, d, 2, d, 2, 2, 4, null) == SonicaNative.ERR_ALIGN, "floats off their boundary -> ERR_ALIGN")
    expect(SonicaNative.chainProcessPcm16(h, d, 0, d, 0, 2, 4, FloatArray(3)) == SonicaNative.ERR_VIZ, "short visualizer array -> ERR_VIZ")
    expect(SonicaNative.chainConfigure(h, FloatArray(10), 44100.0) == SonicaNative.ERR_BUFFER, "short settings array -> ERR_BUFFER")
    expect(SonicaNative.guardDb(FloatArray(10), 44100.0).isNaN(), "guardDb of a short array -> NaN")
    SonicaNative.chainFree(h)

    // The wrapper stages buffers Media3 never hands over (heap, big-endian) and gives the same result.
    run {
        val s = cases[1].second
        val a = SoundChainNative().apply { configure(s.toNative(), 44100.0) }
        val b = SoundChainNative().apply { configure(s.toNative(), 44100.0) }
        val song = signal(4096, 2, 44100, 9)
        val di = ByteBuffer.allocateDirect(song.size * 2).order(ByteOrder.nativeOrder()).also { it.asShortBuffer().put(song) }
        val dout = ByteBuffer.allocateDirect(song.size * 2).order(ByteOrder.nativeOrder())
        val hi = ByteBuffer.allocate(song.size * 2).order(ByteOrder.BIG_ENDIAN).also { it.asShortBuffer().put(song) }
        val hout = ByteBuffer.allocate(song.size * 2).order(ByteOrder.BIG_ENDIAN)
        a.processPcm16(di, dout, 2); b.processPcm16(hi, hout, 2)
        dout.flip(); hout.flip()
        val x = ShortArray(song.size).also { dout.asShortBuffer().get(it) }
        val y = ShortArray(song.size).also { hout.asShortBuffer().get(it) }
        expect(x.contentEquals(y), "heap big-endian buffers through the wrapper = direct buffers")
        a.close(); b.close()
        val threw = try { a.flush(); false } catch (e: IllegalStateException) { true }
        expect(threw, "using a closed chain throws instead of crashing")
    }

    // ---------- the decoder ----------
    val audio = args.firstOrNull()?.let(::File)
    if (audio != null && audio.isDirectory) {
        audio.listFiles()?.filter { it.isFile }?.sortedBy { it.name }?.forEach { f ->
            val r = runCatching { SonicaNative.probeInfo(f.path) }
            r.onSuccess { expect(it.rate > 0 && it.channels > 0 && it.durationMs > 0, "probe ${f.name}: ${it.label}, ${it.channels}ch, ${it.durationMs} ms") }
            r.onFailure { fail("probe ${f.name}: ${it.message}") }
        }
    }
    val missing = runCatching { SonicaNative.probeInfo("/nonexistent/song 🎵.flac") }
    expect(missing.isFailure && missing.exceptionOrNull() is java.io.IOException, "probe of a missing file: ${missing.exceptionOrNull()?.message}")

    println()
    println(if (failures == 0) "all $checks checks passed" else "$failures of $checks checks FAILED")
    exitProcess(if (failures == 0) 0 else 1)
}
