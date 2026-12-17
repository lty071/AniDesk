package com.anidesk.mobile.data

import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.withContext
import kotlinx.serialization.Serializable
import okhttp3.HttpUrl
import okhttp3.HttpUrl.Companion.toHttpUrl
import okhttp3.HttpUrl.Companion.toHttpUrlOrNull
import okhttp3.OkHttpClient
import okhttp3.Request
import java.io.IOException
import java.net.ConnectException
import java.net.SocketTimeoutException
import java.net.UnknownHostException
import java.text.Normalizer
import java.util.Locale
import java.util.concurrent.TimeUnit

data class AgeCandidate(
    val seriesId: String,
    val title: String,
    val originalNames: List<String>,
    val otherNames: List<String>,
    val firstAirDate: String,
) {
    val year: Int
        get() = firstAirDate.take(4).toIntOrNull() ?: 0
}

@Serializable
data class AgeEpisode(
    val episode: Int,
    val path: String,
    val label: String = "",
)

@Serializable
data class AgeLine(
    val line: Int,
    val episodes: List<AgeEpisode> = emptyList(),
)

@Serializable
data class AgeDetail(
    val seriesId: String,
    val lines: List<AgeLine> = emptyList(),
) {
    fun lineFor(episode: Int, preferredLine: Int? = null): AgeLine? {
        if (preferredLine != null) {
            lines.firstOrNull { it.line == preferredLine && it.episodes.any { e -> e.episode == episode } }
                ?.let { return it }
        }
        return lines.firstOrNull { line -> line.episodes.any { it.episode == episode } }
    }
}

sealed interface AgeMatchResult {
    data class Found(val candidate: AgeCandidate, val score: Int) : AgeMatchResult
    data object Ambiguous : AgeMatchResult
    data object NotFound : AgeMatchResult
    data class Unavailable(val message: String) : AgeMatchResult
}

sealed interface AgeDetailResult {
    data class Success(val detail: AgeDetail) : AgeDetailResult
    data class Failure(val message: String) : AgeDetailResult
}

sealed interface AgePlayResult {
    data class Success(val iframeUrl: String) : AgePlayResult
    data class Failure(val message: String) : AgePlayResult
}

sealed interface AutoMatchOutcome {
    data class Saved(val link: PlaybackLink, val matchedTitle: String) : AutoMatchOutcome
    data class Failed(val message: String) : AutoMatchOutcome
}

/** AGE（agedm.io）网页解析与自动匹配，规则尽量对齐 PC 的 age_source.c。 */
class AgeClient(
    private val client: OkHttpClient = defaultClient(),
) {
    suspend fun match(
        titleCn: String,
        titleNative: String,
        year: Int,
        startDate: String,
    ): AgeMatchResult = withContext(Dispatchers.IO) {
        val cn = titleCn.trim()
        val native = titleNative.trim()
        val workYear = year.takeIf { it in 1900..2100 }
            ?: startDate.take(4).toIntOrNull()?.takeIf { it in 1900..2100 }
            ?: 0
        val date = startDate.trim().take(10)
        var best: AgeCandidate? = null
        var bestScore = 0
        var ambiguous = false
        var reached = false
        val queries = buildList {
            if (cn.isNotEmpty()) add(cn)
            if (native.isNotEmpty() && native != cn) add(native)
        }
        for (query in queries) {
            val html = try {
                fetchSearchHtml(query)
            } catch (error: Exception) {
                if (!reached) return@withContext AgeMatchResult.Unavailable(describe(error))
                break
            }
            reached = true
            for (candidate in parseSearchCandidates(html)) {
                val score = scoreCandidate(candidate, cn, native, workYear, date)
                if (score <= 0) continue
                if (score > bestScore) {
                    best = candidate
                    bestScore = score
                    ambiguous = false
                } else if (score == bestScore && candidate.seriesId != best?.seriesId) {
                    ambiguous = true
                }
            }
            if (bestScore >= 14 && !ambiguous) break
        }
        val found = best
        when {
            ambiguous -> AgeMatchResult.Ambiguous
            found != null && bestScore > 0 -> AgeMatchResult.Found(found, bestScore)
            reached -> AgeMatchResult.NotFound
            else -> AgeMatchResult.NotFound
        }
    }

    suspend fun fetchDetail(seriesId: String): AgeDetailResult = withContext(Dispatchers.IO) {
        val url = AgeUrls.detailUrl(seriesId)
        try {
            val html = getHtml(url)
            val detail = parseDetail(html, seriesId)
            AgeDetailResult.Success(detail)
        } catch (error: Exception) {
            AgeDetailResult.Failure(describe(error))
        }
    }

    /** 拉取 AGE 播放页并提取其中的云解析播放器 iframe 地址，供本地轻量壳页面加载。 */
    suspend fun fetchPlayIframe(playUrl: String): AgePlayResult = withContext(Dispatchers.IO) {
        try {
            val html = getHtml(playUrl)
            val iframeUrl = extractPlayerIframeUrl(html, playUrl)
            if (iframeUrl != null) {
                AgePlayResult.Success(iframeUrl)
            } else {
                AgePlayResult.Failure("AGE 播放页里没有找到播放器")
            }
        } catch (error: Exception) {
            AgePlayResult.Failure(describe(error))
        }
    }

    private fun fetchSearchHtml(query: String): String {
        val url = "https://www.agedm.io/search".toHttpUrl().newBuilder()
            .addQueryParameter("query", query)
            .build()
        return getHtml(url.toString())
    }

    private fun getHtml(url: String): String {
        val request = Request.Builder()
            .url(url)
            .header("Accept", "text/html,application/xhtml+xml")
            .header("Accept-Language", "zh-CN,zh;q=0.9,ja;q=0.8")
            .header("User-Agent", DESKTOP_UA)
            .get()
            .build()
        client.newCall(request).execute().use { response ->
            if (!response.isSuccessful) throw IOException("AGE 返回 HTTP ${response.code}")
            return response.body?.string().orEmpty()
        }
    }

    private fun describe(error: Throwable): String = when (error) {
        is UnknownHostException -> "找不到 agedm.io，请检查手机网络"
        is ConnectException -> "无法连接 agedm.io，请检查手机网络"
        is SocketTimeoutException -> "连接 agedm.io 超时，请稍后重试"
        is IOException -> error.message ?: "网络错误"
        else -> error.message ?: error.javaClass.simpleName
    }

    companion object {
        private const val DESKTOP_UA =
            "Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/131.0.0.0 Safari/537.36"

        fun defaultClient(): OkHttpClient = OkHttpClient.Builder()
            .connectTimeout(12, TimeUnit.SECONDS)
            .readTimeout(25, TimeUnit.SECONDS)
            .writeTimeout(15, TimeUnit.SECONDS)
            .followRedirects(true)
            .build()

        fun normalizeTitle(raw: String): String {
            val nfkc = Normalizer.normalize(raw, Normalizer.Form.NFKC).lowercase(Locale.ROOT)
            return buildString {
                for (ch in nfkc) {
                    if (Character.isLetterOrDigit(ch)) append(ch)
                }
            }
        }

        private fun decodeHtml(raw: String): String {
            var text = raw
                .replace(Regex("(?s)<[^>]+>"), " ")
                .replace("&nbsp;", " ")
                .replace("&amp;", "&")
                .replace("&lt;", "<")
                .replace("&gt;", ">")
                .replace("&quot;", "\"")
                .replace("&#39;", "'")
                .replace("&apos;", "'")
            text = Regex("&#(\\d+);").replace(text) { match ->
                match.groupValues[1].toIntOrNull()?.let { code -> code.toChar().toString() } ?: match.value
            }
            return text.replace(Regex("\\s+"), " ").trim()
        }

        private fun detailIdFromHref(href: String): String? =
            Regex("/detail/(\\d+)").find(href)?.groupValues?.getOrNull(1)

        /** 从 AGE 播放页 HTML 里提取播放器 iframe（优先 id=iframeForVideo）的完整地址。 */
        fun extractPlayerIframeUrl(html: String, pageUrl: String): String? {
            val tags = Regex("(?is)<iframe\\b[^>]*>").findAll(html).map { it.value }.toList()
            if (tags.isEmpty()) return null
            val preferred = tags.firstOrNull { tag ->
                Regex("(?i)\\bid\\s*=\\s*[\"']iframeForVideo[\"']").containsMatchIn(tag)
            }
            val tag = preferred ?: tags.first()
            val rawSrc = Regex("(?is)\\bsrc\\s*=\\s*[\"']([^\"']+)[\"']")
                .find(tag)
                ?.groupValues
                ?.getOrNull(1)
                ?: return null
            val decoded = decodeHtml(rawSrc).trim()
            if (decoded.isEmpty()) return null
            val resolved = when {
                decoded.startsWith("//") -> "https:$decoded"
                else -> pageUrl.toHttpUrlOrNull()?.resolve(decoded)?.toString()
            } ?: return null
            return resolved.takeIf {
                it.startsWith("https://", ignoreCase = true) ||
                    it.startsWith("http://", ignoreCase = true)
            }
        }

        /** 解析搜索结果页里每个作品卡片。 */
        fun parseSearchCandidates(html: String): List<AgeCandidate> {
            val segments = Regex(
                "(?s)<div class=\"card cata_video_item.*?(?=<div class=\"card cata_video_item|<div class=\"pagination|</body>)"
            ).findAll(html)
            val result = mutableListOf<AgeCandidate>()
            for (segment in segments) {
                val block = segment.value
                val titleMatch = Regex(
                    "(?s)<h5 class=\"card-title\">\\s*<a[^>]+href=\"([^\"]+)\"[^>]*>(.*?)</a>"
                ).find(block) ?: continue
                val seriesId = detailIdFromHref(titleMatch.groupValues[1]) ?: continue
                val title = decodeHtml(titleMatch.groupValues[2])
                var originalNames = emptyList<String>()
                var otherNames = emptyList<String>()
                var firstAirDate = ""
                Regex("(?s)<div class=\"video_detail_info[^\"]*\">\\s*<span>(.*?)</span>(.*?)</div>")
                    .findAll(block)
                    .forEach { info ->
                        val label = decodeHtml(info.groupValues[1])
                        val value = decodeHtml(info.groupValues[2])
                        when {
                            label.contains("首播时间") -> firstAirDate = value.take(10)
                            label.contains("原版名称") -> originalNames = splitNames(value)
                            label.contains("其他名称") -> otherNames = splitNames(value)
                        }
                    }
                result += AgeCandidate(
                    seriesId = seriesId,
                    title = title,
                    originalNames = originalNames,
                    otherNames = otherNames,
                    firstAirDate = firstAirDate,
                )
            }
            return result
        }

        private fun splitNames(value: String): List<String> =
            value.split('/', '／', '|', '｜', ';', '；')
                .map { it.trim() }
                .filter { it.isNotEmpty() }

        fun scoreCandidate(
            candidate: AgeCandidate,
            titleCn: String,
            titleNative: String,
            workYear: Int,
            startDate: String,
        ): Int {
            val normalizedCn = normalizeTitle(titleCn)
            val normalizedNative = normalizeTitle(titleNative)
            if (normalizedCn.isEmpty() && normalizedNative.isEmpty()) return 0
            fun identify(name: String): Int {
                val normalized = normalizeTitle(name)
                if (normalized.isEmpty()) return 0
                if (normalizedNative.isNotEmpty() && normalized == normalizedNative) return 2
                return if (normalizedCn.isNotEmpty() && normalized == normalizedCn) 1 else 0
            }
            var names = identify(candidate.title)
            for (name in candidate.originalNames + candidate.otherNames) {
                names = maxOf(names, identify(name))
            }
            if (names == 0) return 0
            val candidateYear = candidate.year
            if (workYear > 0 && candidateYear > 0 && workYear != candidateYear) return 0
            var score = names
            if (workYear > 0 && candidateYear == workYear) score += 4
            if (startDate.length >= 10 && candidate.firstAirDate.length >= 10 &&
                startDate.take(10) == candidate.firstAirDate.take(10)
            ) {
                score += 8
            }
            return score
        }

        /** 解析 AGE 作品详情页里的线路和集数。 */
        fun parseDetail(html: String, seriesId: String): AgeDetail {
            val grouped = sortedMapOf<Int, MutableMap<Int, AgeEpisode>>()
            Regex("<a[^>]*href=\"([^\"]+)\"[^>]*>([^<]*)</a>").findAll(html).forEach { anchor ->
                val href = anchor.groupValues[1].trim()
                val path = when {
                    href.startsWith("/") -> href
                    href.startsWith("https://www.agedm.io") -> href.removePrefix("https://www.agedm.io")
                    href.startsWith("http://www.agedm.io") -> href.removePrefix("http://www.agedm.io")
                    else -> return@forEach
                }
                val match = Regex("^/play/(\\d+)/(\\d+)/(\\d+)/?$").find(path) ?: return@forEach
                if (match.groupValues[1] != seriesId) return@forEach
                val line = match.groupValues[2].toIntOrNull() ?: return@forEach
                val episode = match.groupValues[3].toIntOrNull() ?: return@forEach
                if (episode !in 1..100000) return@forEach
                val label = decodeHtml(anchor.groupValues[2])
                val lineMap = grouped.getOrPut(line) { linkedMapOf() }
                if (!lineMap.containsKey(episode)) {
                    lineMap[episode] = AgeEpisode(
                        episode = episode,
                        path = "/play/$seriesId/$line/$episode",
                        label = label.ifBlank { "第 $episode 集" },
                    )
                }
            }
            val lines = grouped.map { (line, episodes) ->
                AgeLine(line = line, episodes = episodes.values.sortedBy { it.episode })
            }
            return AgeDetail(seriesId = seriesId, lines = lines)
        }
    }
}

/** AGE 地址解析与拼接。 */
object AgeUrls {
    const val HOST = "www.agedm.io"
    const val BASE = "https://www.agedm.io"

    fun isAgeHost(host: String): Boolean =
        host.equals("agedm.io", ignoreCase = true) ||
            host.equals("www.agedm.io", ignoreCase = true) ||
            host.endsWith(".agedm.io", ignoreCase = true)

    fun detailUrl(seriesId: String): String = "$BASE/detail/$seriesId"

    fun playUrl(seriesId: String, line: Int, episode: Int): String =
        "$BASE/play/$seriesId/$line/$episode"

    fun parseHttpUrl(raw: String): HttpUrl? = raw.trim().toHttpUrlOrNull()

    /** 从用户填写的 agedm.io 地址（作品页或播放页）提取作品编号。 */
    fun seriesId(rawUrl: String): String? {
        val url = parseHttpUrl(rawUrl) ?: return null
        if (!isAgeHost(url.host)) return null
        val segments = url.pathSegments.filter { it.isNotEmpty() }
        val index = segments.indexOfFirst { it.equals("detail", true) || it.equals("play", true) }
        if (index < 0 || index + 1 >= segments.size) return null
        return segments[index + 1].takeIf { part -> part.isNotEmpty() && part.all { it.isDigit() } }
    }

    /** 解析播放页 /play/{series}/{line}/{episode}。 */
    fun parsePlay(rawUrl: String): AgePlayRoute? {
        val url = parseHttpUrl(rawUrl) ?: return null
        if (!isAgeHost(url.host)) return null
        val segments = url.pathSegments.filter { it.isNotEmpty() }
        if (segments.size < 4 || !segments[0].equals("play", true)) return null
        val series = segments[1].takeIf { part -> part.isNotEmpty() && part.all { it.isDigit() } } ?: return null
        val line = segments[2].toIntOrNull() ?: return null
        val episode = segments[3].toIntOrNull()?.takeIf { it in 1..100000 } ?: return null
        return AgePlayRoute(
            seriesId = series,
            line = line,
            episode = episode,
            canonicalUrl = playUrl(series, line, episode),
        )
    }

    /** 把播放页地址规范化（去掉查询参数和尾部斜杠）；不是播放页时返回 null。 */
    fun canonicalPlayUrl(rawUrl: String): String? = parsePlay(rawUrl)?.canonicalUrl
}

data class AgePlayRoute(
    val seriesId: String,
    val line: Int,
    val episode: Int,
    val canonicalUrl: String,
)

/** AGE 自动匹配并保存为默认播放地址。 */
class PlaybackRepository(
    private val ageClient: AgeClient,
    private val store: PlaybackStore,
) {
    suspend fun autoMatchAndSave(
        animeId: String,
        titleCn: String,
        titleNative: String,
        year: Int,
        startDate: String,
    ): AutoMatchOutcome {
        return when (val result = ageClient.match(titleCn, titleNative, year, startDate)) {
            is AgeMatchResult.Found -> {
                val link = store.addLink(
                    animeId = animeId,
                    name = "AGE 自动匹配",
                    rawUrl = AgeUrls.detailUrl(result.candidate.seriesId),
                )
                AutoMatchOutcome.Saved(link, result.candidate.title)
            }
            AgeMatchResult.Ambiguous -> AutoMatchOutcome.Failed("AGE 有多个同名结果，请手动添加播放地址")
            AgeMatchResult.NotFound -> AutoMatchOutcome.Failed("AGE 暂未找到可确认的片源")
            is AgeMatchResult.Unavailable -> AutoMatchOutcome.Failed("暂时无法连接 AGE：${result.message}")
        }
    }
}