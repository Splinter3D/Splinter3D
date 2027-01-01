#include "wx_app.hpp"

#include "app/app.hpp"
#include "app/bootstrap/bootstrap.hpp"
#include "core/utils/os_compatibility.hpp"
#include "platform/benchmark/benchmark.hpp"
#include "platform/telemetry/telemetry.hpp"
#include "platform/threading/dispatcher.hpp"
#include "ui/framework/wx/assets/assets.hpp"
#include "ui/framework/wx/theme/palette.hpp"

#include <chrono>
#include <vector>
#include <wx/dcmemory.h>
#include <wx/image.h>

namespace app
{
    namespace
    {
        // The brand on the website's background, as the window that follows.
        wxBitmap splashOf(const wxImage& wordmark)
        {
            constexpr int kWidth  = 640;
            constexpr int kHeight = 260;
            constexpr int kInset  = 60;
            const int     width   = kWidth - 2 * kInset;
            wxBitmap      splash(kWidth, kHeight);
            wxMemoryDC    dc(splash);
            dc.SetBackground(wxBrush(ui::framework::wx::theme::paletteOf(ui::framework::wx::theme::Mode::Dark).window));
            dc.Clear();
            const wxBitmap shown(wordmark.Scale(width, width * wordmark.GetHeight() / wordmark.GetWidth(), wxIMAGE_QUALITY_HIGH));
            dc.DrawBitmap(shown, kInset, (kHeight - shown.GetHeight()) / 2, true);
            dc.SelectObject(wxNullBitmap);
            return splash;
        }

        constexpr int kSignalPollMs = 100;
        constexpr int kFrameTickMs  = 16; // ~60 Hz
    } // namespace

    // wx creates the app before Initialize() starts GTK, so this is early enough.
    WxApp::WxApp()
    {
        core::utils::preferX11Backend();
    }

    WxApp::~WxApp() = default;

    bool WxApp::OnInit()
    {
        if (!wxApp::OnInit())
            return false;

        wxInitAllImageHandlers();

        if (const wxImage wordmark = ui::framework::wx::assets::picture("icons/logo_full_no_bg.png"); wordmark.IsOk())
        {
            splash_screen_ = new wxSplashScreen(
                splashOf(wordmark),
                wxSPLASH_CENTRE_ON_SCREEN | wxSPLASH_NO_TIMEOUT,
                0,
                nullptr,
                wxID_ANY,
                wxDefaultPosition,
                wxDefaultSize,
                wxBORDER_NONE | wxSTAY_ON_TOP);
            splash_screen_->Show();
            wxYield();
        }

        application_ = Bootstrap::build(this->argc, this->argv);

        if (!application_)
            return false;

        const bool initialized = application_->init();
        if (splash_screen_ != nullptr)
        {
            splash_screen_->Destroy();
            splash_screen_ = nullptr;
        }

        // Signal handlers can't safely touch wx, so they only set a flag
        // (core::utils::InstallSignalHandlers(), called by Bootstrap); poll it
        // from the GUI thread.
        signal_timer_.Bind(wxEVT_TIMER, &WxApp::onSignalPoll, this);
        signal_timer_.Start(kSignalPollMs);

        // UI heartbeat for platform::benchmark::FrameClock: only fires while
        // the event loop runs, so benchmarks can tell when the UI froze.
        frame_timer_.Bind(wxEVT_TIMER, [](wxTimerEvent& /*event*/) { platform::benchmark::FrameClock::tick(); });
        frame_timer_.Start(kFrameTickMs);
        return initialized;
    }

    void WxApp::onSignalPoll(wxTimerEvent& /*event*/)
    {
        if (!core::utils::SignalReceived())
            return;
        core::utils::ClearSignal();
        signal_timer_.Stop();

        // Close every window as if the user did (copy: closing edits the list),
        // then leave the main loop so OnExit() runs and the process exits normally.
        const std::vector<wxWindow*> windows(wxTopLevelWindows.begin(), wxTopLevelWindows.end());
        for (wxWindow* window : windows)
            window->Close(true);
        ExitMainLoop();
    }

    int WxApp::OnExit()
    {
        application_.reset(); // the windows are wx's: App deletes none of them
        platform::threading::Dispatcher::getInstance().save();
        // Last chance to send this session's telemetry; what does not make it stays for the next start.
        platform::telemetry::Telemetry::getInstance().shutdown(std::chrono::seconds(2));

        return wxApp::OnExit();
    }
} // namespace app
