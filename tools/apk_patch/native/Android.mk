# The engine as one library for a patched APK; patch_apk.py runs this.
LOCAL_PATH := $(call my-dir)
REPO_ROOT := $(LOCAL_PATH)/../../..
BCORE_CPP := $(REPO_ROOT)/blackbox/Bcore/src/main/cpp

include $(CLEAR_VARS)
LOCAL_MODULE := dobby
LOCAL_SRC_FILES := $(BCORE_CPP)/Dobby/$(TARGET_ARCH_ABI)/libdobby.a
include $(PREBUILT_STATIC_LIBRARY)

include $(CLEAR_VARS)
LOCAL_MODULE := robian_embed
LOCAL_SRC_FILES := embed_jni.cpp $(BCORE_CPP)/Utils/HookGate.cpp \
    $(addprefix $(REPO_ROOT)/engine/,$(shell cat $(REPO_ROOT)/engine/SOURCES.txt))
LOCAL_C_INCLUDES := $(REPO_ROOT) $(BCORE_CPP) $(BCORE_CPP)/Dobby
LOCAL_CPPFLAGS := -std=c++17 -DENGINE_TARGET_VIRTUAL=1 -fvisibility=hidden -ffunction-sections -fdata-sections -Wno-format-security
LOCAL_ARM_MODE := arm
LOCAL_STATIC_LIBRARIES := dobby
LOCAL_LDLIBS := -llog -landroid -lz -ldl -lEGL -lGLESv3
LOCAL_LDFLAGS := -Wl,--gc-sections,--exclude-libs,ALL,-z,max-page-size=16384
include $(BUILD_SHARED_LIBRARY)
