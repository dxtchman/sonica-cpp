// Runs the ORIGINAL Kotlin sound code (tests/reference/kotlin/original, copied unchanged from the Sonica app) on
// fixed test signals and writes what it produces into tests/golden. The C++ test (tests/dsp_golden_test.cpp)
// runs the C++ translation on the same signals and must produce the same numbers.
//
// Usage: GoldenGen <golden dir>   (tests/reference/kotlin/generate.sh compiles and runs it)
package com.andy.sonica.golden

import com.andy.sonica.AutoEqFormat
import com.andy.sonica.Biquad
import com.andy.sonica.Dither
import com.andy.sonica.EqMath
import com.andy.sonica.Resampler
import com.andy.sonica.SoundChain
import com.andy.sonica.SoundSettings
import java.io.File
import java.nio.ByteBuffer
import java.nio.ByteOrder
import kotlin.math.PI
import kotlin.math.min
import kotlin.math.pow
import kotlin.math.sin

const val FRAMES = 16384
const val BLOCK = 512

lateinit var dir: File
val manifest = StringBuilder()
val text = StringBuilder()

fun writeF32(name: String, data: FloatArray, channels: Int) {
    val bb = ByteBuffer.allocate(data.size * 4).order(ByteOrder.LITTLE_ENDIAN)
    for (v in data) bb.putFloat(v)
    File(dir, name).writeBytes(bb.array())
    manifest.append("$name f32 $channels ${data.size / channels}\n")
}

fun writeI32(name: String, data: IntArray) {
    val bb = ByteBuffer.allocate(data.size * 4).order(ByteOrder.LITTLE_ENDIAN)
    for (v in data) bb.putInt(v)
    File(dir, name).writeBytes(bb.array())
    manifest.append("$name i32 1 ${data.size}\n")
}

fun num(key: String, vararg v: Double) { text.append(key).append("\tN\t").append(v.joinToString(" ")).append('\n') }
fun numF(key: String, v: FloatArray) { text.append(key).append("\tN\t").append(v.joinToString(" ")).append('\n') }
fun str(key: String, s: String) { text.append(key).append("\tS\t").append(s).append('\n') }

/** Tones low, middle and high, a sweep, noise and clicks: something everywhere the EQ works. */
fun tone(c: Int, n: Int, seedNoise: Float): Double {
    val t = n / 44100.0
    val sweepPhase = 2 * PI * (20.0 * t + 18000.0 * t * t * t / (3 * 0.37 * 0.37))
    return 0.28 * sin(2 * PI * (55.0 + 10 * c) * t) +
        0.18 * sin(2 * PI * (1000.0 + 150 * c) * t) +
        0.09 * sin(2 * PI * (9000.0 + 500 * c) * t) +
        0.07 * sin(sweepPhase) +
        0.06 * seedNoise +
        (if (n % 4000 == 100 + c) 0.45 else 0.0)
}

fun makeSignal(ch: Int, vocalsFrom: Int = 99): FloatArray {
    val out = FloatArray(FRAMES * ch)
    var x = 0x12345678
    for (n in 0 until FRAMES) for (c in 0 until ch) {
        x = x xor (x shl 13); x = x xor (x ushr 17); x = x xor (x shl 5)
        val noise = ((x.toLong() and 0xFFFFFFFFL) / 4294967296.0 - 0.5).toFloat() * 2f
        val v = if (c >= vocalsFrom) {
            val t = n / 44100.0
            0.25 * sin(2 * PI * (220.0 + 110 * (c - vocalsFrom)) * t) + 0.12 * sin(2 * PI * 3100.0 * t) * sin(2 * PI * 4.0 * t)
        } else tone(c, n, noise)
        out[n * ch + c] = v.toFloat()
    }
    return out
}

fun makeProfile() = AutoEqFormat.Profile(
    "Demo", "test", -6f,
    listOf(
        AutoEqFormat.Filter("LSC", 105f, 6f, 0.7f),
        AutoEqFormat.Filter("PK", 2000f, -3f, 1.41f),
        AutoEqFormat.Filter("PK", 6000f, -4.5f, 3f),
        AutoEqFormat.Filter("HSC", 10000f, 2f, 0.7f),
        AutoEqFormat.Filter("PK", 30000f, 3f, 1f), // above 0.45 of the rate: skipped
        AutoEqFormat.Filter("PK", 500f, 0.03f, 1f), // too small to matter: skipped
    ),
)

class Case(val kv: Map<String, String>) {
    val name = kv.getValue("name")
    fun s(k: String, d: String) = kv[k] ?: d
    fun f(k: String, d: Float) = kv[k]?.toFloat() ?: d
    fun on(k: String) = kv[k] == "on"
    val input = s("input", "stereo")
    val gain = f("gain", 1f)
    val rate = s("rate", "44100").toDouble()
    val fx = s("fx", "")
    val flushAt = s("flushat", "-1").toInt()

    fun settings(): SoundSettings {
        val presetName = s("preset", "Flat").replace('_', ' ')
        val preset = EqMath.builtIn.first { it.name == presetName }
        val n = s("bands", "10").toInt()
        return SoundSettings(
            eqOn = on("eq"),
            bands = EqMath.presetFor(preset.values, n),
            freqs = EqMath.defaultFreqsFor(n),
            qs = FloatArray(n) { EqMath.defaultQ(n) },
            bass = f("bass", 0f),
            treble = f("treble", 0f),
            preamp = f("preamp", 0f),
            correction = if (s("autoeq", "") == "demo") makeProfile() else null,
            autoHeadroom = s("guard", "on") == "on",
            replayGainDb = f("rg", 0f),
            mono = on("mono"),
            balance = f("balance", 0f),
            width = f("width", 1f),
            crossfeed = on("crossfeed"),
            vocals = f("vocals", 1f),
            bitPerfect = on("bitperfect"),
        )
    }
}

fun parseCases(file: File): List<Case> = file.readLines().map { it.trim() }.filter { it.isNotEmpty() && !it.startsWith("#") }.map { line ->
    Case(line.split(Regex("\\s+")).associate { val i = it.indexOf('='); it.substring(0, i) to it.substring(i + 1) })
}

fun applyFx(fx: String, chain: SoundChain, b: Int, blocks: Int) {
    val t = b.toFloat() / (blocks - 1)
    when (fx) {
        "blend" -> {
            chain.fxLowCut = t
            chain.fxHighpassHz = if (b < 4) 0f else 40f + 2000f * t
            chain.fxEchoSend = if (b in 8 until 20) 0.5f else 0f
            chain.fxEchoMs = 120f
            chain.fxDry = 1f - 0.7f * t
        }
        "echo" -> {
            chain.fxEchoMs = 250f
            chain.fxEchoSend = if (b < 10) 0.6f else 0f
            chain.fxDry = if (b < 10) 1f else 0f
        }
    }
}

fun runChain(c: Case, input: FloatArray, inCh: Int): FloatArray {
    val chain = SoundChain()
    chain.configure(c.settings(), c.rate)
    val outCh = if (inCh == 4) 2 else inCh
    val out = FloatArray(FRAMES * outCh)
    val bin = FloatArray(BLOCK * inCh)
    val bout = FloatArray(BLOCK * outCh)
    val blocks = (FRAMES + BLOCK - 1) / BLOCK
    var f = 0
    var b = 0
    while (f < FRAMES) {
        val n = min(BLOCK, FRAMES - f)
        if (b == c.flushAt) chain.flush()
        applyFx(c.fx, chain, b, blocks)
        for (i in 0 until n * inCh) bin[i] = input[f * inCh + i] * c.gain
        val ch = chain.process(bin, inCh, n, bout)
        check(ch == outCh)
        bout.copyInto(out, f * outCh, 0, n * outCh)
        f += n
        b++
    }
    return out
}

fun runResampler(input: FloatArray, inRate: Double, outRate: Double, changeAt: Int = -1, rate2: Double = 0.0): FloatArray {
    val r = Resampler(2)
    r.setRates(inRate, outRate)
    val out = ArrayList<Float>()
    val tmp = FloatArray(700 * 2)
    fun pullAll() {
        while (true) {
            val n = r.pull(tmp, 700)
            if (n == 0) break
            for (i in 0 until n * 2) out.add(tmp[i])
        }
    }
    var f = 0
    var changed = false
    while (f < FRAMES) {
        val n = min(1000, FRAMES - f)
        r.push(input, n, f)
        f += n
        if (changeAt >= 0 && !changed && f >= changeAt) { r.setRates(rate2, outRate); changed = true }
        pullAll()
    }
    r.drain()
    pullAll()
    return out.toFloatArray()
}

fun eqMathFacts(cases: List<Case>) {
    numF("old32", EqMath.old32)
    numF("iso31", EqMath.iso31Freqs)
    for (n in listOf(10, 15, 31, 32, 7)) num("defaultQ.$n", EqMath.defaultQ(n).toDouble())
    for (p in EqMath.builtIn) for (n in listOf(15, 31)) numF("presetFor.${p.name.replace(' ', '_')}.$n", EqMath.presetFor(p.values, n))
    val bandStrings = listOf(
        "1.0,2.5,-3,4,5,6,7,8,9,10",
        " 1 , 2 ,x, 3",
        (0 until 15).joinToString(",") { "${it * 0.5}" },
        (0 until 31).joinToString(",") { "${(it % 7) - 3}.25" },
        (0 until 32).joinToString(",") { "${(it % 5) - 2}.5" },
        "",
        "1.5f,2d,3e1,-0.0",
    )
    bandStrings.forEachIndexed { i, s -> str("parseBands.$i.in", s); numF("parseBands.$i", EqMath.parseBands(s)) }
    val labels = (EqMath.iso31Freqs.toList() + EqMath.old32.toList() + listOf(31.5f, 62.5f, 1250f, 1500f, 999.9f, 10500f, 12500f, 15999f, 99.94f, 99.96f, 1049f, 1051f))
    labels.forEachIndexed { i, f -> num("freqLabel.$i.in", f.toDouble()); str("freqLabel.$i", EqMath.freqLabel(f)) }
    listOf(0f, 1.25f, -1.25f, 0.05f, -0.05f, 2.449f, 2.45f, -2.45f, 12.34f, -0.04f).forEachIndexed { i, v ->
        num("oneDecimal.$i.in", v.toDouble()); str("oneDecimal.$i", EqMath.oneDecimal(v))
    }
    val k = DoubleArray(5)
    val rates = listOf(22050.0, 44100.0, 48000.0, 96000.0, 192000.0)
    for (sr in rates) {
        Biquad.lowpass(k, 700.0, sr); num("biquad.lowpass.$sr", *k)
        Biquad.highpass(k, 180.0, sr); num("biquad.highpass.$sr", *k)
        Biquad.peaking(k, 1000.0, 1.1, 4.5, sr); num("biquad.peaking.$sr", *k)
        Biquad.peaking(k, 63.0, 4.32, -7.25, sr); num("biquad.peaking2.$sr", *k)
        Biquad.shelf(k, 105.0, 6.0, sr, high = false); num("biquad.lowshelf.$sr", *k)
        Biquad.shelf(k, 7500.0, -4.0, sr, high = true); num("biquad.highshelf.$sr", *k)
        Biquad.shelf(k, 180.0, -30.0 * 0.37, sr, high = false, q = 0.9); num("biquad.lowshelfq.$sr", *k)
        num("biquad.magDb.$sr", Biquad.magDb(k, 50.0, sr), Biquad.magDb(k, 180.0, sr), Biquad.magDb(k, 5000.0, sr))
    }
    val grid = FloatArray(48) { (20.0 * 1000.0.pow(it / 47.0)).toFloat() }
    numF("grid", grid)
    for (c in cases) {
        val s = c.settings()
        num("guardDb.${c.name}", EqMath.guardDb(s, c.rate).toDouble())
        numF("responseDb.${c.name}", EqMath.responseDb(s, grid, c.rate))
        numF("responseDbNoCorr.${c.name}", EqMath.responseDb(s, grid, c.rate, correction = false))
    }
}

fun main(args: Array<String>) {
    dir = File(args.getOrElse(0) { "tests/golden" })
    val cases = parseCases(File(dir, "chain_scenarios.txt"))
    val inputs = mapOf(
        "stereo" to (2 to makeSignal(2)),
        "stems" to (4 to makeSignal(4, vocalsFrom = 2)),
        "mono" to (1 to makeSignal(1)),
        "six" to (6 to makeSignal(6)),
    )
    for ((name, p) in inputs) writeF32("in_$name.f32", p.second, p.first)
    for (c in cases) {
        val (ch, sig) = inputs.getValue(c.input)
        writeF32("chain_${c.name}.f32", runChain(c, sig, ch), if (ch == 4) 2 else ch)
    }
    val stereo = inputs.getValue("stereo").second
    writeF32("res_44k_48k.f32", runResampler(stereo, 44100.0, 48000.0), 2)
    writeF32("res_48k_44k.f32", runResampler(stereo, 48000.0, 44100.0), 2)
    writeF32("res_96k_44k.f32", runResampler(stereo, 96000.0, 44100.0), 2)
    writeF32("res_pitch.f32", runResampler(stereo, 48000.0, 44100.0, changeAt = 8000, rate2 = 52800.0), 2)

    val edge = floatArrayOf(0f, 1f, -1f, 1.5f, -1.5f, 0.5f / 32767f, -0.5f / 32767f, 1e-6f, 0.999999f, -0.999999f, 3e-5f)
    val vals = FloatArray(4000) { stereo[it] * (if (it % 3 == 0) 0.001f else 1f) } + edge
    val d = Dither()
    writeI32("dither_16.i32", IntArray(vals.size) { d.to16(vals[it], true).toInt() })
    writeI32("dither_24.i32", IntArray(vals.size) { d.to24(vals[it], true) })
    writeI32("plain_16.i32", IntArray(vals.size) { d.to16(vals[it], false).toInt() })
    writeI32("plain_24.i32", IntArray(vals.size) { d.to24(vals[it], false) })
    writeI32("plain_32.i32", IntArray(vals.size) { d.to32(vals[it]) })
    writeF32("dither_in.f32", vals, 1)

    eqMathFacts(cases)
    File(dir, "eqmath.txt").writeText(text.toString())
    File(dir, "manifest.txt").writeText(manifest.toString())
    println("Wrote ${manifest.lines().size - 1} files and ${text.lines().size - 1} facts to $dir")
}
