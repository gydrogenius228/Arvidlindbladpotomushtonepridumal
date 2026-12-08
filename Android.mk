LOCAL_PATH := $(call my-dir)

include $(CLEAR_VARS)
LOCAL_MODULE := MapTeleport
LOCAL_SRC_FILES := main.cpp aml/mod/logger.cpp aml/mod/logger.cpp
LOCAL_C_INCLUDES := $(LOCAL_PATH) $(LOCAL_PATH)/aml
LOCAL_CFLAGS := -O2 -std=c++17 -fvisibility=hidden

ifeq ($(TARGET_ARCH_ABI),armeabi-v7a)
    LOCAL_CFLAGS += -DAML32
else
    LOCAL_CFLAGS += -DAML64
endif

LOCAL_LDLIBS := -llog -ldl
include $(BUILD_SHARED_LIBRARY)
