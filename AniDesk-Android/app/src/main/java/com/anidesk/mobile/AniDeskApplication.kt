package com.anidesk.mobile

import android.app.Application
import android.content.Context
import coil.ImageLoader
import coil.ImageLoaderFactory
import coil.disk.DiskCache
import com.anidesk.mobile.data.AgeClient
import com.anidesk.mobile.data.ApiClient
import com.anidesk.mobile.data.PlaybackRepository
import com.anidesk.mobile.data.PlaybackStore
import com.anidesk.mobile.data.SettingsRepository
import com.anidesk.mobile.data.StateSnapshotStore
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.SupervisorJob
import kotlinx.coroutines.launch
import okhttp3.OkHttpClient
import java.util.concurrent.TimeUnit

/** 简单的应用级依赖容器：配置、快照、API 客户端，以及带 Bearer 头的封面图加载器。 */
class AppContainer(context: Context) {
    private val appContext = context.applicationContext
    val settingsRepository = SettingsRepository(appContext)
    val snapshotStore = StateSnapshotStore(appContext)
    val apiClient = ApiClient()
    val playbackStore = PlaybackStore(appContext)
    val ageClient = AgeClient()
    val playbackRepository = PlaybackRepository(ageClient, playbackStore)

    private val scope = CoroutineScope(SupervisorJob() + Dispatchers.IO)

    @Volatile
    private var currentToken: String = ""

    val imageLoader: ImageLoader = ImageLoader.Builder(appContext)
        .okHttpClient {
            OkHttpClient.Builder()
                .connectTimeout(5, TimeUnit.SECONDS)
                .readTimeout(15, TimeUnit.SECONDS)
                .addInterceptor { chain ->
                    val token = currentToken
                    val request = if (token.isNotEmpty()) {
                        chain.request().newBuilder()
                            .header("Authorization", "Bearer $token")
                            .build()
                    } else {
                        chain.request()
                    }
                    chain.proceed(request)
                }
                .build()
        }
        .diskCache {
            DiskCache.Builder()
                .directory(appContext.cacheDir.resolve("image_cache"))
                .maxSizeBytes(50L * 1024 * 1024)
                .build()
        }
        .crossfade(true)
        .build()

    fun updateToken(token: String) {
        currentToken = token.trim()
    }

    /** 不随页面销毁而取消的后台任务（用于离开播放页时保存进度）。 */
    fun launchIo(block: suspend () -> Unit) {
        scope.launch(Dispatchers.IO) { block() }
    }

    fun start() {
        scope.launch {
            settingsRepository.config.collect { config ->
                updateToken(config.token)
            }
        }
    }
}

class AniDeskApplication : Application(), ImageLoaderFactory {
    lateinit var container: AppContainer
        private set

    override fun onCreate() {
        super.onCreate()
        container = AppContainer(this)
        container.start()
    }

    override fun newImageLoader(): ImageLoader = container.imageLoader
}