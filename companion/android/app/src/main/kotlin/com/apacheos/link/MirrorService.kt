package com.apacheos.link

import android.app.Notification
import android.app.NotificationChannel
import android.app.NotificationManager
import android.app.PendingIntent
import android.app.Service
import android.content.Context
import android.content.Intent
import android.content.pm.ServiceInfo
import android.content.res.Configuration
import android.hardware.display.DisplayManager
import android.hardware.display.VirtualDisplay
import android.media.MediaCodec
import android.media.MediaCodecInfo
import android.media.MediaFormat
import android.media.projection.MediaProjection
import android.media.projection.MediaProjectionManager
import android.net.ConnectivityManager
import android.net.Network
import android.net.NetworkCapabilities
import android.net.NetworkRequest
import android.os.Bundle
import android.os.Handler
import android.os.HandlerThread
import android.os.IBinder
import android.os.PowerManager
import android.view.Surface
import android.view.WindowManager
import java.io.OutputStream
import java.net.InetSocketAddress
import java.net.Socket
import kotlin.concurrent.thread

/**
 * Mirrors the phone screen (or the single app picked in Android's share dialog, e.g. Google Maps)
 * to the ApacheOS tablet as a raw H.264 Annex-B stream on 192.168.50.1:5301.
 */
class MirrorService : Service() {

    private val handlerThread = HandlerThread("mirror").apply { start() }
    private val handler = Handler(handlerThread.looper)
    private var projection: MediaProjection? = null
    private var display: VirtualDisplay? = null
    private var codec: MediaCodec? = null
    private var inputSurface: Surface? = null
    private var wakeLock: PowerManager.WakeLock? = null
    private var encW = 0
    private var encH = 0

    @Volatile private var running = false
    @Volatile private var wifi: Network? = null
    @Volatile private var out: OutputStream? = null
    @Volatile private var socket: Socket? = null
    @Volatile private var needKey = true

    private val cm by lazy { getSystemService(ConnectivityManager::class.java) }
    private val netCallback = object : ConnectivityManager.NetworkCallback() {
        override fun onAvailable(network: Network) { wifi = network }
        override fun onLost(network: Network) { if (wifi == network) { wifi = null; closeSocket() } }
    }

    override fun onBind(intent: Intent?): IBinder? = null

    override fun onStartCommand(intent: Intent?, flags: Int, startId: Int): Int {
        if (intent?.action == ACTION_STOP) {
            stopSelf()
            return START_NOT_STICKY
        }
        if (running) return START_NOT_STICKY
        startForeground(NOTIF_ID, buildNotification(), ServiceInfo.FOREGROUND_SERVICE_TYPE_MEDIA_PROJECTION)
        val code = intent?.getIntExtra(EXTRA_CODE, 0) ?: 0
        val data = intent?.getParcelableExtra(EXTRA_DATA, Intent::class.java)
        if (data == null) {
            stopSelf()
            return START_NOT_STICKY
        }
        val mp = getSystemService(MediaProjectionManager::class.java).getMediaProjection(code, data)
        if (mp == null) {
            stopSelf()
            return START_NOT_STICKY
        }
        projection = mp
        mp.registerCallback(object : MediaProjection.Callback() {
            override fun onStop() { stopSelf() }
        }, handler)

        running = true
        isRunning = true
        status = "Mirroring: waiting for tablet"
        cm.requestNetwork(
            NetworkRequest.Builder()
                .addTransportType(NetworkCapabilities.TRANSPORT_WIFI)
                .removeCapability(NetworkCapabilities.NET_CAPABILITY_INTERNET)
                .build(),
            netCallback,
        )
        @Suppress("DEPRECATION")
        wakeLock = getSystemService(PowerManager::class.java)
            .newWakeLock(PowerManager.SCREEN_DIM_WAKE_LOCK, "apacheos:mirror")
            .apply { acquire(6 * 60 * 60 * 1000L) }

        val (w, h, dpi) = targetSize()
        startEncoder(w, h)
        display = mp.createVirtualDisplay(
            "ApacheOSMirror", w, h, dpi,
            DisplayManager.VIRTUAL_DISPLAY_FLAG_AUTO_MIRROR, inputSurface, null, handler,
        )
        thread(name = "mirror-net", isDaemon = true) { connectLoop() }
        thread(name = "mirror-enc", isDaemon = true) { drainLoop() }
        return START_NOT_STICKY
    }

    override fun onConfigurationChanged(newConfig: Configuration) {
        super.onConfigurationChanged(newConfig)
        if (!running) return
        handler.post {
            val (w, h, dpi) = targetSize()
            if (w == encW && h == encH) return@post
            val old = codec
            startEncoder(w, h)
            display?.resize(w, h, dpi)
            display?.surface = inputSurface
            runCatching { old?.stop() }
            runCatching { old?.release() }
        }
    }

    override fun onDestroy() {
        running = false
        isRunning = false
        status = "Mirroring stopped"
        runCatching { display?.release() }
        runCatching { codec?.stop() }
        runCatching { codec?.release() }
        runCatching { projection?.stop() }
        runCatching { cm.unregisterNetworkCallback(netCallback) }
        wakeLock?.let { if (it.isHeld) it.release() }
        closeSocket()
        handlerThread.quitSafely()
        super.onDestroy()
    }

    /** Short side 576 px, long side scaled to the phone's aspect ratio, both multiples of 16. */
    private fun targetSize(): Triple<Int, Int, Int> {
        val b = getSystemService(WindowManager::class.java).maximumWindowMetrics.bounds
        val sw = b.width().coerceAtLeast(1)
        val sh = b.height().coerceAtLeast(1)
        val short = 576
        val long = ((short.toFloat() * maxOf(sw, sh) / minOf(sw, sh)) / 16f).toInt() * 16
        val dpi = (resources.displayMetrics.densityDpi * short / minOf(sw, sh)).coerceAtLeast(120)
        return if (sw <= sh) Triple(short, long, dpi) else Triple(long, short, dpi)
    }

    private fun startEncoder(w: Int, h: Int) {
        val fmt = MediaFormat.createVideoFormat(MediaFormat.MIMETYPE_VIDEO_AVC, w, h).apply {
            setInteger(MediaFormat.KEY_COLOR_FORMAT, MediaCodecInfo.CodecCapabilities.COLOR_FormatSurface)
            setInteger(MediaFormat.KEY_BIT_RATE, 3_000_000)
            setInteger(MediaFormat.KEY_FRAME_RATE, 24)
            setInteger(MediaFormat.KEY_I_FRAME_INTERVAL, 1)
            setInteger(MediaFormat.KEY_PROFILE, MediaCodecInfo.CodecProfileLevel.AVCProfileBaseline)
            setInteger(MediaFormat.KEY_LEVEL, MediaCodecInfo.CodecProfileLevel.AVCLevel31)
            setInteger(MediaFormat.KEY_PREPEND_HEADER_TO_SYNC_FRAMES, 1)
            setLong(MediaFormat.KEY_REPEAT_PREVIOUS_FRAME_AFTER, 100_000L)
        }
        val c = MediaCodec.createEncoderByType(MediaFormat.MIMETYPE_VIDEO_AVC)
        c.configure(fmt, null, null, MediaCodec.CONFIGURE_FLAG_ENCODE)
        inputSurface = c.createInputSurface()
        c.start()
        codec = c
        encW = w
        encH = h
        needKey = true
    }

    private fun drainLoop() {
        val info = MediaCodec.BufferInfo()
        var config: ByteArray? = null
        var buf = ByteArray(256 * 1024)
        while (running) {
            val c = codec ?: break
            val idx = try { c.dequeueOutputBuffer(info, 20_000) } catch (e: IllegalStateException) { Thread.sleep(20); continue }
            if (idx < 0) continue
            val bb = c.getOutputBuffer(idx)
            if (bb != null && info.size > 0) {
                if (info.size > buf.size) buf = ByteArray(info.size * 2)
                bb.position(info.offset)
                bb.get(buf, 0, info.size)
                val isConfig = info.flags and MediaCodec.BUFFER_FLAG_CODEC_CONFIG != 0
                val isKey = info.flags and MediaCodec.BUFFER_FLAG_KEY_FRAME != 0
                if (isConfig) {
                    config = buf.copyOf(info.size)
                } else {
                    val o = out
                    if (o != null) {
                        if (needKey && !isKey) {
                            requestKeyFrame(c)
                        } else {
                            try {
                                if (needKey) config?.let { o.write(it) }
                                o.write(buf, 0, info.size)
                                needKey = false
                            } catch (e: Exception) {
                                closeSocket()
                            }
                        }
                    }
                }
            }
            runCatching { c.releaseOutputBuffer(idx, false) }
        }
    }

    private fun requestKeyFrame(c: MediaCodec) {
        runCatching { c.setParameters(Bundle().apply { putInt(MediaCodec.PARAMETER_KEY_REQUEST_SYNC_FRAME, 0) }) }
    }

    private fun connectLoop() {
        while (running) {
            val net = wifi
            if (out == null && net != null) {
                try {
                    val s = net.socketFactory.createSocket() as Socket
                    s.connect(InetSocketAddress(LinkConnection.HOST, PORT), 3000)
                    s.tcpNoDelay = true
                    s.sendBufferSize = 512 * 1024
                    socket = s
                    needKey = true
                    out = s.getOutputStream()
                    codec?.let { requestKeyFrame(it) }
                    status = "Mirroring to tablet"
                } catch (e: Exception) {
                    status = "Mirroring: tablet not reachable"
                    closeSocket()
                }
            }
            Thread.sleep(1000)
        }
    }

    private fun closeSocket() {
        out = null
        runCatching { socket?.close() }
        socket = null
        if (running) status = "Mirroring: reconnecting"
    }

    private fun buildNotification(): Notification {
        val nm = getSystemService(NotificationManager::class.java)
        nm.createNotificationChannel(NotificationChannel(CHANNEL, "Map mirroring", NotificationManager.IMPORTANCE_LOW))
        val stop = PendingIntent.getService(
            this, 0, Intent(this, MirrorService::class.java).setAction(ACTION_STOP), PendingIntent.FLAG_IMMUTABLE,
        )
        return Notification.Builder(this, CHANNEL)
            .setSmallIcon(android.R.drawable.ic_menu_compass)
            .setContentTitle("Mirroring to ApacheOS")
            .setContentText("Keep the map open; the screen stays on while mirroring")
            .setOngoing(true)
            .addAction(Notification.Action.Builder(null, "Stop", stop).build())
            .build()
    }

    companion object {
        const val PORT = 5301
        const val EXTRA_CODE = "code"
        const val EXTRA_DATA = "data"
        const val ACTION_STOP = "com.apacheos.link.STOP_MIRROR"
        private const val CHANNEL = "mirror"
        private const val NOTIF_ID = 2

        @Volatile var isRunning = false
        @Volatile var status = ""

        fun start(context: Context, code: Int, data: Intent) {
            context.startForegroundService(
                Intent(context, MirrorService::class.java).putExtra(EXTRA_CODE, code).putExtra(EXTRA_DATA, data)
            )
        }

        fun stop(context: Context) {
            context.startService(Intent(context, MirrorService::class.java).setAction(ACTION_STOP))
        }
    }
}
