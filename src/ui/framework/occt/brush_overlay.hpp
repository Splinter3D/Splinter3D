#pragma once

#include "application/service/paint.hpp"
#include "application/service/scene_geometry.hpp"
#include "application/service/scene_service.hpp"
#include "mesh_presentation.hpp"

#include <AIS_InteractiveContext.hxx>
#include <AIS_InteractiveObject.hxx>
#include <map>
#include <vector>

namespace ui::framework::occt
{
    /**
     * @brief What the paint tool draws over the models: a ring where the brush
     * is, and what it has covered so far, until the model is drawn with it.
     *
     * In a layer of its own, which is drawn again without the models: a stroke
     * follows the mouse however large they are.
     */
    class BrushOverlay
    {
      public:
        explicit BrushOverlay(occ::handle<AIS_InteractiveContext> context);

        /** @brief Shows the brush on a surface: where, and which way that faces, in the scene. */
        void showRing(const application::service::Vec3& at, const application::service::Vec3& normal, double radius);
        void hideRing();

        /** @brief Draws triangles of a model (in its own coordinates) in a colour. */
        void addPatch(application::service::ModelId model, const std::vector<application::service::Stroke::Corners>& triangles, const application::service::Transform& place,
                      const application::service::Rgb& colour);
        /** @brief Forgets those of a model: it now has these colours itself. */
        void dropPatches(application::service::ModelId model);

      private:
        occ::handle<AIS_InteractiveContext>                                                 context_;
        occ::handle<AIS_InteractiveObject>                                                  ring_;
        double                                                                              radius_ = 0.0; // of the ring as it is drawn
        std::map<application::service::ModelId, std::vector<occ::handle<MeshPresentation>>> patches_;
    };
} // namespace ui::framework::occt
