package com.johnthefarmer.nezhaflasher

import android.app.Application

class FlasherApp : Application() {
    lateinit var usb: UsbPhones
        private set

    override fun onCreate() {
        super.onCreate()
        Host.app = this
        Native.init(filesDir.absolutePath, applicationInfo.nativeLibraryDir, assets, resources.displayMetrics.density)
        usb = UsbPhones(this)
        usb.start()
    }
}
