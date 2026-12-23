package com.johnthefarmer.nezhaflasher

import android.app.Notification
import android.app.NotificationChannel
import android.app.NotificationManager
import android.app.PendingIntent
import android.app.Service
import android.content.Intent
import android.content.pm.ServiceInfo
import android.os.Build
import android.os.Handler
import android.os.IBinder
import android.os.Looper
import android.os.PowerManager

/** Keeps the app and the processor running while a phone is flashed, also with the screen off. */
class JobService : Service() {
    private val handler = Handler(Looper.getMainLooper())
    private var wakeLock: PowerManager.WakeLock? = null

    private val update = object : Runnable {
        override fun run() {
            val (title, step, percent, running) = Native.status()
            if (running != "1") {
                stopForeground(STOP_FOREGROUND_REMOVE)
                // Only when nobody is looking: the page shows the same.
                if (Host.activity?.visible != true && title.isNotEmpty()) manager.notify(RESULT, notification(title, step, -1, false))
                stopSelf()
                return
            }
            manager.notify(PROGRESS, notification(title, step, percent.toInt(), true))
            handler.postDelayed(this, 1000)
        }
    }

    private val manager by lazy { getSystemService(NotificationManager::class.java) }

    override fun onBind(intent: Intent?): IBinder? = null

    override fun onStartCommand(intent: Intent?, flags: Int, startId: Int): Int {
        manager.createNotificationChannel(NotificationChannel(CHANNEL, getString(R.string.channel), NotificationManager.IMPORTANCE_LOW))
        manager.cancel(RESULT)
        val (title, step) = Native.status()
        startForeground(PROGRESS, notification(title, step, -1, true), ServiceInfo.FOREGROUND_SERVICE_TYPE_CONNECTED_DEVICE)
        if (wakeLock == null)
            wakeLock = getSystemService(PowerManager::class.java).newWakeLock(PowerManager.PARTIAL_WAKE_LOCK, "flasher:job").apply { acquire(6 * 60 * 60 * 1000L) }
        handler.removeCallbacks(update)
        handler.postDelayed(update, 1000)
        return START_NOT_STICKY
    }

    override fun onDestroy() {
        handler.removeCallbacks(update)
        wakeLock?.let { if (it.isHeld) it.release() }
        super.onDestroy()
    }

    private fun notification(title: String, text: String, percent: Int, running: Boolean): Notification {
        val open = PendingIntent.getActivity(this, 0, Intent(this, MainActivity::class.java), PendingIntent.FLAG_IMMUTABLE)
        val b = Notification.Builder(this, CHANNEL).setSmallIcon(R.drawable.ic_notification).setContentTitle(title).setContentText(text)
            .setContentIntent(open).setOngoing(running).setOnlyAlertOnce(true).setAutoCancel(!running)
        if (running) {
            b.setProgress(100, percent.coerceAtLeast(0), percent < 0).setSubText(getString(R.string.keep_open))
            if (Build.VERSION.SDK_INT >= 31) b.setForegroundServiceBehavior(Notification.FOREGROUND_SERVICE_IMMEDIATE)
        }
        return b.build()
    }

    private companion object {
        const val CHANNEL = "job"
        const val PROGRESS = 1
        const val RESULT = 2
    }
}
