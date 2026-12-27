package com.johnthefarmer.nezhaflasher

import android.Manifest
import android.app.Activity
import android.content.Intent
import android.content.pm.PackageManager
import android.graphics.Color
import android.net.Uri
import android.os.Build
import android.os.Bundle
import android.os.Environment
import android.provider.DocumentsContract
import android.provider.OpenableColumns
import android.provider.Settings
import android.view.WindowManager
import android.view.inputmethod.InputMethodManager
import android.widget.Toast
import androidx.activity.ComponentActivity
import androidx.activity.OnBackPressedCallback
import androidx.activity.SystemBarStyle
import androidx.activity.enableEdgeToEdge
import androidx.activity.result.contract.ActivityResultContracts
import androidx.core.content.ContextCompat
import androidx.core.view.ViewCompat
import androidx.core.view.WindowInsetsCompat
import java.io.File
import kotlin.concurrent.thread

class MainActivity : ComponentActivity() {
    private lateinit var view: FlasherView
    private var pickFolder = false

    var visible = false
        private set

    private val keepScreenOn = object : Runnable {
        override fun run() {
            val running = Native.status()[3] == "1"
            if (running) window.addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON)
            else window.clearFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON)
            view.postDelayed(this, 2000)
        }
    }

    override fun onCreate(savedInstanceState: Bundle?) {
        enableEdgeToEdge(SystemBarStyle.dark(Color.TRANSPARENT), SystemBarStyle.dark(Color.TRANSPARENT))
        super.onCreate(savedInstanceState)
        if (Build.VERSION.SDK_INT >= 29) window.isNavigationBarContrastEnforced = false
        Host.activity = this
        useFastestDisplayMode()
        view = FlasherView(this)
        setContentView(view)
        ViewCompat.setOnApplyWindowInsetsListener(view) { _, all ->
            val bars = all.getInsets(WindowInsetsCompat.Type.systemBars() or WindowInsetsCompat.Type.displayCutout())
            Native.insets(bars.top, bars.bottom, all.getInsets(WindowInsetsCompat.Type.ime()).bottom)
            view.requestRender()
            WindowInsetsCompat.CONSUMED
        }
        onBackPressedDispatcher.addCallback(this, object : OnBackPressedCallback(true) {
            override fun handleOnBackPressed() {
                if (!Native.back()) {
                    warnIfRunning()
                    moveTaskToBack(true)
                }
                view.requestRender()
            }
        })
    }

    /** The home gesture and the app switcher. */
    override fun onUserLeaveHint() {
        super.onUserLeaveHint()
        warnIfRunning()
    }

    private fun warnIfRunning() {
        if (Native.status()[3] == "1") toast(R.string.goes_on)
    }

    /** The highest refresh rate at the current resolution. */
    @Suppress("DEPRECATION")
    private fun useFastestDisplayMode() {
        val display = windowManager.defaultDisplay
        val now = display.mode
        val best = display.supportedModes
            .filter { it.physicalWidth == now.physicalWidth && it.physicalHeight == now.physicalHeight }
            .maxByOrNull { it.refreshRate } ?: return
        window.attributes = window.attributes.apply { preferredDisplayModeId = best.modeId }
    }

    override fun onResume() {
        super.onResume()
        visible = true
        view.onResume()
        view.post(keepScreenOn)
        Native.resumed()
    }

    override fun onPause() {
        visible = false
        view.removeCallbacks(keepScreenOn)
        view.onPause()
        super.onPause()
    }

    override fun onDestroy() {
        if (Host.activity === this) Host.activity = null
        super.onDestroy()
    }

    override fun onWindowFocusChanged(hasFocus: Boolean) {
        super.onWindowFocusChanged(hasFocus)
        (application as FlasherApp).usb.windowFocused = hasFocus
    }

    fun showKeyboard(show: Boolean) {
        val input = getSystemService(InputMethodManager::class.java)
        if (show) {
            view.requestFocus()
            input.restartInput(view)
            input.showSoftInput(view, 0)
        } else {
            input.hideSoftInputFromWindow(view.windowToken, 0)
        }
    }

    // ---------- job ----------

    private val notifications = registerForActivityResult(ActivityResultContracts.RequestPermission()) {}

    fun jobStarted() {
        ContextCompat.startForegroundService(this, Intent(this, JobService::class.java))
        if (Build.VERSION.SDK_INT >= 33 && checkSelfPermission(Manifest.permission.POST_NOTIFICATIONS) != PackageManager.PERMISSION_GRANTED)
            notifications.launch(Manifest.permission.POST_NOTIFICATIONS)
    }

    // ---------- file picker ----------
    //
    // fastboot and adb open files by path, so a picked file is turned into its path. That needs access to all files.

    private val storageSettings = registerForActivityResult(ActivityResultContracts.StartActivityForResult()) {
        if (hasStorageAccess()) showPicker() else refused()
    }

    private val storagePermission = registerForActivityResult(ActivityResultContracts.RequestPermission()) {
        if (it) showPicker() else refused()
    }

    private val picker = registerForActivityResult(ActivityResultContracts.StartActivityForResult()) { result ->
        val uri = result.data?.data
        if (result.resultCode != Activity.RESULT_OK || uri == null) return@registerForActivityResult
        val path = if (pickFolder) folderPath(uri) else filePath(uri)
        when {
            path != null -> Native.picked(path)
            pickFolder -> toast(R.string.folder_not_usable)
            else -> copyIn(uri)
        }
    }

    fun pick(folder: Boolean) {
        pickFolder = folder
        when {
            hasStorageAccess() -> showPicker()
            Build.VERSION.SDK_INT >= 30 -> {
                toast(R.string.allow_files)
                val page = Intent(Settings.ACTION_MANAGE_APP_ALL_FILES_ACCESS_PERMISSION, Uri.parse("package:$packageName"))
                runCatching { storageSettings.launch(page) }
                    .onFailure { storageSettings.launch(Intent(Settings.ACTION_MANAGE_ALL_FILES_ACCESS_PERMISSION)) }
            }
            else -> storagePermission.launch(Manifest.permission.WRITE_EXTERNAL_STORAGE)
        }
    }

    private fun hasStorageAccess() =
        if (Build.VERSION.SDK_INT >= 30) Environment.isExternalStorageManager()
        else checkSelfPermission(Manifest.permission.WRITE_EXTERNAL_STORAGE) == PackageManager.PERMISSION_GRANTED

    private fun showPicker() {
        val intent = if (pickFolder) Intent(Intent.ACTION_OPEN_DOCUMENT_TREE)
        else Intent(Intent.ACTION_OPEN_DOCUMENT).addCategory(Intent.CATEGORY_OPENABLE).setType("*/*")
            .putExtra(Intent.EXTRA_MIME_TYPES, arrayOf("application/zip", "application/x-zip-compressed", "application/octet-stream",
                "application/vnd.android.package-archive"))  // root methods also come as an APK that recovery installs
        runCatching { picker.launch(intent) }.onFailure { toast(R.string.no_picker) }
    }

    private fun refused() = toast(R.string.files_refused)

    private fun toast(text: Int) = Toast.makeText(this, text, Toast.LENGTH_LONG).show()

    /** "primary:Download/rom.zip" is /storage/emulated/0/Download/rom.zip, and "1A2B-3C4D:rom.zip" is on that SD card. */
    private fun documentPath(id: String): String? {
        val volume = id.substringBefore(':')
        val rest = id.substringAfter(':', "")
        val root = when (volume) {
            "raw" -> return rest
            "primary" -> Environment.getExternalStorageDirectory().path
            "home" -> Environment.getExternalStorageDirectory().path + "/Documents"
            else -> "/storage/$volume"
        }
        return if (rest.isEmpty()) root else "$root/$rest"
    }

    private fun folderPath(uri: Uri): String? {
        if (uri.authority != EXTERNAL_STORAGE) return null
        return documentPath(DocumentsContract.getTreeDocumentId(uri))?.takeIf { File(it).canWrite() }
    }

    private fun filePath(uri: Uri): String? {
        val direct = if (uri.authority == EXTERNAL_STORAGE || uri.authority == DOWNLOADS) documentPath(DocumentsContract.getDocumentId(uri)) else null
        if (direct != null && File(direct).canRead()) return direct
        // Other pickers do not give a path, but the opened file still has one.
        return runCatching {
            contentResolver.openFileDescriptor(uri, "r")?.use { android.system.Os.readlink("/proc/self/fd/${it.fd}") }
        }.getOrNull()?.takeIf { it.startsWith("/storage/") && File(it).canRead() }
    }

    /** A file without a path, from a cloud drive for example, is copied into the app. */
    private fun copyIn(uri: Uri) {
        toast(R.string.copying)
        thread {
            val ok = runCatching {
                val name = contentResolver.query(uri, arrayOf(OpenableColumns.DISPLAY_NAME), null, null, null)
                    ?.use { if (it.moveToFirst()) it.getString(0) else null }?.substringAfterLast('/') ?: "picked.zip"
                val dir = File(filesDir, "picked").apply { deleteRecursively(); mkdirs() }
                val file = File(dir, name)
                contentResolver.openInputStream(uri)!!.use { input -> file.outputStream().use { input.copyTo(it, 1 shl 20) } }
                Native.picked(file.path)
            }.isSuccess
            if (!ok) runOnUiThread { toast(R.string.copy_failed) }
        }
    }

    private companion object {
        const val EXTERNAL_STORAGE = "com.android.externalstorage.documents"
        const val DOWNLOADS = "com.android.providers.downloads.documents"
    }
}
