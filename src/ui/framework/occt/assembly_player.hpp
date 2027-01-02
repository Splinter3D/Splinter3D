#pragma once

#include "application/service/assembly_show.hpp"
#include "application/service/paint.hpp"
#include "application/service/workshop.hpp"
#include "ui/framework/occt/mesh_presentation.hpp"

#include <AIS_InteractiveContext.hxx>
#include <functional>
#include <memory>
#include <optional>
#include <set>
#include <vector>

namespace ui::framework::occt
{
    /**
     * @brief Split models going back together over where their parts lie, in
     * an OCCT view: where each part is drawn, the dowels and magnets on their
     * own, and the shadow all that casts.
     *
     * The scene knows nothing of it: parts are only drawn elsewhere, for as
     * long as this is there.
     */
    class AssemblyPlayer
    {
      public:
        using ModelId = application::service::ModelId;
        using Model   = application::service::Turned;

        AssemblyPlayer(occ::handle<AIS_InteractiveContext> context, application::service::AssemblyShow show);
        ~AssemblyPlayer(); ///< The dowels and magnets go with it.
        AssemblyPlayer(const AssemblyPlayer&)            = delete;
        AssemblyPlayer& operator=(const AssemblyPlayer&) = delete;
        AssemblyPlayer(AssemblyPlayer&&)                 = delete;
        AssemblyPlayer& operator=(AssemblyPlayer&&)      = delete;

        [[nodiscard]] application::service::AssemblyShow&       show() noexcept;
        [[nodiscard]] const application::service::AssemblyShow& show() const noexcept;

        /** @brief Whether a model is not to be drawn: its dowels are, one by one. */
        [[nodiscard]] bool replaces(ModelId model) const;
        /** @brief What a part is drawn in; nothing if it is none. */
        [[nodiscard]] std::optional<application::service::Rgb> colourOf(ModelId model) const;
        /** @brief Every part, where it is now. */
        [[nodiscard]] std::vector<std::pair<ModelId, application::service::Transform>> places() const;
        /** @brief Where one of them is now; nothing for what is no part. */
        [[nodiscard]] std::optional<application::service::Transform> placeOf(ModelId model) const;
        /** @brief Draws the dowels and the magnets where they are now, with the next drawing. */
        void placeLoose();

        /** @brief What holds all of it, from the first moment to the last, and what of that rests on the ground. */
        [[nodiscard]] application::service::Box3 bounds() const;
        [[nodiscard]] application::service::Box3 restingBounds() const;

        /**
         * @brief Works out what it takes to draw the shadows, in the background.
         *
         * @param shapeOf A part's shape.
         * @param others The models it is not about, which cast theirs too.
         * @param runOnUi How the result is handed to the UI thread; null: it is waited for.
         * @param onKnown Told then, unless this is gone by then.
         */
        void learnShadows(const std::function<application::service::Shape(ModelId)>& shapeOf, const std::vector<Model>& others,
                          const std::function<void(std::function<void()>)>& runOnUi, std::function<void()> onKnown);
        /** @brief What casts a shadow now; nothing until that is known. Parts for which isShown is false cast none. */
        [[nodiscard]] std::optional<std::vector<application::service::Standing>> standing(const std::function<bool(ModelId)>& isShown) const;

      private:
        // Turned as it lies, and as it is in the model.
        struct Feet
        {
            application::service::Rotation                         lying;
            application::service::Rotation                         whole;
            std::shared_ptr<const application::service::Footprint> lyingPrint;
            std::shared_ptr<const application::service::Footprint> wholePrint;
        };

        struct Ground
        {
            std::vector<std::vector<Feet>>               parts;  // of each model
            std::vector<application::service::Footprint> prints; // of the dowels as they lie, then of the others
            std::vector<application::service::Vec3>      moves;  // of those
        };

        struct Piece
        {
            std::size_t                   model = 0;
            std::size_t                   loose = 0;
            occ::handle<MeshPresentation> drawn;
            bool                          isShown = false;
        };

        occ::handle<AIS_InteractiveContext> context_;
        application::service::AssemblyShow  show_;
        std::vector<Piece>                  pieces_;
        std::set<ModelId>                   replaced_;
        std::shared_ptr<Ground>             ground_; // null until it is known
        std::shared_ptr<int>                alive_ = std::make_shared<int>(0);
    };
} // namespace ui::framework::occt
