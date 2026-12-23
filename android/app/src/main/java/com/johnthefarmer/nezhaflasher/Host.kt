package com.johnthefarmer.nezhaflasher

import android.annotation.SuppressLint
import android.content.ClipData
import android.content.ClipboardManager
import android.content.Context
import android.content.Intent
import android.net.Uri
import android.os.Handler
import android.os.Looper
import androidx.core.content.FileProvider
import java.io.File
import java.io.FileOutputStream
import java.io.IOException
import java.net.HttpURLConnection
import java.net.URL
import java.nio.ByteBuffer
import java.security.MessageDigest

/** What the native code calls. The names and signatures are used in platform_android.cpp. */
@Suppress("unused")
@SuppressLint("StaticFieldLeak")
object Host {
    lateinit var app: FlasherApp
    var activity: MainActivity? = null
    private val main = Handler(Looper.getMainLooper())

    // ---------- window ----------

    @JvmStatic
    fun showKeyboard(show: Boolean) {
        main.post { activity?.showKeyboard(show) }
    }

    @JvmStatic
    fun pick(folder: Boolean) {
        main.post { activity?.pick(folder) }
    }

    @JvmStatic
    fun copy(text: String) {
        main.post {
            val clipboard = app.getSystemService(Context.CLIPBOARD_SERVICE) as ClipboardManager
            clipboard.setPrimaryClip(ClipData.newPlainText("Flasher", text))
        }
    }

    @JvmStatic
    fun openUrl(url: String) {
        main.post { runCatching { activity?.startActivity(Intent(Intent.ACTION_VIEW, Uri.parse(url))) } }
    }

    @JvmStatic
    fun shareLog(path: String) {
        main.post {
            val uri = FileProvider.getUriForFile(app, app.packageName + ".files", File(path))
            val send = Intent(Intent.ACTION_SEND).setType("text/plain").putExtra(Intent.EXTRA_STREAM, uri).addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION)
            send.clipData = ClipData.newRawUri(null, uri)
            activity?.startActivity(Intent.createChooser(send, null))
        }
    }

    @JvmStatic
    fun quit() {
        main.post { activity?.finishAndRemoveTask() }
    }

    @JvmStatic
    fun askUsbAccess() = app.usb.askAgain()

    @JvmStatic
    fun jobStarted() {
        main.post { activity?.jobStarted() }
    }

    // ---------- network ----------

    private fun connect(address: String, accept: String): HttpURLConnection {
        val c = URL(address).openConnection() as HttpURLConnection
        c.connectTimeout = 20_000
        c.readTimeout = 30_000
        c.instanceFollowRedirects = false
        c.setRequestProperty("User-Agent", "LOS-Xiaomi17Ultra-Flasher")
        c.setRequestProperty("Accept-Encoding", "identity")
        if (accept.isNotEmpty()) c.setRequestProperty("Accept", accept)
        if (c.url.host == "api.github.com") c.setRequestProperty("X-GitHub-Api-Version", "2022-11-28")
        return c
    }

    /** Follows redirects by hand, so the headers above are sent to each server. Only HTTPS is accepted. */
    private fun request(address: String, accept: String, prepare: (HttpURLConnection, Int) -> Unit): HttpURLConnection {
        var url = address
        for (hop in 0 until 6) {
            if (!url.startsWith("https://")) throw IOException("Not a secure address")
            val c = connect(url, accept)
            prepare(c, hop)
            if (c.responseCode !in intArrayOf(301, 302, 303, 307, 308)) return c
            url = URL(URL(url), c.getHeaderField("Location") ?: throw IOException("Bad redirect")).toString()
            c.disconnect()
        }
        throw IOException("Too many redirects")
    }

    @JvmStatic
    fun httpGet(url: String, accept: String, etag: String): Array<String> = try {
        val c = request(url, accept) { c, hop -> if (hop == 0 && etag.isNotEmpty()) c.setRequestProperty("If-None-Match", etag) }
        val status = c.responseCode
        val body = (if (status >= 400) c.errorStream else c.inputStream)?.use { it.readBytes() } ?: ByteArray(0)
        arrayOf(
            status.toString(), String(body), "", c.getHeaderField("ETag").orEmpty(),
            c.getHeaderField("X-RateLimit-Remaining").orEmpty(), c.getHeaderField("X-RateLimit-Reset").orEmpty(),
        ).also { c.disconnect() }
    } catch (e: IOException) {
        Native.log("Request failed: $e")
        arrayOf("0", "", "No internet connection or the server did not answer", "", "", "")
    }

    /** Downloads to a .part file first and goes on where an earlier try stopped. Returns the error, or nothing. */
    @JvmStatic
    fun httpDownload(url: String, dest: String, handle: Long): String {
        val part = File("$dest.part")
        var have = part.length()
        val c = try {
            request(url, "application/octet-stream") { c, _ -> if (have > 0) c.setRequestProperty("Range", "bytes=$have-") }
        } catch (e: IOException) {
            Native.log("Download failed: $e")
            return "No internet connection or the server did not answer"
        }
        try {
            when (c.responseCode) {
                416 -> if (have > 0) return if (part.renameTo(File(dest))) "" else "Cannot finish the download file"
                200 -> have = 0
                206 -> Unit
                else -> return "Download failed (HTTP ${c.responseCode})"
            }
            if (c.responseCode == 416) return "Download failed (HTTP 416)"
            val total = c.contentLengthLong.let { if (it >= 0) it + have else 0 }
            val out = try {
                FileOutputStream(part, have > 0)
            } catch (e: IOException) {
                return "Cannot write to the download folder"
            }
            var done = have
            out.use {
                val buffer = ByteArray(1 shl 18)
                val input = try {
                    c.inputStream
                } catch (e: IOException) {
                    return LOST
                }
                while (true) {
                    val n = try {
                        input.read(buffer)
                    } catch (e: IOException) {
                        Native.log("Download interrupted: $e")
                        return LOST
                    }
                    if (n < 0) break
                    try {
                        out.write(buffer, 0, n)
                    } catch (e: IOException) {
                        return "Storage is full or not writable"
                    }
                    done += n
                    if (!Native.downloadProgress(handle, done, total)) return "Cancelled"
                }
            }
            if (total > 0 && done != total) return "Download incomplete. Start again to resume."
            return if (part.renameTo(File(dest))) "" else "Cannot finish the download file"
        } finally {
            c.disconnect()
        }
    }

    private const val LOST = "Connection lost. Start again to resume."

    // ---------- hashes ----------

    @JvmStatic
    fun digest(algorithm: String): MessageDigest = MessageDigest.getInstance(algorithm)

    @JvmStatic
    fun digestUpdate(digest: MessageDigest, data: ByteBuffer, size: Int) {
        data.clear()
        data.limit(size)
        digest.update(data)
    }

    @JvmStatic
    fun digestHex(digest: MessageDigest): String = digest.digest().joinToString("") { "%02x".format(it) }
}
