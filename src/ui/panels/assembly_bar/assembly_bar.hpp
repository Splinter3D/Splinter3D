#pragma once

#include "application/service/assembly_show.hpp"

#include <functional>
#include <wx/panel.h>

class wxButton;
class wxChoice;
class wxStaticText;
class wxToggleButton;

namespace ui::widgets
{
    class Timeline;
}

namespace ui::panels
{
    /**
     * @brief Under the 3D view while split models go back together there: what
     * is being done, and what a video player has to play it, stop it, and go
     * forwards and backwards in it. Only there while one is on.
     */
    class AssemblyBar final : public wxPanel
    {
      public:
        using AssemblyShow = application::service::AssemblyShow;

        struct Actions
        {
            /** The one that is on; null if none is. */
            std::function<const AssemblyShow*()> show = nullptr;
            /** Does something to it. */
            std::function<void(const std::function<void(AssemblyShow&)>&)> change = nullptr;
            std::function<void()>                                          close  = nullptr;
        };

        AssemblyBar(wxWindow* parent, Actions actions);

        /** @brief To be called whenever it starts, moves or ends: shows where it is at. */
        void Follow();

      private:
        wxButton* addButton(const char* icon, const char* label, std::function<void()> onClicked);
        void      playOrStop();
        void      begin(const AssemblyShow& show); // another one than before

        Actions            actions_;
        wxButton*          previous_  = nullptr;
        wxButton*          play_      = nullptr;
        wxButton*          next_      = nullptr;
        wxButton*          close_     = nullptr;
        wxStaticText*      text_      = nullptr;
        wxStaticText*      clock_     = nullptr;
        wxChoice*          speed_     = nullptr;
        wxToggleButton*    loop_      = nullptr;
        widgets::Timeline* timeline_  = nullptr;
        bool               isPlaying_ = false; // as the button shows it
    };

    /** @brief What the step under way is, in words. */
    [[nodiscard]] wxString describe(const application::service::AssemblyShow& show);
} // namespace ui::panels
