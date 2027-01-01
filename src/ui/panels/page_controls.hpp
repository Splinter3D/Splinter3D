#pragma once

#include "application/service/printer_catalog.hpp"

#include <wx/string.h>

class wxBoxSizer;
class wxPanel;
class wxSizer;
class wxSpinCtrlDouble;
class wxStaticText;
class wxWindow;

/**
 * @file page_controls.hpp
 * @brief What the pages of the side dock that hold many controls are made of.
 */

namespace ui::panels
{
    inline constexpr int kPageWidth     = 300;
    inline constexpr int kPageTextWidth = 244; ///< leaves room for a scrollbar
    inline constexpr int kPageGap       = 8;

    /** @brief Adds a text as wide as the page, `top` under what is above. */
    wxStaticText* addText(wxWindow* parent, wxSizer* layout, const wxString& text, int top = kPageGap);

    /** @brief A box that groups what goes together, under a title. */
    struct PageGroup
    {
        wxPanel*    box    = nullptr; ///< the parent of what is in it
        wxBoxSizer* layout = nullptr; ///< where that goes
    };

    PageGroup addGroup(wxWindow* page, wxSizer* layout, const wxString& title);

    wxSpinCtrlDouble* makeField(wxWindow* parent, double smallest, double largest, double step, double value, unsigned digits = 2);

    /** @brief Which printer it is for, and where to pick another. */
    wxString describePrinter(const application::service::ChosenPrinter& printer);

    /** @brief A saved number: always with a dot, whatever the language. */
    wxString toSavedText(double value);
} // namespace ui::panels
