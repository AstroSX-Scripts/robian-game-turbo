#pragma once
#include "api.h"
namespace rtx::lsfg::gles {
void registerErrorHooks();
void finishErrorHooks();
bool errorHooksReady();
bool glOkay(const char *stage);
void applicationEglError(EGLint error);
struct ErrorScope {
    EGLContext context;
    ErrorScope();
    ~ErrorScope();
};
}
