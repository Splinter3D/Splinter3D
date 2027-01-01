#pragma once

#include "geometry/section/direction_scan.hpp"
#include "platform/gpu/device.hpp"

#include <atomic>
#include <cstddef>
#include <memory>
#include <mutex>
#include <span>
#include <string>
#include <vector>

namespace platform::settings
{
    class SettingsRegistry;
} // namespace platform::settings

namespace application::service
{
    /**
     * @brief Hands the arithmetic of sectioning (geometry::section::scan()) to
     * the graphics processors, discrete or integrated.
     *
     * The result is the same as the processor's, to the last bit: a device is
     * only used if it was so on a trial (prepare()). Whether it takes a part is
     * then a matter of time: it does when it is expected to be done well before
     * the processor. What is expected comes from the trial, then from what it
     * does. One that fails is not used again.
     *
     * Integrated ones are for machines without a discrete one: next to it, they
     * bring little and take the processor's memory from it.
     */
    class SectionAccelerator final : public geometry::section::Accelerator
    {
      public:
        /** @brief The setting that turns it off. */
        static constexpr const char* kSetting = "section.gpu";

        /**
         * @brief Overrides the setting and the choice of devices, for
         * comparisons: "off", or part of a device's name (its case ignored),
         * which then takes everything it can.
         */
        static constexpr const char* kVariable = "SPLINTER3D_GPU";

        /** @brief With the devices of this machine, shared by the whole application. */
        [[nodiscard]] static SectionAccelerator& getInstance();

        /** @brief With no device until prepare(). `only`: as kVariable. */
        explicit SectionAccelerator(std::string only = {});
        ~SectionAccelerator() override;

        SectionAccelerator(const SectionAccelerator&)            = delete;
        SectionAccelerator& operator=(const SectionAccelerator&) = delete;
        SectionAccelerator(SectionAccelerator&&)                 = delete;
        SectionAccelerator& operator=(SectionAccelerator&&)      = delete;

        /** @brief Declares kSetting. */
        static void useSettings(platform::settings::SettingsRegistry& settings);

        /** @brief Whether kSetting allows it (it does when not declared, as in batch mode). UI thread only. */
        [[nodiscard]] static bool isWanted();

        /**
         * @brief Finds the devices, compiles their program, checks and times them,
         * the first time. Takes up to a second or so: call it off the UI thread.
         * Until it is done, scan() declines.
         */
        void prepare();

        /** @brief The devices in use, once prepared. */
        [[nodiscard]] std::vector<platform::gpu::DeviceInfo> devices() const;

        [[nodiscard]] bool scan(const geometry::section::ScanSurface& surface, std::span<const geometry::section::ScanDirection> directions,
                                const geometry::section::ScanLimits& limits, std::span<geometry::section::ScanResult> results) override;

      private:
        class Worker;

        void findWorkers();

        std::string                          only_;
        std::once_flag                       prepared_;
        std::atomic<bool>                    ready_{false}; // workers_ and processor_ don't change any more
        std::vector<std::unique_ptr<Worker>> workers_;
        double                               processor_ = 0.0; // seconds a fair share of the threads takes per triangle and direction
    };
} // namespace application::service
