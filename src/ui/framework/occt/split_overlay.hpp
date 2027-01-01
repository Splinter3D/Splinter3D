#pragma once

#include "application/service/scene_geometry.hpp"
#include "application/service/scene_service.hpp"
#include "application/service/split_progress.hpp"

#include <AIS_InteractiveContext.hxx>
#include <Quantity_Color.hxx>
#include <array>
#include <map>
#include <vector>

namespace ui::framework::occt
{
    class LinesObject;

    /**
     * @brief What is drawn over a model while it is split: a sheet of light
     * that sweeps it along each axis in turn, looking for where to cut; the
     * outline of each cut once made, seen through the model; then the joints.
     *
     * In layers of their own, drawn again without the models (see
     * BrushOverlay): it moves smoothly however large they are, and takes next
     * to nothing from the threads that split.
     */
    class SplitOverlay
    {
      public:
        SplitOverlay(occ::handle<AIS_InteractiveContext> context, const Quantity_Color& light);

        /** @brief A model starts being split: its box in the scene. */
        void begin(application::service::ModelId model, const application::service::Box3& box);
        void add(application::service::ModelId model, const application::service::SplitProgress::News& news);
        /** @brief It is over: what was drawn fades away; or is gone at once. */
        void finish(application::service::ModelId model, bool fades);

        /** @brief Draws everything as it is this many seconds after the last time; on screen with the next drawing. False once nothing is left. */
        bool advance(double seconds);

        [[nodiscard]] bool isEmpty() const noexcept;

      private:
        // An outline, or the joints, drawn twice: in plain sight, and faintly through the model.
        struct Mark
        {
            occ::handle<LinesObject> seen;
            occ::handle<LinesObject> through;
            double                   age = 0.0; // seconds
        };

        struct Show
        {
            application::service::Box3              box;
            std::array<occ::handle<LinesObject>, 3> sheets; // across each axis
            std::vector<Mark>                       marks;
            double                                  age    = 0.0;
            double                                  fading = -1.0; // for how long; less than none: it is not
        };

        void display(const occ::handle<LinesObject>& object);
        void sweep(const Show& show);
        void remove(const Show& show);

        occ::handle<AIS_InteractiveContext>           context_;
        Quantity_Color                                light_;
        std::map<application::service::ModelId, Show> shows_;
    };
} // namespace ui::framework::occt
