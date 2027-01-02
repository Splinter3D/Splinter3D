#pragma once

#include <array>
#include <wx/window.h>

namespace ui::widgets
{
    /**
     * @brief How far something that goes through stages is: a bar in as many
     * pieces, each as long as its stage usually takes. It fills smoothly, and
     * a gleam runs along the stage under way: one can tell it is still at it
     * however slowly it fills.
     */
    class StageBar final : public wxWindow
    {
      public:
        static constexpr std::size_t kStages = 3;

        /** @param ends How much is done once each stage is over, the last one being 1. */
        StageBar(wxWindow* parent, const std::array<double, kStages>& ends);

        /** @brief Starts again from nothing. */
        void Reset();
        /** @brief How much is done, from 0 to 1. What is shown gets there with Advance(), and never goes back. */
        void SetDone(double done);
        /** @brief Time goes by: to be called about 30 times a second while it is under way. */
        void Advance(double seconds);

        /** @brief How much is shown as done. */
        [[nodiscard]] double GetShown() const noexcept;

      protected:
        [[nodiscard]] wxSize DoGetBestClientSize() const override;

      private:
        void onPaint();

        std::array<double, kStages> ends_;
        double                      done_  = 0.0;
        double                      shown_ = 0.0;
        double                      time_  = 0.0; // for the gleam, seconds
    };
} // namespace ui::widgets
