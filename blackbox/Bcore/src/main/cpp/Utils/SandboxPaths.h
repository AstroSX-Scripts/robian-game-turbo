#pragma once

// Maps guest filesystem paths into their virtual destinations before libc accesses storage.
void installSandboxPaths(const char* destination);
void installNativePathRedirect(const char* source, const char* destination);
