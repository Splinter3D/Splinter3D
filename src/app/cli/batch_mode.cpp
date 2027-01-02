#include "batch_mode.hpp"

#include "application/service/printer_catalog.hpp"
#include "application/service/scene_service.hpp"
#include "application/workflow/batch_runner.hpp"
#include "core/utils/data_root.hpp"
#include "core/utils/user_dirs.hpp"
#include "platform/locale/locale_manager.hpp"
#include "platform/threading/dispatcher.hpp"

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <optional>
#include <string>

namespace app::cli
{
    namespace
    {
        std::filesystem::path dataRootOf(const std::string& program)
        {
            std::error_code             ec;
            const std::filesystem::path executable =
                std::filesystem::absolute(std::filesystem::path(std::u8string(program.begin(), program.end())), ec);
            std::filesystem::path dataRoot = core::utils::findDataRoot(ec ? std::filesystem::path() : executable);
            if (dataRoot.empty())
                dataRoot = std::filesystem::current_path();
            return dataRoot;
        }

        std::filesystem::path pathFromUtf8(const std::string& utf8)
        {
            return {std::u8string(utf8.begin(), utf8.end())};
        }
    } // namespace

    std::optional<int> runBatchIfRequested(const std::vector<std::string>& args)
    {
        const auto flag = std::ranges::find(args, "--batch");
        if (flag == args.end())
            return std::nullopt;

        if (std::next(flag) == args.end())
        {
            std::cerr << "usage: splinter3D --batch <script.json> [--report <report.json>]\n";
            return kBatchUsageError;
        }

        // Optional: where to write the measurements of every step (BatchRunner::reportJson()).
        std::optional<std::string> reportArg;
        if (const auto reportFlag = std::ranges::find(args, "--report"); reportFlag != args.end())
        {
            if (std::next(reportFlag) == args.end())
            {
                std::cerr << "usage: splinter3D --batch <script.json> [--report <report.json>]\n";
                return kBatchUsageError;
            }
            reportArg = *std::next(reportFlag);
        }

        // args are UTF-8 (see main.cpp), which std::filesystem::path(std::string)
        // would misread on Windows.
        const std::string&          scriptArg = *std::next(flag);
        const std::filesystem::path script    = pathFromUtf8(scriptArg);
        if (!std::filesystem::is_regular_file(script))
        {
            std::cerr << "[batch] script not found: " << scriptArg << "\n";
            return kBatchUsageError;
        }

        using application::service::PrinterCatalog;
        const auto                         dataRoot = dataRootOf(args.front());
        application::service::SceneService scene;
        application::workflow::BatchRunner runner(scene, std::cout, PrinterCatalog::loadOrEmpty(dataRoot / "assets" / PrinterCatalog::kAsset));
        auto&                              dispatcher = platform::threading::Dispatcher::getInstance();
        // Scripts and their output are machine-read: keep the messages in English.
        platform::locale::LocaleManager::get().init((dataRoot / "assets" / "locale").string());
        platform::locale::LocaleManager::get().setLanguage("en");
        dispatcher.load(platform::threading::Dispatcher::locateProfiles(core::utils::profilesDir(dataRoot), dataRoot));
        const auto result = runner.runFile(script);
        dispatcher.save();
        std::cout.flush();

        if (reportArg)
        {
            std::ofstream report(pathFromUtf8(*reportArg), std::ios::binary | std::ios::trunc);
            report << application::workflow::BatchRunner::reportJson(result) << "\n";
            if (!report)
            {
                std::cerr << "[batch] cannot write report " << *reportArg << "\n";
                return kBatchUsageError;
            }
        }

        if (result.ok)
        {
            std::cout << "[batch] done: " << result.stepsRun << " step(s)\n";
            return kBatchOk;
        }

        std::cerr << "[batch] failed: " << result.error << "\n";
        // Nothing ran at all: the script itself is unusable.
        return result.stepsRun == 0 && !result.error.starts_with("step ") ? kBatchUsageError : kBatchStepFailed;
    }
} // namespace app::cli
