#include "telemetry.hpp"

#include "platform/logger/logger.hpp"
#include "platform/networking/http_client.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <fstream>
#include <functional>
#include <iterator>
#include <map>
#include <memory>
#include <random>
#include <span>
#include <sstream>
#include <string_view>
#include <utility>
#include <vector>

namespace platform::telemetry
{
    namespace
    {
        std::string makeUuidV4()
        {
            std::random_device                           seed;
            std::mt19937_64                              engine((static_cast<std::uint64_t>(seed()) << 32U) ^ seed());
            std::uniform_int_distribution<std::uint32_t> byte(0, 255);
            std::array<std::uint8_t, 16>                 bytes{};
            std::ranges::generate(bytes, [&] { return static_cast<std::uint8_t>(byte(engine)); });
            bytes[6] = static_cast<std::uint8_t>((bytes[6] & 0x0FU) | 0x40U); // version 4
            bytes[8] = static_cast<std::uint8_t>((bytes[8] & 0x3FU) | 0x80U); // RFC 4122 variant

            static constexpr std::string_view kHex = "0123456789abcdef";
            std::string                       id;
            for (std::size_t i = 0; i < bytes.size(); ++i)
            {
                if (i == 4 || i == 6 || i == 8 || i == 10)
                    id += '-';
                id += kHex[bytes[i] >> 4U];
                id += kHex[bytes[i] & 0x0FU];
            }
            return id;
        }

        // An older build kept a random install id here; anonymous telemetry deletes it.
        constexpr std::string_view kLegacyIdFile = "telemetry.id";

        std::vector<std::string> readLines(const std::filesystem::path& path)
        {
            std::vector<std::string> lines;
            std::ifstream            file(path, std::ios::binary);
            for (std::string line; std::getline(file, line);)
                if (!line.empty())
                    lines.push_back(std::move(line));
            return lines;
        }

        // Whole lines only: a line cut short by a crash has no '\n' and is dropped when read back.
        // False when not everything was written (e.g. the disk is full).
        bool writeLines(const std::filesystem::path& path, const std::vector<std::string>& lines, std::ios::openmode mode)
        {
            std::ofstream file(path, std::ios::binary | mode);
            for (const auto& line : lines)
                file << line << '\n';
            file.close();
            return !file.fail();
        }

        // True when the file is not empty and its last byte is not '\n': a crash cut its last line short.
        bool endsMidLine(const std::filesystem::path& path)
        {
            std::ifstream file(path, std::ios::binary | std::ios::ate);
            if (!file || file.tellg() <= 0)
                return false;
            file.seekg(-1, std::ios::end);
            char last = '\n';
            file.get(last);
            return last != '\n';
        }

        void removeQuietly(const std::filesystem::path& path)
        {
            std::error_code ec;
            std::filesystem::remove(path, ec);
        }

        struct SpooledSample
        {
            std::string    line;
            nlohmann::json sample;
        };

        // A line as appendLine() writes it, or nothing if it is damaged.
        std::optional<std::pair<std::string, SpooledSample>> parseLine(const std::string& line)
        {
            const auto json = nlohmann::json::parse(line, nullptr, false);
            if (json.is_discarded() || !json.is_object())
                return std::nullopt;
            const auto app    = json.find("app");
            const auto sample = json.find("sample");
            if (app == json.end() || sample == json.end() || !sample->is_object() || !sample->contains("operation") ||
                !app->is_object() || !app->contains("version") || !app->contains("channel") ||
                !(*app)["version"].is_string() || !(*app)["channel"].is_string())
                return std::nullopt;
            return std::make_pair(app->dump(), SpooledSample{line, *sample});
        }

        // Spooled samples grouped by app version/channel (the JSON of "app"),
        // groups and samples in the order they were recorded.
        struct Batches
        {
            std::vector<std::string>                          order;
            std::map<std::string, std::vector<SpooledSample>> groups;
        };

        Batches groupByApp(const std::vector<std::string>& lines)
        {
            Batches batches;
            for (const auto& line : lines)
            {
                auto parsed = parseLine(line);
                if (!parsed)
                    continue; // damaged (e.g. cut short by a crash): dropped
                auto [app, sample] = std::move(*parsed);
                if (!batches.groups.contains(app))
                    batches.order.push_back(app);
                batches.groups[app].push_back(std::move(sample));
            }
            return batches;
        }

        SendResult postBatch(const std::string& url, const std::string& body, const std::atomic<bool>& stop)
        {
            const auto result = networking::postJson(url, body, std::chrono::seconds(10), &stop);
            if (result.ok)
                return SendResult::Sent;
            // 4xx: the batch itself is wrong, retrying cannot help - except a timeout or a rate limit.
            const bool refused = result.status >= 400 && result.status < 500 && result.status != 408 && result.status != 429;
            return refused ? SendResult::Rejected : SendResult::Retry;
        }

        // What a send needs besides the samples.
        struct Delivery
        {
            const Sender*            send     = nullptr;
            const std::string*       endpoint = nullptr;
            const nlohmann::json*    machine  = nullptr;
            const std::atomic<bool>* abort    = nullptr;
            std::function<bool()>    current; // false once the user opted out (or in again) meanwhile
        };

        // One request with samples of one app; Retry if it was not delivered.
        SendResult sendBatch(const Delivery& delivery, const std::string& app, std::span<const SpooledSample> samples)
        {
            if (!delivery.current() || *delivery.abort)
                return SendResult::Retry;
            nlohmann::json body{{"schema", Telemetry::kSchema},
                                {"app", nlohmann::json::parse(app)},
                                {"machine", *delivery.machine},
                                {"samples", nlohmann::json::array()}};
            for (const auto& sample : samples)
                body["samples"].push_back(sample.sample);
            try
            {
                return (*delivery.send)(*delivery.endpoint, body.dump(), *delivery.abort);
            }
            catch (...)
            {
                // Treated as not delivered (Retry): the batch stays for the next attempt.
                platform::logger::reportIgnored("[telemetry] sending");
                return SendResult::Retry;
            }
        }

        // Sends the batches in order, until one is not delivered: the lines of
        // that one and of every later one (to keep the order) are returned.
        std::vector<std::string> sendInOrder(const Delivery& delivery, const Batches& batches)
        {
            std::vector<std::string> unsent;
            for (const auto& app : batches.order)
            {
                const auto& samples = batches.groups.at(app);
                for (std::size_t first = 0; first < samples.size(); first += Telemetry::kMaxSamplesPerRequest)
                {
                    const std::span<const SpooledSample> batch(samples.data() + first,
                                                               std::min(samples.size() - first, Telemetry::kMaxSamplesPerRequest));
                    if (unsent.empty() && sendBatch(delivery, app, batch) != SendResult::Retry)
                        continue; // sent, or refused for good: dropped either way
                    if (unsent.empty() && !delivery.current())
                        return unsent; // opted out meanwhile: the rest is dropped
                    std::ranges::transform(batch, std::back_inserter(unsent), &SpooledSample::line);
                }
            }
            return unsent;
        }
    } // namespace

    Telemetry& Telemetry::getInstance()
    {
        // Leaked on purpose: a send still in flight at exit must never see it destroyed.
        static auto* const instance = new Telemetry();
        return *instance;
    }

    void Telemetry::configure(Config config)
    {
        const std::scoped_lock lock(_mutex);
        _config = std::move(config);
    }

    bool Telemetry::enabled() const noexcept
    {
        return _enabled.load(std::memory_order_acquire) && !_closed.load(std::memory_order_acquire);
    }

    void Telemetry::useSettings(settings::SettingsRegistry& settings)
    {
        {
            const std::scoped_lock lock(_mutex);
            if (_config.directory.empty())
            {
                logger::clog("[telemetry] no per-user folder: telemetry unavailable");
                return;
            }
        }

        using settings::Kind;
        _settingsSubscription = settings.add(
            {kEnabledSetting, "settings.section.privacy", "settings.telemetry.enabled", "settings.telemetry.note", Kind::Toggle, "0", {}},
            [this](const std::string& value) {
                setEnabled(value == "1");
                logger::clog("[telemetry] ", value == "1" ? "on" : "off");
            });
        setEnabled(settings.isOn(kEnabledSetting));
        logger::clog("[telemetry] ", enabled() ? "on" : "off (opt-in in Settings > Privacy)");
    }

    void Telemetry::abortSends()
    {
        for (const auto& abort : _inflight)
            abort->store(true);
    }

    void Telemetry::setEnabled(bool on)
    {
        {
            const std::scoped_lock lock(_mutex);
            if (_closed || on == _enabled.load() || (on && _config.directory.empty()))
                return;
            ++_generation;
            if (on)
            {
                std::error_code ec;
                std::filesystem::create_directories(_config.directory, ec);
                removeQuietly(_config.directory / kLegacyIdFile);
                _enabled.store(true, std::memory_order_release);
            }
            else
            {
                _enabled.store(false, std::memory_order_release);
                abortSends(); // "deleted at once": a batch in flight stops too
                deleteFiles(_config.directory);
            }
        }
        if (on)
            startThread();
        else
            stopThread();
    }

    void Telemetry::deleteFiles(const std::filesystem::path& directory)
    {
        if (directory.empty())
            return;
        removeQuietly(directory / kSpoolFile);
        removeQuietly(directory / kSendingFile);
        removeQuietly(directory / kLegacyIdFile);
    }

    void Telemetry::record(std::string_view operation, const benchmark::Report& report, Attributes attributes) noexcept
    {
        if (!enabled())
            return;
        try
        {
            Sample sample;
            sample.operation          = std::string(operation);
            sample.at                 = std::chrono::system_clock::now();
            sample.report             = report;
            sample.attributes         = std::move(attributes);
            nlohmann::json sampleJson = toJson(sample);
            sampleJson["id"]          = makeUuidV4(); // lets the server ignore a sample it already has

            const std::scoped_lock lock(_mutex);
            if (!enabled() || _config.directory.empty())
                return;
            const auto day = std::chrono::floor<std::chrono::days>(sample.at).time_since_epoch().count();
            if (day != _day)
            {
                _day           = day;
                _recordedToday = 0;
            }
            if (_recordedToday >= _config.maxSamplesPerDay)
                return;
            ++_recordedToday;
            const nlohmann::json line{{"app", {{"version", _config.appVersion}, {"channel", _config.channel}}},
                                      {"sample", std::move(sampleJson)}};
            appendLine(line.dump());
        }
        catch (...)
        {
            // Telemetry must never break what it measures: the sample is lost.
            platform::logger::reportIgnored("[telemetry] recording a sample");
        }
    }

    // Under _mutex.
    void Telemetry::appendLine(const std::string& line) const
    {
        const auto spool = _config.directory / kSpoolFile;
        {
            const bool    cutShort = endsMidLine(spool); // end the damaged line, or this one would be glued to it
            std::ofstream file(spool, std::ios::binary | std::ios::app);
            if (cutShort)
                file << '\n';
            file << line << '\n';
        }
        std::error_code ec;
        if (std::filesystem::file_size(spool, ec) <= kMaxSpoolBytes || ec)
            return;

        // Full: keep the newest lines that fit in kTrimmedSpoolBytes.
        const std::vector<std::string> lines = readLines(spool);
        std::size_t                    kept  = 0;
        std::size_t                    first = lines.size();
        while (first > 0 && kept + lines[first - 1].size() + 1 <= kTrimmedSpoolBytes)
            kept += lines[--first].size() + 1;
        writeLines(spool, std::vector<std::string>(lines.begin() + static_cast<std::ptrdiff_t>(first), lines.end()),
                   std::ios::trunc);
    }

    nlohmann::json Telemetry::machineJson()
    {
        const std::scoped_lock lock(_profileMutex);
        if (!_profile)
            _profile = collectMachineProfile();
        return toJson(*_profile);
    }

    bool Telemetry::flush()
    {
        const std::scoped_lock flushLock(_flushMutex);

        // Flushing also runs during shutdown (closed): only an opt-out stops it.
        Config                             config;
        std::uint64_t                      generation = 0;
        std::shared_ptr<std::atomic<bool>> abort;
        {
            const std::scoped_lock lock(_mutex);
            if (!_enabled || _config.directory.empty())
                return true;
            config     = _config;
            generation = _generation;
            abort      = std::make_shared<std::atomic<bool>>(_aborting.load());
            _inflight.push_back(abort);
        }
        const auto spool   = config.directory / kSpoolFile;
        const auto sending = config.directory / kSendingFile;
        const auto current = [&] { return _generation.load() == generation; };
        const auto done    = [&](bool empty) {
            std::erase(_inflight, abort); // under _mutex
            return empty;
        };

        // Take what is spooled now; records made while sending go to a new spool.
        {
            const std::scoped_lock lock(_mutex);
            if (!current())
                return done(true);
            // After a crash, sending may still hold a batch. If the spool cannot be set aside
            // whole (full disk), it stays: a line in both files is sent twice, and the server
            // drops the second copy by its id.
            if (!writeLines(sending, readLines(spool), std::ios::app))
                return done(false);
            removeQuietly(spool);
        }

        const Batches            batches = groupByApp(readLines(sending));
        const nlohmann::json     machine = machineJson();
        const Sender             send    = config.sender ? config.sender : Sender(&postBatch);
        const Delivery           delivery{&send, &config.endpoint, &machine, abort.get(), current};
        std::vector<std::string> unsent = sendInOrder(delivery, batches);

        // Unsent lines go back in front of what was recorded meanwhile - unless the user
        // opted out (and maybe in again) meanwhile: then that data was to be deleted.
        const std::scoped_lock lock(_mutex);
        removeQuietly(sending);
        if (!current() || unsent.empty())
            return done(true);
        std::vector<std::string> lines   = std::move(unsent);
        std::vector<std::string> spooled = readLines(spool);
        std::ranges::move(spooled, std::back_inserter(lines));
        writeLines(spool, lines, std::ios::trunc);
        return done(false);
    }

    void Telemetry::startThread()
    {
        std::chrono::seconds interval{};
        bool                 flushOnStart = false;
        {
            const std::scoped_lock lock(_mutex);
            interval     = _config.interval;
            flushOnStart = _config.flushOnStart;
        }
        const std::scoped_lock lock(_threadMutex);
        if (_thread.joinable())
            return;
        _thread = std::jthread([this, interval, flushOnStart](const std::stop_token& stop) { run(stop, interval, flushOnStart); });
    }

    void Telemetry::stopThread()
    {
        const std::scoped_lock lock(_threadMutex);
        if (!_thread.joinable())
            return;
        _thread.request_stop();
        _wake.notify_all();
        // Not joined: it may be waiting on the network. It sees the stop request, then exits.
        _thread.detach();
    }

    void Telemetry::run(const std::stop_token& stop, std::chrono::seconds interval, bool flushOnStart)
    {
        if (flushOnStart && !stop.stop_requested())
            flush();
        std::mutex wait;
        while (!stop.stop_requested())
        {
            std::unique_lock lock(wait);
            if (_wake.wait_for(lock, stop, interval, [] { return false; }), stop.stop_requested())
                return;
            lock.unlock();
            flush();
        }
    }

    void Telemetry::shutdown(std::chrono::milliseconds budget)
    {
        const bool wasEnabled = enabled();
        _closed.store(true, std::memory_order_release); // nothing more is recorded; the spool and id stay
        stopThread();
        if (!wasEnabled)
            return;

        // One last send, given at most `budget`; then recording stops for good.
        struct Done
        {
            std::mutex              mutex;
            std::condition_variable cv;
            bool                    done = false;
        };

        auto             done = std::make_shared<Done>();
        std::thread      last([this, done] {
            try
            {
                flush();
            }
            catch (...)
            {
                // What was not sent stays spooled for the next session.
                platform::logger::reportIgnored("[telemetry] final flush");
            }
            const std::scoped_lock lock(done->mutex);
            done->done = true;
            done->cv.notify_all();
        });
        std::unique_lock lock(done->mutex);
        if (!done->cv.wait_for(lock, budget, [&] { return done->done; }))
        {
            // Out of time: stop every send (this one, and the background thread's) and give them a
            // moment to unwind, so no transfer is still running while the process exits.
            {
                const std::scoped_lock stateLock(_mutex);
                _aborting = true;
                abortSends();
            }
            done->cv.wait_for(lock, kAbortGrace, [&] { return done->done; });
        }
        lock.unlock();
        // What could not be sent stays spooled for the next start.
        last.detach();
    }

#if defined(SPLINTER3D_TESTING)
    void Telemetry::reset()
    {
        _settingsSubscription.reset();
        stopThread();
        {
            const std::scoped_lock lock(_mutex);
            abortSends(); // what an earlier test left sending stops now...
        }
        // ...and is waited for (_flushMutex), so the next test starts clean
        const std::scoped_lock locks(_flushMutex, _mutex);
        _inflight.clear();
        ++_generation;
        _enabled.store(false, std::memory_order_release);
        _closed.store(false, std::memory_order_release);
        _aborting.store(false, std::memory_order_release);
        _day           = -1;
        _recordedToday = 0;
        _config        = Config{};
    }
#endif
} // namespace platform::telemetry
