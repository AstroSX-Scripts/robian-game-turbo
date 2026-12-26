# The engine as one library for a patched APK; patch_apk.py runs this.
LOCAL_PATH := $(call my-dir)
REPO_ROOT := $(LOCAL_PATH)/../../..
BCORE_CPP := $(REPO_ROOT)/blackbox/Bcore/src/main/cpp

include $(CLEAR_VARS)
LOCAL_MODULE := dobby
LOCAL_SRC_FILES := $(BCORE_CPP)/Dobby/$(TARGET_ARCH_ABI)/libdobby.a
include $(PREBUILT_STATIC_LIBRARY)

# LSPlant hooks the game's Java (engine/art), as in the Magisk module.
LSPLANT := $(REPO_ROOT)/lsplant/lsplant/src/main/jni
DEX_BUILDER := $(LSPLANT)/external/dex_builder

include $(CLEAR_VARS)
LOCAL_MODULE := dex_builder
LOCAL_SRC_FILES := $(addprefix $(DEX_BUILDER)/,dex_builder.cc dex_helper.cc slicer/reader.cc slicer/writer.cc \
    slicer/dex_ir.cc slicer/common.cc slicer/dex_format.cc slicer/dex_utf8.cc slicer/dex_bytecode.cc slicer/sha1.cpp)
LOCAL_C_INCLUDES := $(DEX_BUILDER)/include $(DEX_BUILDER)/external/parallel_hashmap
LOCAL_EXPORT_C_INCLUDES := $(DEX_BUILDER)/include
LOCAL_CPPFLAGS := -std=c++20 -fvisibility=hidden -ffunction-sections -fdata-sections
LOCAL_EXPORT_LDLIBS := -lz
include $(BUILD_STATIC_LIBRARY)

include $(CLEAR_VARS)
LOCAL_MODULE := lsplant
LOCAL_SRC_FILES := $(LSPLANT)/lsplant.cc
LOCAL_C_INCLUDES := $(LSPLANT) $(LSPLANT)/include $(DEX_BUILDER)/external/parallel_hashmap
LOCAL_EXPORT_C_INCLUDES := $(LSPLANT)/include
LOCAL_CPPFLAGS := -std=c++20 -fvisibility=hidden -ffunction-sections -fdata-sections
LOCAL_STATIC_LIBRARIES := dex_builder
include $(BUILD_STATIC_LIBRARY)

include $(CLEAR_VARS)
LOCAL_MODULE := robian_embed
LOCAL_SRC_FILES := embed_jni.cpp $(BCORE_CPP)/Utils/HookGate.cpp $(REPO_ROOT)/engine/art/art_hooks.cpp \
    $(addprefix $(REPO_ROOT)/engine/,$(shell cat $(REPO_ROOT)/engine/SOURCES.txt))
LOCAL_C_INCLUDES := $(REPO_ROOT) $(BCORE_CPP) $(BCORE_CPP)/Dobby
LOCAL_CPPFLAGS := -std=c++17 -DENGINE_TARGET_VIRTUAL=1 -fvisibility=hidden -ffunction-sections -fdata-sections -Wno-format-security
LOCAL_ARM_MODE := arm
LOCAL_STATIC_LIBRARIES := dobby lsplant
LOCAL_LDLIBS := -llog -landroid -lz -ldl -lEGL -lGLESv3
LOCAL_LDFLAGS := -Wl,--gc-sections,--exclude-libs,ALL,-z,max-page-size=16384
include $(BUILD_SHARED_LIBRARY)
