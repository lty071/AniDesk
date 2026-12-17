package com.anidesk.mobile.data

import android.content.Context
import kotlinx.serialization.encodeToString
import kotlinx.serialization.json.Json
import java.io.File

/** 把最近一次拉到的名单和进度保存到应用私有目录，断网时也能先看到上次的内容。 */
class StateSnapshotStore(context: Context) {
    private val file = File(context.applicationContext.filesDir, "state_snapshot.json")
    private val json = Json { ignoreUnknownKeys = true; encodeDefaults = true }

    fun read(): StateSnapshot? {
        if (!file.exists()) return null
        return try {
            json.decodeFromString<StateSnapshot>(file.readText())
        } catch (_: Exception) {
            null
        }
    }

    fun write(snapshot: StateSnapshot) {
        try {
            val tmp = File(file.parentFile, "state_snapshot.json.tmp")
            tmp.writeText(json.encodeToString(snapshot))
            if (!tmp.renameTo(file)) {
                file.delete()
                tmp.renameTo(file)
            }
        } catch (_: Exception) {
            // 快照只是离线兜底，写失败不影响在线使用
        }
    }
}