# The engine as one library for a patched APK; patch_apk.py runs this.
LOCAL_PATH := $(call my-dir)
RGT_ROOT := $(LOCAL_PATH)/../../..
RGT_HOST := $(RGT_ROOT)/third_party/blackbox/Bcore/src/main/cpp
RGT_SHARED := $(RGT_ROOT)/shared/native

include $(CLEAR_VARS)
LOCAL_MODULE := dobby
LOCAL_SRC_FILES := $(RGT_HOST)/Dobby/$(TARGET_ARCH_ABI)/libdobby.a
include $(PREBUILT_STATIC_LIBRARY)

include $(CLEAR_VARS)
LOCAL_MODULE := rgt_embed
LOCAL_SRC_FILES := embed_jni.cpp $(RGT_HOST)/Utils/HookGate.cpp \
    $(addprefix $(RGT_SHARED)/engine/,$(shell cat $(RGT_SHARED)/engine/SOURCES.txt))
LOCAL_C_INCLUDES := $(RGT_SHARED) $(RGT_HOST) $(RGT_HOST)/Dobby
LOCAL_CPPFLAGS := -std=c++17 -DRGT_TARGET_VIRTUAL=1 -fvisibility=hidden -ffunction-sections -fdata-sections -Wno-format-security
LOCAL_ARM_MODE := arm
LOCAL_STATIC_LIBRARIES := dobby
LOCAL_LDLIBS := -llog -landroid -lz -ldl -lEGL -lGLESv3
LOCAL_LDFLAGS := -Wl,--gc-sections,--exclude-libs,ALL,-z,max-page-size=16384
include $(BUILD_SHARED_LIBRARY)
