#pragma once

// Installs diagnostics only in a virtual guest process. The path belongs to
// the host app, so the next host launch can read the record after the guest dies.
void installVirtualCrashCapture(const char* path);
