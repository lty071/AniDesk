package com.anidesk.mobile.data

import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.withContext
import kotlinx.serialization.DeserializationStrategy
import kotlinx.serialization.Serializable
import kotlinx.serialization.encodeToString
import kotlinx.serialization.json.Json
import kotlinx.serialization.json.contentOrNull
import kotlinx.serialization.json.jsonObject
import kotlinx.serialization.json.jsonPrimitive
import okhttp3.HttpUrl
import okhttp3.HttpUrl.Companion.toHttpUrlOrNull
import okhttp3.MediaType.Companion.toMediaType
import okhttp3.OkHttpClient
import okhttp3.Request
import okhttp3.RequestBody.Companion.toRequestBody
import java.io.IOException
import java.net.ConnectException
import java.net.SocketTimeoutException
import java.net.UnknownHostException
import java.util.concurrent.TimeUnit

@Serializable
data class HealthResponse(
    val ok: Boolean = false,
    val service: String = "",
    val version: String = "",
    val time: String = "",
)

sealed interface ApiResult<out T> {
    data class Success<T>(val value: T) : ApiResult<T>
    data class Failure(val message: String, val code: Int? = null) : ApiResult<Nothing>
}

class ApiClient(
    private val client: OkHttpClient = defaultClient(),
) {
    private val json = Json { ignoreUnknownKeys = true }
    private val writeJson = Json { ignoreUnknownKeys = true; encodeDefaults = false }

    /** 目录接口冷启动时 ani-sync 要回源 Bangumi（可能十几秒），单独放宽读超时。 */
    private val catalogClient: OkHttpClient by lazy {
        client.newBuilder().readTimeout(60, TimeUnit.SECONDS).build()
    }

    /** 调用 /health（免鉴权），用于“测试连接”。 */
    suspend fun health(baseUrl: String): ApiResult<HealthResponse> = withContext(Dispatchers.IO) {
        val base = normalizeBaseUrl(baseUrl)
            ?: return@withContext ApiResult.Failure("服务器地址格式不正确，应以 http:// 或 https:// 开头")
        val request = Request.Builder()
            .url("$base/health")
            .header("Accept", "application/json")
            .get()
            .build()
        try {
            client.newCall(request).execute().use { response ->
                val body = response.body?.string().orEmpty()
                if (!response.isSuccessful) {
                    return@withContext ApiResult.Failure("服务器返回 HTTP ${response.code}")
                }
                val parsed = try {
                    json.decodeFromString<HealthResponse>(body)
                } catch (_: Exception) {
                    return@withContext ApiResult.Failure("返回内容不是 ani-sync 的 /health 响应")
                }
                if (!parsed.ok || parsed.service != "ani-sync") {
                    return@withContext ApiResult.Failure("这个地址不是 ani-sync 服务")
                }
                ApiResult.Success(parsed)
            }
        } catch (error: Exception) {
            ApiResult.Failure(describeError(error))
        }
    }

    /** 拉取名单与观看进度；since 等于服务端当前 rev 时只返回 {rev, changed:false}。 */
    suspend fun getState(
        baseUrl: String,
        token: String,
        since: Int? = null,
    ): ApiResult<StateResponse> = withContext(Dispatchers.IO) {
        val base = normalizeBaseUrl(baseUrl)
            ?: return@withContext ApiResult.Failure("服务器地址格式不正确，应以 http:// 或 https:// 开头")
        val cleanToken = token.trim()
        if (cleanToken.isEmpty()) {
            return@withContext ApiResult.Failure("还没有填写访问令牌", 401)
        }
        val url = buildString {
            append(base).append("/api/state")
            if (since != null) append("?since=").append(since)
        }
        val request = Request.Builder()
            .url(url)
            .header("Accept", "application/json")
            .header("Authorization", "Bearer $cleanToken")
            .get()
            .build()
        try {
            client.newCall(request).execute().use { response ->
                val body = response.body?.string().orEmpty()
                if (response.code == 401 || response.code == 403) {
                    return@withContext ApiResult.Failure("访问令牌不正确（HTTP ${response.code}）", response.code)
                }
                if (!response.isSuccessful) {
                    return@withContext ApiResult.Failure("服务器返回 HTTP ${response.code}", response.code)
                }
                val parsed = try {
                    json.decodeFromString<StateResponse>(body)
                } catch (_: Exception) {
                    return@withContext ApiResult.Failure("服务器返回的数据格式无法识别")
                }
                ApiResult.Success(parsed)
            }
        } catch (error: Exception) {
            ApiResult.Failure(describeError(error))
        }
    }

    /** 修改补番的已看集数（服务端按 updated_at 新者胜，可增可减）。 */
    suspend fun updateBacklogWatched(
        baseUrl: String,
        token: String,
        animeId: String,
        watchedEpisode: Int,
    ): ApiResult<WriteResponse> = writeRequest(
        method = "PUT",
        baseUrl = baseUrl,
        path = "/api/backlog/$animeId",
        token = token,
        jsonBody = writeJson.encodeToString(BacklogUpdate(watchedEpisode = watchedEpisode)),
    )

    /** 移出补番（幂等；服务端同时清理该作品的观看记录）。 */
    suspend fun removeBacklog(baseUrl: String, token: String, animeId: String): ApiResult<WriteResponse> =
        writeRequest(method = "DELETE", baseUrl = baseUrl, path = "/api/backlog/$animeId", token = token)

    /** 取消追番（幂等；服务端同时清理该作品的观看记录）。 */
    suspend fun removeFollow(baseUrl: String, token: String, animeId: String): ApiResult<WriteResponse> =
        writeRequest(method = "DELETE", baseUrl = baseUrl, path = "/api/follows/$animeId", token = token)

    /** 写入观看进度（作品须已在追番或补番名单中）。 */
    suspend fun updateProgress(
        baseUrl: String,
        token: String,
        animeId: String,
        update: ProgressUpdate,
    ): ApiResult<WriteResponse> = writeRequest(
        method = "PUT",
        baseUrl = baseUrl,
        path = "/api/progress/$animeId",
        token = token,
        jsonBody = writeJson.encodeToString(update),
    )

    /** 加入追番（PUT /api/follows/{anime_id}）。 */
    suspend fun addFollow(
        baseUrl: String,
        token: String,
        animeId: String,
        body: FollowUpsert,
    ): ApiResult<WriteResponse> = writeRequest(
        method = "PUT",
        baseUrl = baseUrl,
        path = "/api/follows/$animeId",
        token = token,
        jsonBody = writeJson.encodeToString(body),
    )

    /** 加入补番（PUT /api/backlog/{anime_id}）。 */
    suspend fun addBacklog(
        baseUrl: String,
        token: String,
        animeId: String,
        body: BacklogUpsert,
    ): ApiResult<WriteResponse> = writeRequest(
        method = "PUT",
        baseUrl = baseUrl,
        path = "/api/backlog/$animeId",
        token = token,
        jsonBody = writeJson.encodeToString(body),
    )

    /** 季度番剧列表（经 ani-sync 回源 Bangumi，服务端缓存 12 小时）。 */
    suspend fun getSeason(
        baseUrl: String,
        token: String,
        year: Int,
        season: String,
    ): ApiResult<CatalogSeasonResponse> {
        return when (val result = authedGet(baseUrl, token) { url ->
            url.newBuilder().addPathSegments("api/catalog/season")
                .addQueryParameter("year", year.toString())
                .addQueryParameter("season", season.uppercase())
                .build()
        }) {
            is ApiResult.Success -> decode(result.value, CatalogSeasonResponse.serializer())
            is ApiResult.Failure -> result
        }
    }

    /** 搜索番剧（经 ani-sync 回源 Bangumi，服务端缓存 10 分钟）。 */
    suspend fun searchCatalog(
        baseUrl: String,
        token: String,
        queryText: String,
    ): ApiResult<CatalogSearchResponse> {
        return when (val result = authedGet(baseUrl, token) { url ->
            url.newBuilder().addPathSegments("api/catalog/search")
                .addQueryParameter("q", queryText.trim())
                .build()
        }) {
            is ApiResult.Success -> decode(result.value, CatalogSearchResponse.serializer())
            is ApiResult.Failure -> result
        }
    }

    /** 单个作品详情（含简介，服务端缓存 24 小时）。 */
    suspend fun getSubject(
        baseUrl: String,
        token: String,
        bgmId: Int,
    ): ApiResult<CatalogSubjectResponse> {
        return when (val result = authedGet(baseUrl, token) { url ->
            url.newBuilder().addPathSegments("api/catalog/subject/$bgmId").build()
        }) {
            is ApiResult.Success -> decode(result.value, CatalogSubjectResponse.serializer())
            is ApiResult.Failure -> result
        }
    }

    private fun <T> decode(body: String, deserializer: DeserializationStrategy<T>): ApiResult<T> =
        try {
            ApiResult.Success(json.decodeFromString(deserializer, body))
        } catch (_: Exception) {
            ApiResult.Failure("服务器返回的数据格式无法识别")
        }

    private suspend fun authedGet(
        baseUrl: String,
        token: String,
        buildUrl: (HttpUrl) -> HttpUrl,
    ): ApiResult<String> = withContext(Dispatchers.IO) {
        val base = normalizeBaseUrl(baseUrl)
            ?: return@withContext ApiResult.Failure("服务器地址格式不正确，应以 http:// 或 https:// 开头")
        val cleanToken = token.trim()
        if (cleanToken.isEmpty()) {
            return@withContext ApiResult.Failure("还没有填写访问令牌", 401)
        }
        val parsedBase = base.toHttpUrlOrNull()
            ?: return@withContext ApiResult.Failure("服务器地址格式不正确，应以 http:// 或 https:// 开头")
        val request = Request.Builder()
            .url(buildUrl(parsedBase))
            .header("Accept", "application/json")
            .header("Authorization", "Bearer $cleanToken")
            .get()
            .build()
        try {
            catalogClient.newCall(request).execute().use { response ->
                val text = response.body?.string().orEmpty()
                if (response.code == 401 || response.code == 403) {
                    return@withContext ApiResult.Failure("访问令牌不正确（HTTP ${response.code}）", response.code)
                }
                if (!response.isSuccessful) {
                    val detail = extractDetail(text)
                    val message = if (detail != null) detail else "服务器返回 HTTP ${response.code}"
                    return@withContext ApiResult.Failure(message, response.code)
                }
                ApiResult.Success(text)
            }
        } catch (error: Exception) {
            ApiResult.Failure(describeError(error))
        }
    }

    private suspend fun writeRequest(
        method: String,
        baseUrl: String,
        path: String,
        token: String,
        jsonBody: String? = null,
    ): ApiResult<WriteResponse> = withContext(Dispatchers.IO) {
        val base = normalizeBaseUrl(baseUrl)
            ?: return@withContext ApiResult.Failure("服务器地址格式不正确，应以 http:// 或 https:// 开头")
        val cleanToken = token.trim()
        if (cleanToken.isEmpty()) {
            return@withContext ApiResult.Failure("还没有填写访问令牌", 401)
        }
        val builder = Request.Builder()
            .url(base + path)
            .header("Accept", "application/json")
            .header("Authorization", "Bearer $cleanToken")
        val request = when (method) {
            "PUT" -> builder.put(
                (jsonBody ?: "{}").toRequestBody("application/json; charset=utf-8".toMediaType())
            ).build()
            "DELETE" -> builder.delete().build()
            else -> return@withContext ApiResult.Failure("不支持的请求方法 $method")
        }
        try {
            catalogClient.newCall(request).execute().use { response ->
                val text = response.body?.string().orEmpty()
                if (response.code == 401 || response.code == 403) {
                    return@withContext ApiResult.Failure("访问令牌不正确（HTTP ${response.code}）", response.code)
                }
                if (!response.isSuccessful) {
                    val detail = extractDetail(text)
                    val message = if (detail != null) detail else "服务器返回 HTTP ${response.code}"
                    return@withContext ApiResult.Failure(message, response.code)
                }
                val parsed = try {
                    json.decodeFromString<WriteResponse>(text)
                } catch (_: Exception) {
                    return@withContext ApiResult.Failure("服务器返回的数据格式无法识别")
                }
                ApiResult.Success(parsed)
            }
        } catch (error: Exception) {
            ApiResult.Failure(describeError(error))
        }
    }

    private fun extractDetail(body: String): String? {
        if (body.isBlank()) return null
        return try {
            json.parseToJsonElement(body).jsonObject["detail"]?.jsonPrimitive?.contentOrNull
        } catch (_: Exception) {
            null
        }
    }

    private fun describeError(error: Exception): String = when (error) {
        is UnknownHostException -> "找不到主机，请检查服务器地址"
        is ConnectException -> "无法连接服务器（确认在同一局域网、端口正确且服务已启动）"
        is SocketTimeoutException -> "连接超时，请检查网络和服务器地址"
        is IOException -> "网络错误：${error.message ?: error.javaClass.simpleName}"
        else -> error.message ?: error.javaClass.simpleName
    }

    companion object {
        fun defaultClient(): OkHttpClient = OkHttpClient.Builder()
            .connectTimeout(5, TimeUnit.SECONDS)
            .readTimeout(15, TimeUnit.SECONDS)
            .writeTimeout(15, TimeUnit.SECONDS)
            .build()

        fun normalizeBaseUrl(raw: String): String? {
            val text = raw.trim().trimEnd('/')
            if (text.isEmpty()) return null
            val parsed = text.toHttpUrlOrNull() ?: return null
            if (parsed.scheme != "http" && parsed.scheme != "https") return null
            if (parsed.host.isBlank()) return null
            return text
        }

        /** 列表封面地址：s=200 约 14KB，s=400 约 45KB。 */
        fun thumbUrl(baseUrl: String, animeId: String, size: Int = 200): String {
            val base = normalizeBaseUrl(baseUrl) ?: baseUrl.trim().trimEnd('/')
            return "$base/api/thumbs/$animeId?s=$size"
        }
    }
}