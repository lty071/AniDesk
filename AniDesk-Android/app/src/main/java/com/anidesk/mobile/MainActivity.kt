package com.anidesk.mobile

import android.os.Bundle
import androidx.activity.ComponentActivity
import androidx.activity.compose.setContent
import androidx.activity.enableEdgeToEdge
import com.anidesk.mobile.ui.AniDeskApp
import com.anidesk.mobile.ui.theme.AniDeskTheme

class MainActivity : ComponentActivity() {
    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        enableEdgeToEdge()
        setContent {
            AniDeskTheme {
                AniDeskApp()
            }
        }
    }
}