package dev.miltkozi.madodra

import android.app.Application
import android.app.Service
import android.content.ComponentName
import android.content.Context
import android.content.Intent
import android.content.ServiceConnection
import android.os.Bundle
import android.os.IBinder
import android.os.Process
import android.os.RemoteException
import java.util.concurrent.CountDownLatch
import java.util.concurrent.TimeUnit

// Runs in :plamo only. The overlay process owns the projection and never calls llama JNI.
class PlamoInferenceService : Service() {
    private val model by lazy { OnDeviceModelManager(filesDir).modelFile() }
    private val htpReady by lazy { runCatching { HtpAssets.prepare(this) }.isSuccess }
    // The native cancellation flag outlives a Service instance in a cached process.
    private companion object {
        // A native DSP wait can ignore cancellation and thread interrupts. Never
        // terminate the projection process, even if the manifest is misconfigured.
        val nativeCalls = PlamoCalls {
            if (Application.getProcessName() == BuildConfig.APPLICATION_ID + ":plamo")
                Process.killProcess(Process.myPid())
        }
        @Volatile private var current = 0L

        @Synchronized fun begin(): Long {
            OnDevicePlamoNative.resetCancellation()
            return ++current
        }

        // Oneway, on a separate Binder thread. Never hold this monitor during inference.
        @Synchronized fun interrupt(requestId: Long) {
            if (requestId == current) OnDevicePlamoNative.cancel()
        }
    }

    private val cleanup = PlamoCleanup(nativeCalls,
        cancel = { if (current != 0L) OnDevicePlamoNative.cancel() },
        unload = { if (current != 0L) OnDevicePlamoNative.unload() })
    // Successive Binder transactions can run on different pool threads.
    @Volatile private var cold = true
    private val binder = object : IPlamoInference.Stub() {
        override fun beginRequest() = nativeCalls.call(PLAMO_UNLOAD_MS) {
            cleanup.checkBound()
            begin()
        }
        override fun cancel(requestId: Long) = interrupt(requestId)

        override fun infer(requestId: Long, automatic: Boolean, prompt: ByteArray): Bundle {
            val r = nativeCalls.call(if (cold) PLAMO_LOAD_MS else PLAMO_INFER_MS) {
                cleanup.checkBound()
                check(requestId == current)
                OnDevicePlamoNative.run(applicationInfo.nativeLibraryDir.utf8(),
                    model.absolutePath.utf8(), automatic && htpReady, prompt)
            }
            cold = false
            return Bundle().apply {
                putByteArray("text", r.bytes)
                putString("backend", r.backendLabel)
                putLong("load", r.loadMs)
                putLong("prefill", r.prefillMs)
                putLong("decode", r.decodeMs)
                putInt("input", r.promptTokens)
                putInt("output", r.generatedTokens)
                putBoolean("cancelled", r.cancelled)
                putString("error", r.error)
            }
        }

        override fun unload() {
            nativeCalls.call(PLAMO_UNLOAD_MS) {
                cleanup.checkBound()
                OnDevicePlamoNative.unload()
            }
            cold = true
        }
    }

    override fun onBind(intent: Intent): IBinder = binder

    override fun onUnbind(intent: Intent): Boolean {
        cleanup.finish()
        return false
    }

    override fun onDestroy() {
        try { cleanup.finish() } finally { super.onDestroy() }
    }
}

// Each binding represents one service lifetime. A disconnected connection is
// never reused, even if Android has already started reconnecting it.
internal class PlamoConnection(private val context: Context) : ServiceConnection {
    private val ready = CountDownLatch(1)
    private val calls = PlamoCalls()
    private var cold = true
    @Volatile private var disconnected = false
    @Volatile private var remote: IPlamoInference? = null

    init {
        if (!context.bindService(Intent(context, PlamoInferenceService::class.java), this, Context.BIND_AUTO_CREATE)) {
            runCatching { context.unbindService(this) }
            throw InferenceLost()
        }
    }

    override fun onServiceConnected(name: ComponentName, service: IBinder) {
        if (!disconnected) remote = IPlamoInference.Stub.asInterface(service)
        ready.countDown()
    }

    override fun onServiceDisconnected(name: ComponentName) {
        disconnected = true
        ready.countDown()
    }
    override fun onBindingDied(name: ComponentName) = onServiceDisconnected(name)
    override fun onNullBinding(name: ComponentName) = onServiceDisconnected(name)

    fun infer(automatic: Boolean, prompt: ByteArray, request: InferenceRequest): PlamoResult {
        val deadline = System.nanoTime() + TimeUnit.SECONDS.toNanos(10)
        while (!ready.await(50, TimeUnit.MILLISECONDS)) {
            request.checkActive()
            if (System.nanoTime() >= deadline) throw InferenceLost()
        }
        val service = remote ?: throw InferenceLost()
        if (disconnected) throw InferenceLost()
        try {
            val id = calls.call(PLAMO_UNLOAD_MS + IPC_GRACE_MS) { service.beginRequest() }
            request.onCancel { runCatching { service.cancel(id) } }
            // Let the service watchdog fire first. Independently bound Binder
            // transport waits so the client session lock is always released.
            val limit = if (cold) PLAMO_LOAD_MS else PLAMO_INFER_MS
            val b = calls.call(limit + IPC_GRACE_MS) { service.infer(id, automatic, prompt) }
            cold = false
            return PlamoResult(requireNotNull(b.getByteArray("text")), b.getString("backend", ""),
                b.getLong("load"), b.getLong("prefill"), b.getLong("decode"), b.getInt("input"),
                b.getInt("output"), b.getBoolean("cancelled"), b.getString("error", "native"))
        } catch (_: RemoteException) {
            throw InferenceLost()
        }
    }

    fun release(unload: Boolean): Boolean {
        disconnected = true
        val service = remote
        return try {
            !unload || service == null || runCatching {
                calls.call(PLAMO_UNLOAD_MS + IPC_GRACE_MS) { service.unload() }
            }.isSuccess
        } finally {
            calls.close()
            context.unbindService(this)
        }
    }
}
