/*
 * SPDX-FileCopyrightText: 2021-2024 The LineageOS Project
 * SPDX-License-Identifier: Apache-2.0
 */

#include "AreaCapture.h"

#include <android-base/properties.h>
#include <android/gui/SecureLayerMode.h>
#include <gui/AidlUtil.h>
#include <gui/SurfaceComposerClient.h>
#include <gui/SyncScreenCaptureListener.h>
#include <ui/DisplayState.h>
#include <ui/PixelFormat.h>

#include <cerrno>

using android::DisplayCaptureArgs;
using android::GraphicBuffer;
using android::IBinder;
using android::Rect;
using android::ScreenshotClient;
using android::sp;
using android::SurfaceComposerClient;
using android::SyncScreenCaptureListener;
using android::base::GetProperty;
using android::gui::ScreenCaptureResults;
using android::gui::aidl_utils::toARect;
using android::ui::PixelFormat;

namespace aidl {
namespace vendor {
namespace lineage {
namespace oplus_als {

AreaCapture::AreaCapture() {
    int left = 0, top = 0, right = 0, bottom = 0;
    std::istringstream is(GetProperty("vendor.sensors.als_correction.grabrect", ""));

    is >> left >> top >> right >> bottom;
    if (right <= left || bottom <= top) {
        ALOGW("No valid screenshot grab area config, falling back to 755 50 795 120");
        left = 755;
        top = 50;
        right = 795;
        bottom = 120;
    }

    ALOGI("Screenshot grab area: %d %d %d %d", left, top, right, bottom);
    m_screenshot_rect = Rect(left, top, right, bottom);
}

// See frameworks/base/services/core/jni/com_android_server_display_DisplayControl.cpp and
// frameworks/base/core/java/android/view/SurfaceControl.java
sp<IBinder> AreaCapture::getInternalDisplayToken() {
    const auto displayIds = SurfaceComposerClient::getPhysicalDisplayIds();
    if (displayIds.empty()) {
        ALOGW("No physical display IDs found");
        return nullptr;
    }
    return SurfaceComposerClient::getPhysicalDisplayToken(displayIds[0]);
}

ndk::ScopedAStatus AreaCapture::getAreaBrightness(AreaRgbCaptureResult* _aidl_return) {
    std::unique_lock<std::mutex> lock(m_capture_mutex, std::try_to_lock);
    if (!lock.owns_lock()) {
        return ndk::ScopedAStatus::fromServiceSpecificError(EBUSY);
    }

    DisplayCaptureArgs displayCaptureArgs;
    displayCaptureArgs.displayToken = getInternalDisplayToken();
    if (displayCaptureArgs.displayToken == nullptr) {
        ALOGE("Capture failed: no display token");
        return ndk::ScopedAStatus::fromServiceSpecificError(-1);
    }
    displayCaptureArgs.captureArgs.pixelFormat = ::android::PIXEL_FORMAT_RGBA_8888;
    displayCaptureArgs.captureArgs.sourceCrop = toARect(m_screenshot_rect);
    displayCaptureArgs.width = m_screenshot_rect.getWidth();
    displayCaptureArgs.height = m_screenshot_rect.getHeight();
    displayCaptureArgs.captureArgs.secureLayerMode = ::android::gui::SecureLayerMode::Capture;

    sp<SyncScreenCaptureListener> captureListener = new SyncScreenCaptureListener();
    if (ScreenshotClient::captureDisplay(displayCaptureArgs, captureListener) !=
        ::android::NO_ERROR) {
        ALOGE("Capture failed");
        return ndk::ScopedAStatus::fromServiceSpecificError(-1);
    }

    auto captureResults = captureListener->waitForResults();
    if (!captureResults.fenceResult.ok() || captureResults.buffer == nullptr) {
        ALOGE("Capture result error");
        return ndk::ScopedAStatus::fromServiceSpecificError(-1);
    }

    uint8_t* out = nullptr;
    if (captureResults.buffer->lock(GraphicBuffer::USAGE_SW_READ_OFTEN,
                                    reinterpret_cast<void**>(&out)) != ::android::OK ||
        out == nullptr) {
        ALOGE("Failed to lock capture buffer");
        return ndk::ScopedAStatus::fromServiceSpecificError(-1);
    }

    auto resultWidth = captureResults.buffer->getWidth();
    auto resultHeight = captureResults.buffer->getHeight();
    auto stride = captureResults.buffer->getStride();
    if (resultWidth <= 0 || resultHeight <= 0) {
        captureResults.buffer->unlock();
        ALOGE("Invalid captured buffer dimensions: %ux%u", resultWidth, resultHeight);
        return ndk::ScopedAStatus::fromServiceSpecificError(-1);
    }

    // we can sum this directly on linear light
    uint32_t rsum = 0, gsum = 0, bsum = 0;
    for (int y = 0; y < resultHeight; y++) {
        for (int x = 0; x < resultWidth; x++) {
            rsum += out[y * (stride * 4) + x * 4];
            gsum += out[y * (stride * 4) + x * 4 + 1];
            bsum += out[y * (stride * 4) + x * 4 + 2];
        }
    }

    float max = resultWidth * resultHeight;
    _aidl_return->r = rsum / max;
    _aidl_return->g = gsum / max;
    _aidl_return->b = bsum / max;

    captureResults.buffer->unlock();

    return ndk::ScopedAStatus::ok();
}

}  // namespace oplus_als
}  // namespace lineage
}  // namespace vendor
}  // namespace aidl
