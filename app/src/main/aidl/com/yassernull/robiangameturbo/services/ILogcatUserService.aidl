package com.yassernull.robiangameturbo.services;

/** Reads logcat in Shizuku's shell process, which sees the logs of every process. */
interface ILogcatUserService {
    /** Starts logcat with |args| and returns the read end of its output. */
    ParcelFileDescriptor start(in String[] args) = 1;
    void stop() = 2;
    void destroy() = 16777114;
}
