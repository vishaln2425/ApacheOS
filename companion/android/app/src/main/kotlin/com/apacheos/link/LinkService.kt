package com.apacheos.link

import android.Manifest
import android.app.Notification
import android.content.ComponentName
import android.content.pm.PackageManager
import android.media.MediaMetadata
import android.media.session.MediaController
import android.media.session.MediaSessionManager
import android.media.session.PlaybackState
import android.net.Uri
import android.os.BatteryManager
import android.os.Build
import android.os.Bundle
import android.os.Handler
import android.os.Looper
import android.os.SystemClock
import android.provider.ContactsContract
import android.service.notification.NotificationListenerService
import android.service.notification.StatusBarNotification
import android.telecom.TelecomManager
import android.telephony.TelephonyCallback
import android.telephony.TelephonyManager
import org.json.JSONObject

/**
 * Runs for as long as notification access is enabled. It owns the tablet connection and mirrors
 * notifications, music, calls and contacts to ApacheOS; it executes the tablet's commands on the phone.
 */
class LinkService : NotificationListenerService() {

    private val main = Handler(Looper.getMainLooper())
    private lateinit var link: LinkConnection
    private var media: MediaController? = null
    private var callCallback: TelephonyCallback? = null
    private var callState = TelephonyManager.CALL_STATE_IDLE
    private var dialedNumber = ""
    private var lastMediaJson = ""

    private val component by lazy { ComponentName(this, LinkService::class.java) }
    private val sessions by lazy { getSystemService(MediaSessionManager::class.java) }

    private val mediaCallback = object : MediaController.Callback() {
        override fun onPlaybackStateChanged(state: PlaybackState?) = sendMedia()
        override fun onMetadataChanged(metadata: MediaMetadata?) = sendMedia()
        override fun onSessionDestroyed() = pickMediaSession()
    }

    private val sessionsListener = MediaSessionManager.OnActiveSessionsChangedListener { pickMediaSession() }

    private val batteryTick = object : Runnable {
        override fun run() {
            if (link.isConnected) link.send(JSONObject().put("t", "batt").put("pct", batteryPct()))
            main.postDelayed(this, 60_000)
        }
    }

    override fun onListenerConnected() {
        instance = this
        link = LinkConnection(
            this,
            onConnected = { main.post { fullSync() } },
            onCommand = { msg -> main.post { handleCommand(msg) } },
            onStatus = { s -> status = s },
        )
        link.start()
        runCatching { sessions.addOnActiveSessionsChangedListener(sessionsListener, component, main) }
        pickMediaSession()
        registerCallState()
        main.postDelayed(batteryTick, 60_000)
    }

    override fun onListenerDisconnected() {
        main.removeCallbacksAndMessages(null)
        runCatching { sessions.removeOnActiveSessionsChangedListener(sessionsListener) }
        media?.unregisterCallback(mediaCallback)
        unregisterCallState()
        link.stop()
        instance = null
        status = "Notification access disconnected"
        requestRebind(component)
    }

    override fun onNotificationPosted(sbn: StatusBarNotification) {
        if (!::link.isInitialized) return
        if (sbn.notification.category == Notification.CATEGORY_CALL) sendCallState()
        notifJson(sbn)?.let { link.send(it) }
    }

    override fun onNotificationRemoved(sbn: StatusBarNotification) {
        if (!::link.isInitialized) return
        link.send(JSONObject().put("t", "notif_rm").put("key", sbn.key))
    }

    fun resync() {
        if (::link.isInitialized) main.post { registerCallState(); fullSync() }
    }

    fun isLinked(): Boolean = ::link.isInitialized && link.isConnected

    private fun fullSync() {
        link.send(
            JSONObject().put("t", "hello").put("device", "${Build.MANUFACTURER} ${Build.MODEL}")
                .put("battery", batteryPct())
        )
        runCatching { activeNotifications }.getOrNull()?.forEach { sbn -> notifJson(sbn)?.let { link.send(it) } }
        lastMediaJson = ""
        sendMedia()
        sendCallState()
        sendContacts()
    }

    private fun notifJson(sbn: StatusBarNotification): JSONObject? {
        val n = sbn.notification
        if (sbn.packageName == packageName) return null
        if (n.flags and Notification.FLAG_GROUP_SUMMARY != 0) return null
        if (n.category == Notification.CATEGORY_TRANSPORT || n.category == Notification.CATEGORY_CALL) return null
        if (sbn.isOngoing) return null
        val extras = n.extras
        val title = extras.getCharSequence(Notification.EXTRA_TITLE)?.toString().orEmpty()
        val text = (extras.getCharSequence(Notification.EXTRA_BIG_TEXT) ?: extras.getCharSequence(Notification.EXTRA_TEXT))
            ?.toString().orEmpty()
        if (title.isEmpty() && text.isEmpty()) return null
        return JSONObject()
            .put("t", "notif")
            .put("key", sbn.key)
            .put("app", appLabel(sbn.packageName))
            .put("title", title)
            .put("text", text.take(240))
            .put("time", sbn.postTime)
    }

    private fun handleCommand(msg: JSONObject) {
        when (msg.optString("t")) {
            "dial" -> dial(msg.optString("number"))
            "answer" -> callAction(answer = true)
            "hangup" -> callAction(answer = false)
            "media_cmd" -> mediaCommand(msg.optString("cmd"))
            "dismiss" -> runCatching { cancelNotification(msg.optString("key")) }
            "sync" -> fullSync()
        }
    }

    private fun dial(number: String) {
        if (number.isBlank() || !granted(Manifest.permission.CALL_PHONE)) return
        dialedNumber = number
        runCatching {
            getSystemService(TelecomManager::class.java).placeCall(Uri.fromParts("tel", number, null), Bundle())
        }
        main.postDelayed({
            if (callState == TelephonyManager.CALL_STATE_IDLE && dialedNumber == number) dialedNumber = ""
        }, 15_000)
    }

    @Suppress("DEPRECATION")
    private fun callAction(answer: Boolean) {
        if (!granted(Manifest.permission.ANSWER_PHONE_CALLS)) return
        val telecom = getSystemService(TelecomManager::class.java)
        runCatching { if (answer) telecom.acceptRingingCall() else telecom.endCall() }
    }

    private fun registerCallState() {
        if (callCallback != null || !granted(Manifest.permission.READ_PHONE_STATE)) return
        val cb = object : TelephonyCallback(), TelephonyCallback.CallStateListener {
            override fun onCallStateChanged(state: Int) {
                callState = state
                if (state != TelephonyManager.CALL_STATE_OFFHOOK) dialedNumber = ""
                sendCallState()
            }
        }
        runCatching {
            getSystemService(TelephonyManager::class.java).registerTelephonyCallback(mainExecutor, cb)
            callCallback = cb
        }
    }

    private fun unregisterCallState() {
        val cb = callCallback ?: return
        runCatching { getSystemService(TelephonyManager::class.java).unregisterTelephonyCallback(cb) }
        callCallback = null
    }

    private fun sendCallState() {
        if (!::link.isInitialized) return
        val callNotif = runCatching { activeNotifications }.getOrNull()
            ?.filter { it.notification.category == Notification.CATEGORY_CALL && it.isOngoing }
            ?.maxByOrNull { it.postTime }
        val caller = callNotif?.notification?.extras?.getCharSequence(Notification.EXTRA_TITLE)?.toString().orEmpty()
        val state = when {
            callState == TelephonyManager.CALL_STATE_RINGING -> "ringing"
            callState == TelephonyManager.CALL_STATE_OFFHOOK && dialedNumber.isNotEmpty() && callNotif == null -> "dialing"
            callState == TelephonyManager.CALL_STATE_OFFHOOK -> "active"
            else -> "idle"
        }
        link.send(
            JSONObject().put("t", "call").put("state", state)
                .put("name", caller.ifEmpty { dialedNumber })
                .put("number", dialedNumber)
        )
    }

    private fun sendContacts() {
        link.send(JSONObject().put("t", "contacts_begin"))
        if (granted(Manifest.permission.READ_CONTACTS)) {
            val seen = HashSet<String>()
            runCatching {
                contentResolver.query(
                    ContactsContract.CommonDataKinds.Phone.CONTENT_URI,
                    arrayOf(
                        ContactsContract.CommonDataKinds.Phone.DISPLAY_NAME,
                        ContactsContract.CommonDataKinds.Phone.NUMBER,
                    ),
                    null, null,
                    "${ContactsContract.CommonDataKinds.Phone.DISPLAY_NAME} COLLATE NOCASE ASC",
                )?.use { c ->
                    while (c.moveToNext() && seen.size < MAX_CONTACTS) {
                        val name = c.getString(0).orEmpty()
                        val number = c.getString(1).orEmpty().filter { it.isDigit() || it == '+' }
                        if (number.isEmpty() || !seen.add(number.takeLast(10))) continue
                        link.send(JSONObject().put("t", "contact").put("name", name).put("number", number))
                    }
                }
            }
        }
        link.send(JSONObject().put("t", "contacts_end"))
    }

    private fun pickMediaSession() {
        val list = runCatching { sessions.getActiveSessions(component) }.getOrNull().orEmpty()
        val chosen = list.firstOrNull { it.playbackState?.state == PlaybackState.STATE_PLAYING } ?: list.firstOrNull()
        if (chosen?.sessionToken != media?.sessionToken) {
            media?.unregisterCallback(mediaCallback)
            media = chosen
            chosen?.registerCallback(mediaCallback, main)
        }
        sendMedia()
    }

    private fun sendMedia() {
        if (!::link.isInitialized) return
        val c = media
        val md = c?.metadata
        val ps = c?.playbackState
        val playing = ps?.state == PlaybackState.STATE_PLAYING
        var pos = ps?.position ?: 0L
        if (playing && ps != null && ps.lastPositionUpdateTime > 0) {
            pos += ((SystemClock.elapsedRealtime() - ps.lastPositionUpdateTime) * ps.playbackSpeed).toLong()
        }
        val json = JSONObject()
            .put("t", "media")
            .put("title", md?.getString(MediaMetadata.METADATA_KEY_TITLE).orEmpty())
            .put("artist", md?.getString(MediaMetadata.METADATA_KEY_ARTIST).orEmpty())
            .put("album", md?.getString(MediaMetadata.METADATA_KEY_ALBUM).orEmpty())
            .put("app", c?.packageName?.let { appLabel(it) }.orEmpty())
            .put("playing", playing)
            .put("pos", pos.coerceAtLeast(0))
            .put("dur", md?.getLong(MediaMetadata.METADATA_KEY_DURATION)?.coerceAtLeast(0) ?: 0)
        val dedupe = json.toString().replace(Regex("\"pos\":\\d+"), "")
        if (dedupe == lastMediaJson) return
        lastMediaJson = dedupe
        link.send(json)
    }

    private fun mediaCommand(cmd: String) {
        val c = media ?: return
        val tc = c.transportControls
        when (cmd) {
            "play" -> tc.play()
            "pause" -> tc.pause()
            "next" -> tc.skipToNext()
            "prev" -> tc.skipToPrevious()
            "toggle" -> if (c.playbackState?.state == PlaybackState.STATE_PLAYING) tc.pause() else tc.play()
        }
    }

    private fun appLabel(pkg: String): String = runCatching {
        packageManager.getApplicationLabel(packageManager.getApplicationInfo(pkg, 0)).toString()
    }.getOrDefault(pkg)

    private fun batteryPct(): Int = getSystemService(BatteryManager::class.java)
        .getIntProperty(BatteryManager.BATTERY_PROPERTY_CAPACITY)

    private fun granted(permission: String) = checkSelfPermission(permission) == PackageManager.PERMISSION_GRANTED

    companion object {
        private const val MAX_CONTACTS = 1000

        @Volatile var instance: LinkService? = null
        @Volatile var status: String = "Notification access not enabled"
    }
}
