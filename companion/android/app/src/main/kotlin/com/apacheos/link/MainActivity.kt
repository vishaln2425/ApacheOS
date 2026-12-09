package com.apacheos.link

import android.Manifest
import android.app.Activity
import android.content.ComponentName
import android.content.Intent
import android.content.pm.PackageManager
import android.net.Uri
import android.os.Bundle
import android.os.Handler
import android.os.Looper
import android.os.PowerManager
import android.media.projection.MediaProjectionManager
import android.provider.Settings
import android.view.Gravity
import android.widget.Button
import android.widget.LinearLayout
import android.widget.TextView

/** Setup screen: grants permissions, enables notification access, shows link status. */
class MainActivity : Activity() {

    private val main = Handler(Looper.getMainLooper())
    private lateinit var statusView: TextView
    private lateinit var checklistView: TextView
    private lateinit var mirrorButton: Button

    private val refresh = object : Runnable {
        override fun run() {
            render()
            main.postDelayed(this, 1000)
        }
    }

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        val pad = (20 * resources.displayMetrics.density).toInt()
        val root = LinearLayout(this).apply {
            orientation = LinearLayout.VERTICAL
            setPadding(pad, pad * 2, pad, pad)
            gravity = Gravity.TOP
        }
        root.addView(TextView(this).apply { text = "ApacheOS Link"; textSize = 26f })
        statusView = TextView(this).apply { textSize = 18f; setPadding(0, pad, 0, pad) }
        checklistView = TextView(this).apply { textSize = 15f; setPadding(0, 0, 0, pad) }
        root.addView(statusView)
        root.addView(checklistView)
        root.addView(button("1. Grant phone, contacts, call log & notification permissions") {
            requestPermissions(PERMISSIONS, 1)
        })
        root.addView(button("2. Enable notification access") {
            startActivity(Intent(Settings.ACTION_NOTIFICATION_LISTENER_SETTINGS))
        })
        root.addView(button("3. Allow running in background") {
            startActivity(
                Intent(Settings.ACTION_REQUEST_IGNORE_BATTERY_OPTIMIZATIONS, Uri.parse("package:$packageName"))
            )
        })
        mirrorButton = button("Mirror map to tablet") {
            if (MirrorService.isRunning) MirrorService.stop(this)
            else startActivityForResult(
                getSystemService(MediaProjectionManager::class.java).createScreenCaptureIntent(), REQ_MIRROR,
            )
        }
        root.addView(mirrorButton)
        root.addView(button("Resync with tablet") { LinkService.instance?.resync() })
        setContentView(root)
    }

    override fun onResume() {
        super.onResume()
        main.post(refresh)
    }

    override fun onPause() {
        super.onPause()
        main.removeCallbacks(refresh)
    }

    @Deprecated("Activity result API is not used in this dependency-free app")
    override fun onActivityResult(requestCode: Int, resultCode: Int, data: Intent?) {
        super.onActivityResult(requestCode, resultCode, data)
        if (requestCode == REQ_MIRROR && resultCode == RESULT_OK && data != null) {
            MirrorService.start(this, resultCode, data)
        }
    }

    override fun onRequestPermissionsResult(requestCode: Int, permissions: Array<out String>, grantResults: IntArray) {
        super.onRequestPermissionsResult(requestCode, permissions, grantResults)
        LinkService.instance?.resync()
        render()
    }

    private fun render() {
        val linked = LinkService.instance?.isLinked() == true
        statusView.text = (if (linked) "● " else "○ ") + LinkService.status +
            if (MirrorService.isRunning) "\n▶ " + MirrorService.status else ""
        mirrorButton.text = if (MirrorService.isRunning) "Stop map mirroring" else "Mirror map to tablet"
        val missing = PERMISSIONS.filter { checkSelfPermission(it) != PackageManager.PERMISSION_GRANTED }
        val listener = Settings.Secure.getString(contentResolver, "enabled_notification_listeners")
            ?.contains(ComponentName(this, LinkService::class.java).flattenToString()) == true
        val battery = getSystemService(PowerManager::class.java).isIgnoringBatteryOptimizations(packageName)
        checklistView.text = listOf(
            mark(missing.isEmpty()) + " Permissions" + if (missing.isEmpty()) "" else " (${missing.size} missing)",
            mark(listener) + " Notification access",
            mark(battery) + " Background running allowed",
        ).joinToString("\n")
    }

    private fun mark(ok: Boolean) = if (ok) "✓" else "✗"

    private fun button(label: String, onClick: () -> Unit) = Button(this).apply {
        text = label
        isAllCaps = false
        minHeight = (48 * resources.displayMetrics.density).toInt()
        setOnClickListener { onClick() }
    }

    companion object {
        private const val REQ_MIRROR = 7
        private val PERMISSIONS = arrayOf(
            Manifest.permission.READ_CONTACTS,
            Manifest.permission.READ_CALL_LOG,
            Manifest.permission.READ_PHONE_STATE,
            Manifest.permission.CALL_PHONE,
            Manifest.permission.ANSWER_PHONE_CALLS,
            Manifest.permission.POST_NOTIFICATIONS,
        )
    }
}
