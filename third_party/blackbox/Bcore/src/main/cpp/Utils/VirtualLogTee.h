#pragma once

// Copies the guest process's log lines into a file of the host's session, so
// lines a system log quota drops still reach the exported session.
void installVirtualLogTee(const char* path);
