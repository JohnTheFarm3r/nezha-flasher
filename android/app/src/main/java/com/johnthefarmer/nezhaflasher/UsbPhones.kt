package com.johnthefarmer.nezhaflasher

import android.app.PendingIntent
import android.content.BroadcastReceiver
import android.content.Context
import android.content.Intent
import android.content.IntentFilter
import android.hardware.usb.UsbConstants
import android.hardware.usb.UsbDevice
import android.hardware.usb.UsbDeviceConnection
import android.hardware.usb.UsbEndpoint
import android.hardware.usb.UsbInterface
import android.hardware.usb.UsbManager
import android.os.Handler
import android.os.HandlerThread
import androidx.core.content.ContextCompat

/**
 * Finds phones with an ADB or fastboot interface on the USB port and opens them for the native side.
 * A phone is a new USB device each time it restarts into another mode.
 */
class UsbPhones(private val context: Context) {
    private class Open(val connection: UsbDeviceConnection, val usbInterface: UsbInterface)

    private class Link(val usbInterface: UsbInterface, val input: UsbEndpoint, val output: UsbEndpoint, val fastboot: Boolean)

    private val manager = context.getSystemService(Context.USB_SERVICE) as UsbManager
    private val thread = HandlerThread("usb").apply { start() }
    private val handler = Handler(thread.looper)
    private val open = HashMap<String, Open>()
    private val asked = HashSet<String>()
    private val seenAt = HashMap<String, Long>()

    /** True while the app's window is in front with no system dialog over it. */
    @Volatile
    var windowFocused = false

    private val receiver = object : BroadcastReceiver() {
        override fun onReceive(c: Context, intent: Intent) = scan()
    }

    fun start() {
        val filter = IntentFilter().apply {
            addAction(UsbManager.ACTION_USB_DEVICE_ATTACHED)
            addAction(UsbManager.ACTION_USB_DEVICE_DETACHED)
        }
        ContextCompat.registerReceiver(context, receiver, filter, null, handler, ContextCompat.RECEIVER_EXPORTED)
        ContextCompat.registerReceiver(context, receiver, IntentFilter(ACTION_PERMISSION), null, handler, ContextCompat.RECEIVER_NOT_EXPORTED)
        handler.post(poll)
    }

    // Android's own access dialog and the attach intent do not always reach the receiver, so the list is also polled.
    private val poll = object : Runnable {
        override fun run() {
            scan()
            handler.postDelayed(this, 1000)
        }
    }

    /** Shows Android's access dialog again, also for a phone whose dialog was dismissed. */
    fun askAgain() {
        handler.post {
            asked.clear()
            manager.deviceList.values.firstOrNull { link(it) != null && !manager.hasPermission(it) }?.let(::ask)
        }
    }

    private fun scan() {
        val devices = manager.deviceList
        for (name in open.keys - devices.keys) close(name)
        seenAt.keys.retainAll(devices.keys)
        asked.retainAll(devices.keys)
        var waiting = false
        for ((name, device) in devices) {
            if (name in open) continue
            val link = link(device) ?: continue
            if (manager.hasPermission(device)) {
                open(device, link)
                continue
            }
            waiting = true
            // Android offers to open the app for a new phone, which also grants access. Ask only if it did not.
            val now = System.currentTimeMillis()
            val since = now - seenAt.getOrPut(name) { now }
            if (since > 1500 && windowFocused && name !in asked) ask(device)
        }
        Native.usbNeedsAccess(waiting)
    }

    private fun ask(device: UsbDevice) {
        asked += device.deviceName
        val intent = Intent(ACTION_PERMISSION).setPackage(context.packageName)
        // Mutable: Android adds the device and the answer to it.
        val pending = PendingIntent.getBroadcast(context, 0, intent, if (android.os.Build.VERSION.SDK_INT >= 31) PendingIntent.FLAG_MUTABLE else 0)
        manager.requestPermission(device, pending)
    }

    private fun link(device: UsbDevice): Link? {
        for (i in 0 until device.interfaceCount) {
            val face = device.getInterface(i)
            if (face.interfaceClass != UsbConstants.USB_CLASS_VENDOR_SPEC || face.interfaceSubclass != 0x42) continue
            if (face.interfaceProtocol != PROTOCOL_ADB && face.interfaceProtocol != PROTOCOL_FASTBOOT) continue
            var input: UsbEndpoint? = null
            var output: UsbEndpoint? = null
            for (e in 0 until face.endpointCount) {
                val end = face.getEndpoint(e)
                if (end.type != UsbConstants.USB_ENDPOINT_XFER_BULK) continue
                if (end.direction == UsbConstants.USB_DIR_IN) input = end else output = end
            }
            if (input != null && output != null) return Link(face, input, output, face.interfaceProtocol == PROTOCOL_FASTBOOT)
        }
        return null
    }

    private fun open(device: UsbDevice, link: Link) {
        val connection = manager.openDevice(device) ?: return
        if (!connection.claimInterface(link.usbInterface, true)) {
            Native.log("USB: another app is using the phone")
            connection.close()
            return
        }
        open[device.deviceName] = Open(connection, link.usbInterface)
        val serial = readSerial(connection)
        Native.usbAttached(
            device.deviceName, serial, link.fastboot, connection.fileDescriptor,
            link.input.address, link.output.address, link.input.maxPacketSize,
        )
    }

    /** A phone that just restarted can need a moment before it answers. Empty when it does not. */
    private fun readSerial(connection: UsbDeviceConnection): String {
        repeat(6) { attempt ->
            if (attempt > 0) Thread.sleep(250)
            val serial = connection.serial?.filter { it.isLetterOrDigit() || it in "-_." }.orEmpty()
            if (serial.isNotEmpty()) return serial
        }
        return ""
    }

    private fun close(name: String) {
        val o = open.remove(name) ?: return
        Native.usbDetached(name)
        o.connection.releaseInterface(o.usbInterface)
        o.connection.close()
    }

    private companion object {
        const val ACTION_PERMISSION = "com.johnthefarmer.nezhaflasher.USB_PERMISSION"
        const val PROTOCOL_ADB = 1
        const val PROTOCOL_FASTBOOT = 3
    }
}
