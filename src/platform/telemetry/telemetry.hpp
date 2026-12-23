#pragma once

#include "machine_profile.hpp"
#include "platform/benchmark/benchmark.hpp"
#include "platform/settings/settings_registry.hpp"
#include "sample.hpp"

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <stop_token>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace platform::telemetry
{
    /** @brief The opt-in toggle (Settings > Privacy); off by default. */
    inline constexpr const char* kEnabledSetting = "telemetry.enabled";

    /** @brief How a send went. */
    enum class SendResult : std::uint8_t
    {
        Sent,     // accepted: done with it
        Retry,    // not delivered (offline, server down, rate limited, aborted): try again later
        Rejected, // the server refused it for good (an invalid batch): drop it, or it blocks everything after it
    };

    /**
     * @brief Delivers one request body. abort turns true when the send must stop
     * now (opt-out, exit): give up and answer Retry.
     */
    using Sender =
        std::function<SendResult(const std::string& url, const std::string& body, const std::atomic<bool>& abort)>;

    struct Config
    {
        std::filesystem::path directory; // where the spool lives
        std::string           endpoint;  // e.g. https://telemetry.splinter3d.com/v1/reports
        std::string           appVersion;
        std::string           channel; // "release" or "dev"
        std::chrono::seconds  interval{600};
        bool                  flushOnStart     = true; // send what earlier sessions left as soon as enabled
        std::size_t           maxSamplesPerDay = 1000; // beyond, a day's samples are dropped: one heavy user must not outweigh the rest
        Sender                sender;                  // empty: networking::postJson(endpoint, body, 10 s, abort)
    };

    /**
     * @brief Opt-in performance telemetry: records what operations cost and
     * sends it, with the machine's profile, to the telemetry server.
     *
     * Off until setEnabled(true) (the "telemetry.enabled" setting, off by
     * default); while off, record() does nothing. Samples are appended to a
     * spool file (kSpoolFile, at most kMaxSpoolBytes, oldest dropped first) and
     * a background thread sends them when enabled, then every Config::interval,
     * in requests of at most kMaxSamplesPerRequest; what fails to send stays for
     * the next attempt. Turning it off deletes the spool.
     *
     * Anonymous: nothing identifies the install, so the server cannot tell
     * which samples came from the same machine; times are sent to the hour.
     * At most Config::maxSamplesPerDay samples are recorded a day.
     *
     * Never torn down: it lives until the process exits, so a send still in
     * flight at exit (see shutdown()) cannot outlive it. Thread-safe.
     */
    class Telemetry
    {
      public:
        static constexpr std::string_view kSpoolFile            = "telemetry.pending.jsonl";
        static constexpr std::string_view kSendingFile          = "telemetry.sending.jsonl";
        static constexpr std::size_t      kMaxSpoolBytes        = 1U << 20U;
        static constexpr std::size_t      kTrimmedSpoolBytes    = 768U << 10U; // what a full spool is cut down to
        static constexpr std::size_t      kMaxSamplesPerRequest = 500;
        static constexpr int              kSchema               = 1;
        /** @brief After shutdown()'s budget, how long an aborted send may take to stop. */
        static constexpr std::chrono::milliseconds kAbortGrace{1500};

        static Telemetry& getInstance();

        Telemetry(const Telemetry&)            = delete;
        Telemetry& operator=(const Telemetry&) = delete;
        Telemetry(Telemetry&&)                 = delete;
        Telemetry& operator=(Telemetry&&)      = delete;
        ~Telemetry()                           = default;

        /** @brief Where and what to send. Does not enable anything; takes effect for later records and sends. */
        void configure(Config config);

        /**
         * @brief On: starts the sender thread (ignored until configure() gave
         * a directory). Off: stops recording, stops the thread without waiting
         * for a send in flight, and deletes the spool.
         */
        void               setEnabled(bool on);
        [[nodiscard]] bool enabled() const noexcept;

        /**
         * @brief Declares the kEnabledSetting toggle and follows it, from its
         * saved value on. Call after configure(); without a directory, declares
         * nothing and leaves telemetry off. UI thread only.
         */
        void useSettings(settings::SettingsRegistry& settings);

        /** @brief Spools one sample of `operation` if enabled; never throws, never blocks on the network. */
        void record(std::string_view operation, const benchmark::Report& report, Attributes attributes = {}) noexcept;

        /**
         * @brief Sends everything spooled now, on the calling thread.
         * @return true when nothing is left to send.
         */
        bool flush();

        /**
         * @brief At exit: stops recording and the thread, then tries one last
         * flush for at most `budget`. What could not be sent stays spooled for
         * the next session.
         */
        void shutdown(std::chrono::milliseconds budget);

#if defined(SPLINTER3D_TESTING)
        /** @brief Test-only: aborts and waits for any send, disables, and forgets the configuration (files are left alone). */
        void reset();
#endif

      private:
        Telemetry() = default;

        void           startThread();
        void           stopThread();
        void           run(const std::stop_token& stop, std::chrono::seconds interval, bool flushOnStart);
        void           appendLine(const std::string& line) const;
        static void    deleteFiles(const std::filesystem::path& directory);
        nlohmann::json machineJson(); // this machine's profile (collected once)
        void           abortSends();  // under _mutex

        mutable std::mutex _mutex; // config, enabled state, daily count, spool file
        std::mutex         _flushMutex;
        Config             _config;
        std::atomic<bool>  _enabled{false};
        // Bumped by every setEnabled() change: a send started under another
        // generation must neither go on nor write its batch back (the user
        // opted out, maybe in again, meanwhile).
        std::atomic<std::uint64_t>                      _generation{0};
        std::atomic<bool>                               _closed{false};      // after shutdown(): nothing more is recorded
        std::atomic<bool>                               _aborting{false};    // shutdown()'s budget ran out: sends stop at once
        std::vector<std::shared_ptr<std::atomic<bool>>> _inflight;           // abort flags of the sends in progress (under _mutex)
        std::int64_t                                    _day           = -1; // days since the epoch of the samples counted in _recordedToday
        std::size_t                                     _recordedToday = 0;

        std::mutex                    _profileMutex;
        std::optional<MachineProfile> _profile;

        settings::Subscription _settingsSubscription; // UI thread only

        std::mutex                  _threadMutex;
        std::condition_variable_any _wake;
        std::jthread                _thread;
    };
} // namespace platform::telemetry
