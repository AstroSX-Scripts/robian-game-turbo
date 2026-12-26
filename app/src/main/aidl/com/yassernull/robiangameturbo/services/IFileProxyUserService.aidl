package com.yassernull.robiangameturbo.services;

interface IFileProxyUserService {
    int startServer(String socketName, in String[] roots, int hostPid) = 1;
    int updateRoots(in String[] roots) = 2;
    void stopServer() = 3;
    String describe() = 4;
    void destroy() = 16777114;
}
