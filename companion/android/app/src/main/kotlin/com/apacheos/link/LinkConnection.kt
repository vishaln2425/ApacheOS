package com.apacheos.link

import android.content.Context
import android.net.ConnectivityManager
import android.net.Network
import android.net.NetworkCapabilities
import android.net.NetworkRequest
import org.json.JSONObject
import java.io.BufferedReader
import java.io.InputStreamReader
import java.io.OutputStream
import java.net.InetSocketAddress
import java.net.Socket
import java.util.concurrent.Executors
import kotlin.concurrent.thread

/**
 * Keeps one TCP connection to the ApacheOS tablet (192.168.50.1:5300).
 * The socket is bound to the Wi-Fi network explicitly: the tablet's hotspot has no internet,
 * so Android keeps mobile data as the default route and an unbound socket would never reach it.
 */
class LinkConnection(
    context: Context,
    private val onConnected: () -> Unit,
    private val onCommand: (JSONObject) -> Unit,
    private val onStatus: (String) -> Unit,
) {
    private val cm = context.getSystemService(ConnectivityManager::class.java)
    private val sender = Executors.newSingleThreadExecutor()
    private val writeLock = Any()

    @Volatile private var wifi: Network? = null
    @Volatile private var running = false
    @Volatile private var socket: Socket? = null
    @Volatile private var out: OutputStream? = null

    val isConnected: Boolean get() = out != null

    private val netCallback = object : ConnectivityManager.NetworkCallback() {
        override fun onAvailable(network: Network) {
            wifi = network
        }

        override fun onLost(network: Network) {
            if (wifi == network) {
                wifi = null
                closeSocket()
            }
        }
    }

    fun start() {
        if (running) return
        running = true
        val request = NetworkRequest.Builder()
            .addTransportType(NetworkCapabilities.TRANSPORT_WIFI)
            .removeCapability(NetworkCapabilities.NET_CAPABILITY_INTERNET)
            .build()
        cm.requestNetwork(request, netCallback)
        thread(name = "apacheos-link", isDaemon = true) { loop() }
    }

    fun stop() {
        running = false
        runCatching { cm.unregisterNetworkCallback(netCallback) }
        closeSocket()
    }

    fun send(msg: JSONObject) {
        val line = msg.toString() + "\n"
        sender.execute {
            val o = out ?: return@execute
            synchronized(writeLock) {
                try {
                    o.write(line.toByteArray(Charsets.UTF_8))
                    o.flush()
                } catch (e: Exception) {
                    closeSocket()
                }
            }
        }
    }

    private fun loop() {
        while (running) {
            val net = wifi
            if (net == null) {
                onStatus("Waiting for ApacheOS Wi-Fi")
                Thread.sleep(2000)
                continue
            }
            try {
                onStatus("Connecting to $HOST:$PORT")
                val s = net.socketFactory.createSocket() as Socket
                s.connect(InetSocketAddress(HOST, PORT), 3000)
                s.soTimeout = 20_000
                s.tcpNoDelay = true
                socket = s
                out = s.getOutputStream()
                onStatus("Connected to ApacheOS")
                onConnected()
                val reader = BufferedReader(InputStreamReader(s.getInputStream(), Charsets.UTF_8))
                while (running) {
                    val line = reader.readLine() ?: break
                    if (line.isBlank()) continue
                    val msg = runCatching { JSONObject(line) }.getOrNull() ?: continue
                    when (msg.optString("t")) {
                        "ping" -> send(JSONObject().put("t", "pong"))
                        "pong", "hello" -> Unit
                        else -> onCommand(msg)
                    }
                }
                onStatus("Tablet closed the connection")
            } catch (e: Exception) {
                onStatus("Disconnected: ${e.javaClass.simpleName}")
            } finally {
                closeSocket()
            }
            if (running) Thread.sleep(2000)
        }
    }

    private fun closeSocket() {
        out = null
        runCatching { socket?.close() }
        socket = null
    }

    companion object {
        const val HOST = "192.168.50.1"
        const val PORT = 5300
    }
}
