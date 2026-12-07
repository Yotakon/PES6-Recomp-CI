package com.yotakon.pes6recomp

import android.content.Intent
import android.os.Bundle
import androidx.appcompat.app.AppCompatActivity
import androidx.appcompat.app.AppCompatDelegate
import com.google.android.material.appbar.MaterialToolbar
import com.google.android.material.button.MaterialButton

/** Pantalla de inicio: lanza PlayActivity. El corpus se genera en CI. */
class MainActivity : AppCompatActivity() {

    private lateinit var toolbar: MaterialToolbar
    private val prefs by lazy { getSharedPreferences("pes6recomp", MODE_PRIVATE) }

    override fun onCreate(savedInstanceState: Bundle?) {
        val night = getSharedPreferences("pes6recomp", MODE_PRIVATE).getBoolean("night", false)
        AppCompatDelegate.setDefaultNightMode(
            if (night) AppCompatDelegate.MODE_NIGHT_YES else AppCompatDelegate.MODE_NIGHT_NO
        )
        super.onCreate(savedInstanceState)
        setContentView(R.layout.activity_main)

        toolbar = findViewById(R.id.toolbar)
        updateThemeIcon(night)

        findViewById<MaterialButton>(R.id.play).setOnClickListener { play() }
        toolbar.setOnMenuItemClickListener { item ->
            when (item.itemId) {
                R.id.action_play -> {
                    play()
                    true
                }
                R.id.action_theme -> {
                    toggleTheme()
                    true
                }
                else -> false
            }
        }
    }

    private fun play() = startActivity(Intent(this, PlayActivity::class.java))

    private fun updateThemeIcon(night: Boolean) {
        val icon = if (night) R.drawable.ic_sun else R.drawable.ic_moon
        toolbar.menu.findItem(R.id.action_theme)?.setIcon(icon)
    }

    private fun toggleTheme() {
        val night = !prefs.getBoolean("night", false)
        prefs.edit().putBoolean("night", night).apply()
        AppCompatDelegate.setDefaultNightMode(
            if (night) AppCompatDelegate.MODE_NIGHT_YES else AppCompatDelegate.MODE_NIGHT_NO
        )
    }
}
