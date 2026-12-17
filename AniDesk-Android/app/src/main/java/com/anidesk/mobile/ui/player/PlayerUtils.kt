package com.anidesk.mobile.ui.player

import android.app.Activity
import android.content.Context
import android.content.ContextWrapper
import android.content.Intent
import android.net.Uri
import androidx.core.view.WindowCompat
import androidx.core.view.WindowInsetsCompat
import androidx.core.view.WindowInsetsControllerCompat
import java.util.Locale

fun openInBrowser(context: Context, url: String) {
    runCatching {
        val intent = Intent(Intent.ACTION_VIEW, Uri.parse(url)).apply {
            addFlags(Intent.FLAG_ACTIVITY_NEW_TASK)
        }
        context.startActivity(intent)
    }
}

fun formatClock(seconds: Double): String {
    val total = seconds.toLong().coerceAtLeast(0)
    val h = total / 3600
    val m = (total % 3600) / 60
    val s = total % 60
    return if (h > 0) {
        String.format(Locale.US, "%d:%02d:%02d", h, m, s)
    } else {
        String.format(Locale.US, "%02d:%02d", m, s)
    }
}

fun findActivity(context: Context): Activity? {
    var current: Context? = context
    while (current is ContextWrapper) {
        if (current is Activity) return current
        current = current.baseContext
    }
    return current as? Activity
}

fun setImmersive(activity: Activity?, enabled: Boolean) {
    if (activity == null) return
    val window = activity.window
    val controller = WindowCompat.getInsetsController(window, window.decorView)
    if (enabled) {
        controller.hide(WindowInsetsCompat.Type.systemBars())
        controller.systemBarsBehavior =
            WindowInsetsControllerCompat.BEHAVIOR_SHOW_TRANSIENT_BARS_BY_SWIPE
    } else {
        controller.show(WindowInsetsCompat.Type.systemBars())
    }
}

/** 只包含全屏播放器 iframe 的本地壳页面，避免加载 AGE 整页的广告和脚本。 */
fun buildPlayerShellHtml(iframeUrl: String): String {
    val safeUrl = iframeUrl
        .replace("&", "&amp;")
        .replace("\"", "&quot;")
        .replace("<", "&lt;")
        .replace(">", "&gt;")
    return """<!DOCTYPE html>
<html lang="zh-CN" data-anidesk-shell="1">
<head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width, initial-scale=1.0, maximum-scale=1.0, user-scalable=no, viewport-fit=cover">
<style>
html,body{margin:0;padding:0;width:100%;height:100%;background:#000;overflow:hidden;}
#playerFrame{position:fixed;inset:0;width:100%;height:100%;border:0;background:#000;display:block;}
#shellLoading{position:fixed;inset:0;display:flex;align-items:center;justify-content:center;color:#9aa0a6;font:14px -apple-system,BlinkMacSystemFont,'Segoe UI',sans-serif;background:#000;pointer-events:none;transition:opacity .2s;}
</style>
</head>
<body>
<div id="shellLoading">正在载入视频…</div>
<iframe id="playerFrame" src="$safeUrl" allow="autoplay; fullscreen; screen-wake-lock" allowfullscreen onload="var l=document.getElementById('shellLoading');if(l){l.style.opacity='0';setTimeout(function(){l.style.display='none';},200);}"></iframe>
</body>
</html>"""
}