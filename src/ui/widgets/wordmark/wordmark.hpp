#pragma once

#include <wx/bitmap.h>
#include <wx/window.h>

namespace ui::widgets
{
    /**
     * @brief The brand, as at the top of splinter3d.com: the logo, and the
     * name in its two colours.
     */
    class Wordmark final : public wxWindow
    {
      public:
        explicit Wordmark(wxWindow* parent);

      protected:
        [[nodiscard]] wxSize DoGetBestClientSize() const override;

      private:
        void onPaint();

        wxBitmap logo_;
    };
} // namespace ui::widgets
