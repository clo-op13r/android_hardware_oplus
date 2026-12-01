/*
 * SPDX-FileCopyrightText: 2026 The LineageOS Project
 * SPDX-License-Identifier: Apache-2.0
 */

#include <android-base/logging.h>
#include <android/binder_manager.h>
#include <android/binder_process.h>

#include <thread>

#include <aidl/vendor/oplus/hardware/esim/IOplusEsim.h>
#include <aidl/vendor/oplus/hardware/radio/IOplusRadio.h>

#include "OplusRadioResponse.h"

using aidl::vendor::oplus::hardware::esim::IOplusEsim;
using aidl::vendor::oplus::hardware::radio::IOplusRadio;
using aidl::vendor::oplus::hardware::radio::OplusRadioResponse;
using std::chrono_literals::operator""s;
using std::chrono_literals::operator""ms;

namespace {

constexpr auto kEsimServiceName = "vendor.oplus.hardware.esim.IOplusEsim/default";
constexpr auto kIRadioAidlServiceName = "vendor.oplus.hardware.radio.IRadioStable/OplusRadio";
constexpr auto kMaxSimSlot = 2;
constexpr auto kOplusRilSerial = 1002;

}  // namespace

int main() {
    ABinderProcess_setThreadPoolMaxThreadCount(1);
    ABinderProcess_startThreadPool();

    if (!AServiceManager_isDeclared(kEsimServiceName)) {
        return EXIT_SUCCESS;
    }
    {
        auto esim = IOplusEsim::fromBinder(
                ndk::SpAIBinder(AServiceManager_waitForService(kEsimServiceName)));
        if (!esim) {
            LOG(ERROR) << "Failed to get service " << kEsimServiceName;
            return EXIT_FAILURE;
        }
        auto status = esim->initEsimGpio();
        if (!status.isOk()) {
            LOG(WARNING) << "initEsimGpio failed: " << status.getDescription();
        }
        int32_t gpioRes = -1;
        status = esim->setEsimGpio(1, &gpioRes);
        if (!status.isOk()) {
            LOG(ERROR) << "setEsimGpio(1) failed: " << status.getDescription();
            return EXIT_FAILURE;
        }
        LOG(INFO) << "setEsimGpio(1) returned " << gpioRes;
    }

    int rc = EXIT_SUCCESS;
    for (auto i = 0; i < kMaxSimSlot; ++i) {
        auto instance = kIRadioAidlServiceName + std::to_string(i);
        if (!AServiceManager_isDeclared(instance.c_str())) {
            continue;
        }
        auto radio = IOplusRadio::fromBinder(
                ndk::SpAIBinder(AServiceManager_waitForService(instance.c_str())));
        if (!radio) {
            LOG(ERROR) << "Failed to get service " << instance;
            rc = EXIT_FAILURE;
            continue;
        }

        int32_t result = -1;
        auto resp_cb = ndk::SharedRefBase::make<OplusRadioResponse>(result);
        radio->setCallback(resp_cb, nullptr);

        bool succeed = false;
        for (auto retry = 30; retry > 0; --retry) {
            result = -1;
            auto status = radio->setModemEsimStatus(kOplusRilSerial, true);
            if (!status.isOk()) {
                LOG(ERROR) << "setModemEsimStatus failed for SIM" << i << ": "
                           << status.getDescription();
                std::this_thread::sleep_for(1s);
                continue;
            }
            for (int w = 0; w < 20 && result == -1; ++w) {
                std::this_thread::sleep_for(50ms);
            }
            LOG(INFO) << "setModemEsimStatus(true) SIM" << i << " result=" << result;
            if (result != 0) {
                std::this_thread::sleep_for(1s);
                continue;
            }
            succeed = true;
            break;
        }
        if (!succeed) rc = EXIT_FAILURE;
    }

    return rc;
}
