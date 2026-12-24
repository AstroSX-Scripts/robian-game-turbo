// Included before every file: Termux's EGL headers take windows as X11's unless told that this is plain Android.
#pragma once
#include <sys/cdefs.h>
#undef __TERMUX__
#include <EGL/eglplatform.h>
