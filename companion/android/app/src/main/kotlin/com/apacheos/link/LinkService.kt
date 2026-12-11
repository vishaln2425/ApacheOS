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
import android.graphics.Bitmap
import android.graphics.ImageDecoder
import android.provider.CallLog
import android.provider.ContactsContract
import android.text.format.DateUtils
import android.util.Base64
import java.text.SimpleDateFormat
import java.util.Calendar
import java.util.Locale
import android.service.notification.NotificationListenerService
import android.service.notification.StatusBarNotification
import android.telecom.TelecomManager
import android.telephony.TelephonyCallback
import android.telephony.TelephonyManager
import org.json.JSONObject
import java.io.ByteArrayOutputStream
import java.net.URL
import java.nio.ByteBuffer
import java.util.concurrent.Executors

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
    private var lastArtKey = ""
    private var artGen = 0
    private val artWorker = Executors.newSingleThreadExecutor()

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
            if (link.isConnected) link.send(JSONObject().put("t", "batt").put("pct", batteryPct()).put("signal", signalLevel()))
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
                .put("battery", batteryPct()).put("signal", signalLevel())
        )
        runCatching { activeNotifications }.getOrNull()?.forEach { sbn -> notifJson(sbn)?.let { link.send(it) } }
        lastMediaJson = ""
        lastArtKey = ""
        sendMedia()
        sendCallState()
        sendContacts()
        sendCallLog()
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
                if (state == TelephonyManager.CALL_STATE_IDLE) main.postDelayed({ sendCallLog() }, 2000)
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
                        ContactsContract.CommonDataKinds.Phone.STARRED,
                    ),
                    null, null,
                    "${ContactsContract.CommonDataKinds.Phone.DISPLAY_NAME} COLLATE NOCASE ASC",
                )?.use { c ->
                    while (c.moveToNext() && seen.size < MAX_CONTACTS) {
                        val name = c.getString(0).orEmpty()
                        val number = c.getString(1).orEmpty().filter { it.isDigit() || it == '+' }
                        if (number.isEmpty() || !seen.add(number.takeLast(10))) continue
                        link.send(
                            JSONObject().put("t", "contact").put("name", name).put("number", number)
                                .put("fav", if (c.getInt(2) != 0) 1 else 0)
                        )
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
        json.put("speed", ps?.playbackSpeed ?: 1f)
        sendArt(md)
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
            "like" -> c.playbackState?.customActions?.firstOrNull { a ->
                val n = a.name.toString().lowercase()
                listOf("like", "heart", "save", "favourite", "favorite", "add").any { it in n }
            }?.let { tc.sendCustomAction(it, null) }
            "speed" -> {
                val cur = c.playbackState?.playbackSpeed ?: 1f
                tc.setPlaybackSpeed(if (cur < 1.25f) 1.5f else if (cur < 1.75f) 2f else 1f)
            }
            else -> if (cmd.startsWith("seek ")) {
                val delta = cmd.removePrefix("seek ").trim().toLongOrNull() ?: return
                val ps = c.playbackState ?: return
                var pos = ps.position
                if (ps.state == PlaybackState.STATE_PLAYING && ps.lastPositionUpdateTime > 0) {
                    pos += ((SystemClock.elapsedRealtime() - ps.lastPositionUpdateTime) * ps.playbackSpeed).toLong()
                }
                tc.seekTo((pos + delta).coerceAtLeast(0))
            }
        }
    }

    /**
     * Album art as a square ART_DIM JPEG, sent once per change. Sources in order: the embedded
     * bitmaps, then the URI keys (many apps only publish a URI), loaded off the main thread.
     */
    private fun sendArt(md: MediaMetadata?) {
        val bmp = md?.getBitmap(MediaMetadata.METADATA_KEY_ALBUM_ART)
            ?: md?.getBitmap(MediaMetadata.METADATA_KEY_ART)
            ?: md?.getBitmap(MediaMetadata.METADATA_KEY_DISPLAY_ICON)
        val uri = if (bmp != null) null else ART_URI_KEYS.firstNotNullOfOrNull { k -> md?.getString(k)?.takeIf { it.isNotBlank() } }
        val title = md?.getString(MediaMetadata.METADATA_KEY_TITLE)
        val key = when {
            bmp != null -> "b:${System.identityHashCode(bmp)}:${bmp.generationId}:$title"
            uri != null -> "u:$uri"
            else -> "none"
        }
        if (key == lastArtKey) return
        lastArtKey = key
        val gen = ++artGen
        if (bmp == null && uri == null) {
            link.send(JSONObject().put("t", "art").put("w", 0).put("h", 0))
            return
        }
        artWorker.execute {
            val jpeg = runCatching { (bmp ?: loadArtUri(Uri.parse(uri)))?.let { encodeArt(it) } }.getOrNull()
            main.post {
                if (gen != artGen) return@post
                if (jpeg == null) {
                    link.send(JSONObject().put("t", "art").put("w", 0).put("h", 0))
                    return@post
                }
                link.send(
                    JSONObject().put("t", "art").put("fmt", "jpeg").put("w", ART_DIM).put("h", ART_DIM)
                        .put("len", jpeg.size).put("data", Base64.encodeToString(jpeg, Base64.NO_WRAP))
                )
            }
        }
    }

    private fun loadArtUri(uri: Uri): Bitmap? {
        val src = when (uri.scheme) {
            "http", "https" -> {
                val conn = URL(uri.toString()).openConnection().apply { connectTimeout = 4000; readTimeout = 4000 }
                ImageDecoder.createSource(ByteBuffer.wrap(conn.getInputStream().use { it.readBytes() }))
            }
            else -> {
                val bytes = contentResolver.openInputStream(uri)?.use { it.readBytes() } ?: return null
                ImageDecoder.createSource(ByteBuffer.wrap(bytes))
            }
        }
        return ImageDecoder.decodeBitmap(src) { dec, info, _ ->
            dec.allocator = ImageDecoder.ALLOCATOR_SOFTWARE
            val m = minOf(info.size.width, info.size.height)
            var sample = 1
            while (m / (sample * 2) >= ART_DIM) sample *= 2
            dec.setTargetSampleSize(sample)
        }
    }

    /** Centre-crop to a square, scale to ART_DIM, JPEG-encode. */
    private fun encodeArt(src: Bitmap): ByteArray {
        val soft = if (src.config == Bitmap.Config.HARDWARE) src.copy(Bitmap.Config.ARGB_8888, false) else src
        val s = minOf(soft.width, soft.height)
        val square = Bitmap.createBitmap(soft, (soft.width - s) / 2, (soft.height - s) / 2, s, s)
        val scaled = Bitmap.createScaledBitmap(square, ART_DIM, ART_DIM, true)
        val out = ByteArrayOutputStream(48 * 1024)
        scaled.compress(Bitmap.CompressFormat.JPEG, ART_JPEG_QUALITY, out)
        return out.toByteArray()
    }

    /** Recent calls, newest first, with the time already formatted for the tablet's list. */
    private fun sendCallLog() {
        if (!::link.isInitialized || !granted(Manifest.permission.READ_CALL_LOG)) return
        link.send(JSONObject().put("t", "calls_begin"))
        runCatching {
            contentResolver.query(
                CallLog.Calls.CONTENT_URI,
                arrayOf(
                    CallLog.Calls.CACHED_NAME, CallLog.Calls.NUMBER, CallLog.Calls.TYPE, CallLog.Calls.DATE,
                    CallLog.Calls.CACHED_NUMBER_TYPE, CallLog.Calls.CACHED_NUMBER_LABEL, CallLog.Calls.NUMBER_PRESENTATION,
                ),
                null, null, "${CallLog.Calls.DATE} DESC",
            )?.use { c ->
                var n = 0
                while (c.moveToNext() && n < MAX_CALLS) {
                    val type = c.getInt(2)
                    val kind = when (type) {
                        CallLog.Calls.MISSED_TYPE, CallLog.Calls.REJECTED_TYPE -> "missed"
                        CallLog.Calls.OUTGOING_TYPE -> "out"
                        else -> "in"
                    }
                    val presentation = c.getInt(6)
                    val label = if (presentation != CallLog.Calls.PRESENTATION_ALLOWED) "Private"
                    else ContactsContract.CommonDataKinds.Phone.getTypeLabel(resources, c.getInt(4), c.getString(5).orEmpty()).toString()
                    link.send(
                        JSONObject().put("t", "call_log")
                            .put("name", c.getString(0).orEmpty())
                            .put("number", c.getString(1).orEmpty())
                            .put("kind", kind)
                            .put("label", label)
                            .put("when", whenLabel(c.getLong(3)))
                    )
                    n++
                }
            }
        }
        link.send(JSONObject().put("t", "calls_end"))
    }

    private fun whenLabel(ms: Long): String {
        val time = SimpleDateFormat("H:mm", Locale.getDefault()).format(ms)
        if (DateUtils.isToday(ms)) return "Today, $time"
        val y = Calendar.getInstance().apply { add(Calendar.DAY_OF_YEAR, -1) }
        val d = Calendar.getInstance().apply { timeInMillis = ms }
        if (y.get(Calendar.YEAR) == d.get(Calendar.YEAR) && y.get(Calendar.DAY_OF_YEAR) == d.get(Calendar.DAY_OF_YEAR)) return "Yesterday, $time"
        return SimpleDateFormat("d MMM", Locale.getDefault()).format(ms)
    }

    private fun signalLevel(): Int = runCatching {
        getSystemService(TelephonyManager::class.java).signalStrength?.level ?: -1
    }.getOrDefault(-1)

    private fun appLabel(pkg: String): String = runCatching {
        packageManager.getApplicationLabel(packageManager.getApplicationInfo(pkg, 0)).toString()
    }.getOrDefault(pkg)

    private fun batteryPct(): Int = getSystemService(BatteryManager::class.java)
        .getIntProperty(BatteryManager.BATTERY_PROPERTY_CAPACITY)

    private fun granted(permission: String) = checkSelfPermission(permission) == PackageManager.PERMISSION_GRANTED

    companion object {
        private const val MAX_CONTACTS = 1000
        private const val MAX_CALLS = 40
        private const val ART_DIM = 400
        private const val ART_JPEG_QUALITY = 85
        private val ART_URI_KEYS = arrayOf(
            MediaMetadata.METADATA_KEY_ALBUM_ART_URI,
            MediaMetadata.METADATA_KEY_ART_URI,
            MediaMetadata.METADATA_KEY_DISPLAY_ICON_URI,
        )

        @Volatile var instance: LinkService? = null
        @Volatile var status: String = "Notification access not enabled"
    }
}
