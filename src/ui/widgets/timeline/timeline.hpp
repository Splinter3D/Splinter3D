#pragma once

#include <functional>
#include <vector>
#include <wx/window.h>

namespace ui::widgets
{
    /**
     * @brief Where something that lasts is at: a line from its start to its
     * end, with a mark where each of its steps is over, and a knob to go
     * anywhere. Dragged, clicked, or moved with the keyboard: the arrows by a
     * second, Page Up and Page Down by a step, Home and End. Anything that
     * grows will do for the time: the layers of a print, one a second.
     */
    class Timeline final : public wxWindow
    {
      public:
        struct Actions
        {
            std::function<void(double time)>  seek     = nullptr;
            std::function<void(bool forward)> step     = nullptr;
            std::function<void()>             playStop = nullptr; ///< the space bar
        };

        Timeline(wxWindow* parent, Actions actions);

        /** @brief How long it lasts, and its marks, in seconds. */
        void SetSpan(double duration, std::vector<double> marks);
        /** @brief Where it is at. Only shows it: seek is not told. */
        void SetTime(double time);

        [[nodiscard]] double GetTime() const noexcept;

      protected:
        [[nodiscard]] wxSize DoGetBestClientSize() const override;

      private:
        void                 onPaint();
        void                 onKey(wxKeyEvent& event);
        void                 drag(int x);
        void                 tell(double time);
        [[nodiscard]] double placeOf(double time) const; // along X
        [[nodiscard]] double inset() const;              // room for the knob at both ends

        Actions             actions_;
        std::vector<double> marks_;
        double              duration_  = 0.0;
        double              time_      = 0.0;
        bool                isHovered_ = false;
    };
} // namespace ui::widgets
