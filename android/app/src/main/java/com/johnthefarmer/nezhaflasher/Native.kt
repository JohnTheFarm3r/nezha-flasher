package com.johnthefarmer.nezhaflasher

import android.content.res.AssetManager

object Native {
    init {
        System.loadLibrary("flasher")
    }

    external fun init(files: String, libraries: String, assets: AssetManager, density: Float)

    external fun surfaceCreated()
    external fun surfaceChanged(width: Int, height: Int)
    external fun insets(top: Int, bottom: Int, keyboard: Int)

    /** Draws one frame. Returns when the next one is due, in milliseconds. */
    external fun frame(): Int
    external fun touch(action: Int, x: Float, y: Float, time: Double)
    external fun text(text: String)
    external fun back(): Boolean
    external fun resumed()

    /** Title, step, percent or -1, and "1" while a job runs. */
    external fun status(): Array<String>
    external fun picked(path: String)
    external fun downloadProgress(handle: Long, done: Long, total: Long): Boolean
    external fun log(line: String)

    external fun usbNeedsAccess(needed: Boolean)
    external fun usbAttached(name: String, serial: String, fastboot: Boolean, fd: Int, endpointIn: Int, endpointOut: Int, packetSize: Int)

    /** Returns when the native side no longer uses the device. */
    external fun usbDetached(name: String)
}
