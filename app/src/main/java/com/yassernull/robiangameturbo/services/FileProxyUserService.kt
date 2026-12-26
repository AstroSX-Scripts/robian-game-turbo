package com.yassernull.robiangameturbo.services

import android.content.Context
import android.util.Log

class FileProxyUserService : IFileProxyUserService.Stub {
    private val loaded: Boolean

    constructor() {
        loaded = loadLibrary()
    }

    constructor(context: Context) {
        loaded = loadLibrary()
    }

    private fun loadLibrary(): Boolean = try {
        System.loadLibrary("fsproxy")
        true
    } catch (error: Throwable) {
        Log.e(TAG, "Unable to load fsproxy", error)
        false
    }

    override fun startServer(socketName: String?, roots: Array<out String>?, hostPid: Int): Int {
        if (!loaded || socketName.isNullOrEmpty() || roots == null) return -1
        return nativeStartServer(socketName, roots, hostPid)
    }

    override fun updateRoots(roots: Array<out String>?): Int {
        if (!loaded || roots == null) return -1
        return nativeUpdateRoots(roots)
    }

    override fun stopServer() {
        if (loaded) nativeStopServer()
    }

    override fun describe(): String = if (loaded) nativeDescribe() else "fsproxy unavailable"

    override fun destroy() {
        stopServer()
    }

    private external fun nativeStartServer(socketName: String, roots: Array<out String>, hostPid: Int): Int
    private external fun nativeUpdateRoots(roots: Array<out String>): Int
    private external fun nativeStopServer()
    private external fun nativeDescribe(): String

    companion object {
        private const val TAG = "FileProxyUserService"
    }
}
