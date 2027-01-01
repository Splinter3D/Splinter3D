#pragma once

#include "application/service/layer_preview.hpp"

#include <AIS_InteractiveContext.hxx>
#include <AIS_InteractiveObject.hxx>
#include <Graphic3d_ClipPlane.hxx>
#include <cstddef>
#include <memory>
#include <vector>

namespace ui::framework::occt
{
    class LinesOfPlastic;

    /**
     * @brief A plate of a sliced print in an OCCT view, up to one of its
     * layers: that one as it is, those under it darker.
     *
     * All layers are with the graphics card once and for all, and a plane
     * hides those above: going from one layer to another takes next to
     * nothing. Only the layer on top is made again.
     */
    class LayerView
    {
      public:
        using SlicedPrint = application::service::SlicedPrint;

        LayerView(occ::handle<AIS_InteractiveContext> context, std::shared_ptr<const SlicedPrint> print);
        ~LayerView(); ///< What is drawn goes with it.
        LayerView(const LayerView&)            = delete;
        LayerView& operator=(const LayerView&) = delete;
        LayerView(LayerView&&)                 = delete;
        LayerView& operator=(LayerView&&)      = delete;

        /** @brief Draws the layers of a plate up to this one; the nearest there is. Another plate is shown with all that is on it. */
        void show(std::size_t whichPlate, std::size_t upTo);

        /** @brief Draws these models of the plate, and no other. */
        void showOnly(application::service::ChosenModels models);

        /** @brief Whether the outline of the bed is drawn: for a view that has nothing under the models. */
        void showBed(bool shown);

        [[nodiscard]] const std::shared_ptr<const SlicedPrint>& print() const noexcept
        {
            return print_;
        }

        [[nodiscard]] std::size_t plate() const noexcept
        {
            return plate_;
        }

        [[nodiscard]] std::size_t layer() const noexcept
        {
            return layer_;
        }

        [[nodiscard]] const application::service::ChosenModels& models() const noexcept
        {
            return models_;
        }

        /** @brief Around all that is printed on that plate, in the scene; of the models shown only. */
        [[nodiscard]] application::service::Box3 bounds() const;

      private:
        void               display(const occ::handle<AIS_InteractiveObject>& object) const;
        void               remove(occ::handle<LinesOfPlastic>& object) const;
        void               removePlate();
        void               drawTop();
        [[nodiscard]] bool isShown(std::size_t model) const;

        occ::handle<AIS_InteractiveContext>      context_;
        std::shared_ptr<const SlicedPrint>       print_;
        std::size_t                              plate_ = 0;
        std::size_t                              layer_ = 0;
        application::service::ChosenModels       models_;
        std::vector<occ::handle<LinesOfPlastic>> all_; // of the plate, as in SlicedPlate::looks
        occ::handle<LinesOfPlastic>              top_; // the layer shown, unless it is the last one
        occ::handle<AIS_InteractiveObject>       bed_;
        occ::handle<Graphic3d_ClipPlane>         above_ = new Graphic3d_ClipPlane();
    };
} // namespace ui::framework::occt
