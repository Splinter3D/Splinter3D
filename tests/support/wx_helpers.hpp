#pragma once

#include <chrono>
#include <functional>
#include <thread>
#include <vector>
#include <wx/app.h>
#include <wx/evtloop.h>
#include <wx/frame.h>
#include <wx/glcanvas.h>
#include <wx/utils.h>
#include <wx/window.h>

namespace tests::support
{
    /**
     * @brief Processes pending wx events and idle work (including deferred
     * window destruction), since tests never run wx's main loop.
     */
    inline void pumpEvents()
    {
        wxTheApp->ProcessPendingEvents();
        wxYield();
        wxTheApp->ProcessIdle();
    }

    /**
     * @brief As pumpEvents(), but timers ring too: wxYield() leaves them
     * waiting when no event loop runs.
     *
     * For a moment at most: a timer that rings again before what it does is
     * done, as that of an animation may, would otherwise never let go.
     */
    inline void pumpTimers()
    {
        const auto                 deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(50);
        wxGUIEventLoop             loop;
        const wxEventLoopActivator active(&loop);
        while (loop.Pending() && std::chrono::steady_clock::now() < deadline)
            loop.Dispatch();
        wxTheApp->ProcessIdle();
    }

    /**
     * @brief Pumps events until condition() holds or the timeout expires.
     *
     * @return The final value of condition().
     */
    inline bool pumpUntil(const std::function<bool()>& condition,
                          std::chrono::milliseconds    timeout = std::chrono::seconds(5))
    {
        const auto deadline = std::chrono::steady_clock::now() + timeout;
        while (!condition() && std::chrono::steady_clock::now() < deadline)
        {
            pumpEvents();
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
        return condition();
    }

    /**
     * @brief Gives window the keyboard focus and waits for it to arrive.
     *
     * @return false when its frame never becomes active, so no focus can be
     * had: on GTK, focus only follows SetFocus() once the window manager
     * activates the frame, which focus-stealing prevention may refuse.
     */
    inline bool focusAndWait(wxWindow* window)
    {
        wxGetTopLevelParent(window)->Raise();
        window->SetFocus();
        return pumpUntil([window] {
            wxWindow* focus = wxWindow::FindFocus();
            return focus != nullptr && (focus == window || window->IsDescendant(focus));
        });
    }

    /**
     * @brief Pumps events until window's client size stops changing: GTK
     * lays windows out asynchronously, after the call that changed them.
     *
     * @return Whether it settled before the timeout.
     */
    inline bool pumpUntilLaidOut(wxWindow* window)
    {
        wxSize size   = window->GetClientSize();
        int    stable = 0;
        return pumpUntil([&] {
            const wxSize now = window->GetClientSize();
            stable           = now == size ? stable + 1 : 0;
            size             = now;
            return stable >= 5;
        });
    }

    /**
     * @brief Returns the first descendant of root (depth first) of type T, or
     * nullptr.
     */
    template <typename T>
    T* findDescendant(wxWindow* root)
    {
        for (wxWindow* child : root->GetChildren())
        {
            if (auto* match = dynamic_cast<T*>(child))
                return match;
            if (auto* match = findDescendant<T>(child))
                return match;
        }
        return nullptr;
    }

    /** @brief Every window under root, depth first: each before what it holds. */
    inline std::vector<wxWindow*> descendants(const wxWindow* root)
    {
        std::vector<wxWindow*> found;
        for (wxWindow* child : root->GetChildren())
        {
            found.push_back(child);
            const auto under = descendants(child);
            found.insert(found.end(), under.begin(), under.end());
        }
        return found;
    }

    /** @brief Those of a kind, in the same order. */
    template <typename T>
    std::vector<T*> findDescendants(const wxWindow* root)
    {
        std::vector<T*> found;
        for (wxWindow* child : descendants(root))
            if (auto* match = dynamic_cast<T*>(child))
                found.push_back(match);
        return found;
    }

    /**
     * @brief Owns a top-level frame for one test: destroys it (and lets wx
     * delete it) on scope exit.
     */
    template <typename FrameT = wxFrame>
    class ScopedFrame
    {
      public:
        template <typename... Args>
        explicit ScopedFrame(Args&&... args)
            : _frame(new FrameT(std::forward<Args>(args)...))
        { }

        ~ScopedFrame()
        {
            _frame->Destroy();
            pumpEvents();
        }

        ScopedFrame(const ScopedFrame&)            = delete;
        ScopedFrame& operator=(const ScopedFrame&) = delete;

        FrameT* operator->() const noexcept
        {
            return _frame;
        }

        FrameT* get() const noexcept
        {
            return _frame;
        }

        /// Shows the frame and waits until it is actually on screen (needed
        /// before creating an OpenGL context in it).
        void showAndWait()
        {
            _frame->Show();
            pumpUntil([this] { return _frame->IsShownOnScreen(); });
            // On GTK, a frame says so before there is anything to draw in; a canvas only then.
            if (const auto* canvas = findDescendant<wxGLCanvas>(_frame); canvas != nullptr)
                pumpUntil([canvas] { return canvas->IsShownOnScreen(); });
            pumpEvents();
        }

      private:
        FrameT* _frame;
    };

    /**
     * @brief Sends a menu command to a frame, as clicking the menu item would.
     */
    inline void sendMenuCommand(wxFrame* frame, int id)
    {
        wxCommandEvent event(wxEVT_MENU, id);
        event.SetEventObject(frame);
        frame->ProcessWindowEvent(event);
    }
} // namespace tests::support
