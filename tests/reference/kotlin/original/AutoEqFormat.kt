package com.andy.sonica

import kotlin.math.abs
import kotlin.math.roundToLong

/**
 * Reading AutoEQ's files (github.com/jaakkopasanen/AutoEq): its list of headphones, and each headphone's
 * correction as parametric filters. Also reads EQ files from EqualizerAPO, Wavelet and Poweramp-style exports.
 * Plain Kotlin shared by every app, so it's unit tested once.
 */
object AutoEqFormat {
    const val RAW = "https://raw.githubusercontent.com/jaakkopasanen/AutoEq/master/results/"

    /** One measured headphone: [path] is its folder under results/, as written in the index (URL-encoded). */
    data class Entry(val name: String, val source: String, val path: String)

    /** type: PK peaking, LSC low shelf, HSC high shelf. */
    data class Filter(val type: String, val fc: Float, val gain: Float, val q: Float)

    data class Profile(val name: String, val source: String, val preamp: Float, val filters: List<Filter>)

    private val indexLine = Regex("""^- \[(.+)]\(\./(.+)\) by (.+)$""")

    /** results/INDEX.md: "- [Name](./source/rig/Name%20Encoded) by source on rig" */
    fun parseIndex(text: String): List<Entry> = text.lineSequence().mapNotNull { line ->
        val m = indexLine.matchEntire(line.trim()) ?: return@mapNotNull null
        Entry(m.groupValues[1], m.groupValues[3], m.groupValues[2])
    }.toList()

    /** Where a headphone's parametric EQ file is, under the repository's results/ folder. */
    fun parametricPath(e: Entry): String {
        val folder = e.path.trimEnd('/')
        return "$folder/" + folder.substringAfterLast('/') + "%20ParametricEQ.txt"
    }

    private val preampLine = Regex("""^Preamp:\s*(-?[\d.]+)\s*dB""", RegexOption.IGNORE_CASE)
    private val filterLine = Regex(
        """^Filter\s*\d+:\s*ON\s+(PK|LSC|HSC|LS|HS)\s+Fc\s+([\d.]+)\s*Hz\s+Gain\s+(-?[\d.]+)\s*dB(?:\s+Q\s+([\d.]+))?""",
        RegexOption.IGNORE_CASE,
    )

    /** "Preamp: -6.0 dB" then "Filter 1: ON PK Fc 514 Hz Gain -4.4 dB Q 0.68" lines. Null if nothing usable. */
    fun parseParametric(name: String, source: String, text: String): Profile? {
        var preamp = 0f
        val filters = ArrayList<Filter>()
        for (raw in text.lineSequence()) {
            val line = raw.trim()
            preampLine.find(line)?.let { preamp = it.groupValues[1].toFloat() }
            val m = filterLine.find(line) ?: continue
            val type = when (m.groupValues[1].uppercase()) { "LS", "LSC" -> "LSC"; "HS", "HSC" -> "HSC"; else -> "PK" }
            val fc = m.groupValues[2].toFloat()
            val gain = m.groupValues[3].toFloat()
            val q = m.groupValues[4].toFloatOrNull() ?: 0.707f
            if (fc in 10f..24000f && q > 0f && gain in -30f..30f) filters += Filter(type, fc, gain, q)
        }
        if (filters.isEmpty()) return null
        return Profile(name, source, preamp.coerceIn(-30f, 0f), filters.take(MAX_FILTERS))
    }

    const val MAX_FILTERS = 16

    /** [v] with exactly [decimals] decimals and a "." on every platform. */
    fun fixed(v: Float, decimals: Int): String {
        var scale = 1L
        repeat(decimals) { scale *= 10 }
        val r = (v.toDouble() * scale).roundToLong()
        val sign = if (r < 0) "-" else ""
        val a = abs(r)
        if (decimals == 0) return "$sign$a"
        return "$sign${a / scale}." + (a % scale).toString().padStart(decimals, '0')
    }

    fun encode(p: Profile): String = buildString {
        append(p.name.replace('\t', ' ').replace('\n', ' ')).append('\t')
        append(p.source.replace('\t', ' ').replace('\n', ' ')).append('\t')
        append(fixed(p.preamp, 2)).append('\t')
        append(p.filters.joinToString(";") { "${it.type},${fixed(it.fc, 1)},${fixed(it.gain, 2)},${fixed(it.q, 3)}" })
    }

    fun decode(s: String): Profile? {
        val p = s.split('\t')
        if (p.size < 4) return null
        val filters = p[3].split(';').mapNotNull { f ->
            val v = f.split(',')
            if (v.size < 4) null else Filter(v[0], v[1].toFloatOrNull() ?: return@mapNotNull null, v[2].toFloatOrNull() ?: 0f, v[3].toFloatOrNull() ?: 0.707f)
        }
        if (filters.isEmpty()) return null
        return Profile(p[0], p[1], p[2].toFloatOrNull() ?: 0f, filters)
    }

    /** "Sennheiser HD%20600" -> "Sennheiser HD 600" (for showing a folder name). */
    fun decodePath(s: String): String = runCatching {
        val out = ArrayList<Byte>(s.length)
        var i = 0
        while (i < s.length) {
            val c = s[i]
            if (c == '%' && i + 2 < s.length) {
                out += s.substring(i + 1, i + 3).toInt(16).toByte()
                i += 3
            } else {
                c.toString().encodeToByteArray().forEach { out += it }
                i++
            }
        }
        out.toByteArray().decodeToString()
    }.getOrDefault(s)

    /** "Galaxy Buds3 Pro (BC9B)" → "Galaxy Buds3 Pro": drops the pair's own ID and LE/TWS-style extras. */
    fun modelOf(name: String): String =
        name.replace(Regex("""\s*[(\[][^)\]]*[)\]]"""), " ")
            .split(Regex("\\s+")).filter { w -> w.isNotBlank() && !w.equals("LE", true) && !Regex("""^[-_]?[0-9A-F]{4,}$""").matches(w.trim('-', '_')) }
            .joinToString(" ").trim()

    private fun normWords(s: String) = s.lowercase().replace(Regex("[^a-z0-9]+"), " ").trim().split(' ').filter { it.isNotBlank() }

    /**
     * Headphones for a search: every word found first (brand optional: "Galaxy Buds3 Pro" finds "Samsung Galaxy Buds3
     * Pro"), then the closest partial matches, so an odd extra word never leaves the list empty. Within those, the
     * shortest name (the plain model before its variants) and the most trusted measurements come first.
     */
    fun matches(all: List<Entry>, query: String): List<Entry> {
        val words = normWords(query)
        if (words.isEmpty()) return all.take(200)
        val trust = listOf("oratory1990", "crinacle", "rtings", "innerfidelity", "headphone.com")
        fun rank(e: Entry) = trust.indexOfFirst { e.source.lowercase().contains(it) }.let { if (it < 0) trust.size else it }
        val scored = all.mapNotNull { e ->
            val n = normWords(e.name)
            val hits = words.count { w -> n.any { it == w } || n.any { it.startsWith(w) } || n.joinToString("").contains(w) }
            if (hits == 0) null else Triple(e, hits, n.size)
        }
        val full = scored.filter { it.second == words.size }
        val pool = full.ifEmpty { scored.filter { it.second * 2 >= words.size }.sortedByDescending { it.second } }
        return pool.sortedWith(compareByDescending<Triple<Entry, Int, Int>> { it.second }.thenBy { it.third }.thenBy { rank(it.first) })
            .map { it.first }.take(200)
    }

    /**
     * Any EQ file people have: AutoEQ / EqualizerAPO parametric ("Filter 1: ON PK Fc ..."), EqualizerAPO GraphicEQ
     * ("GraphicEQ: 20 -3.1; 21 -3.0; ..."), Wavelet ("GraphicEQ:" too) or a plain "frequency gain" list per line.
     * A graphic curve becomes up to 16 peaking filters that follow it.
     */
    fun parseAny(name: String, text: String): Profile? {
        parseParametric(name, "imported file", text)?.let { return it }
        val points = ArrayList<Pair<Float, Float>>()
        val graphic = Regex("""GraphicEQ:\s*(.+)""", RegexOption.IGNORE_CASE).find(text)?.groupValues?.get(1)
        if (graphic != null) {
            graphic.split(';').forEach { part ->
                val v = part.trim().split(Regex("\\s+")).mapNotNull { it.replace(',', '.').toFloatOrNull() }
                if (v.size >= 2 && v[0] in 10f..24000f) points += v[0] to v[1].coerceIn(-30f, 30f)
            }
        } else {
            text.lineSequence().forEach { line ->
                val v = line.trim().split(Regex("[\\s,;\\t]+")).mapNotNull { it.toFloatOrNull() }
                if (v.size >= 2 && v[0] in 10f..24000f && v[1] in -30f..30f) points += v[0] to v[1]
            }
        }
        if (points.size < 3) return null
        val sorted = points.sortedBy { it.first }
        val grid = RoomTune.grid
        val from = sorted.map { it.first }.toFloatArray()
        val vals = sorted.map { it.second }.toFloatArray()
        val curve = EqMath.resample(vals, from, grid)
        val filters = RoomTune.fit(DoubleArray(grid.size) { curve[it].toDouble() }, MAX_FILTERS, 0.3)
        if (filters.isEmpty()) return null
        val peak = curve.maxOrNull() ?: 0f
        return Profile(name, "imported file", (-maxOf(0f, peak)), filters)
    }
}
