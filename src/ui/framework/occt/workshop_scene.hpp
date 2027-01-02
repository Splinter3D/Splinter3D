#pragma once

#include "application/service/scene_service.hpp"
#include "application/service/workshop.hpp"

#include <AIS_InteractiveContext.hxx>
#include <AIS_InteractiveObject.hxx>
#include <V3d_View.hxx>
#include <array>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <vector>

namespace ui::framework::occt
{
    /**
     * @brief The workshop around the models, in an OCCT view: which one, where
     * the models stand in it, and the shadow they cast.
     *
     * Drawn first, in a layer of its own, so that models are never hidden by
     * it. Takes no part in framing the view, nor in what the mouse finds. The
     * models stay where they are: the room goes around them.
     */
    class WorkshopScene
    {
      public:
        /** @brief A model that is shown. */
        struct Model
        {
            application::service::ModelId   id = 0;
            application::service::Shape     shape;
            application::service::Transform transform;
        };

        WorkshopScene(occ::handle<AIS_InteractiveContext> context, occ::handle<V3d_View> view);

        /** @brief How background work hands its result to the UI thread, and what is told once the workshop changed. */
        void setRunOnUi(std::function<void(std::function<void()>)> runOnUi, std::function<void()> onChanged);

        void turn(bool on);

        [[nodiscard]] bool isOn() const noexcept
        {
            return isOn_;
        }

        /** @brief The printer whose plate models are shown on, and whether it is evening. */
        void setUp(const application::service::BuildVolume& printer, bool isEvening);

        /**
         * @brief To be called before the view is drawn: fits the workshop to
         * the models, leaves out what would hide them from there, and sets
         * how near and far it is drawn.
         *
         * Costs nothing when nothing changed. A workshop of another kind, and
         * what is to be known of large models, take a moment in the
         * background; what was there stays until then.
         *
         * @param isMoving The user is dragging a model: the room stays still.
         */
        void prepare(const std::vector<Model>& models, bool isMoving);

        /** @brief Room for models that move on their own. */
        struct Stage
        {
            application::service::Box3 all;     // they stay within
            application::service::Box3 resting; // what of it stands on the support, at some time
        };

        /**
         * @brief The same as prepare() while models move on their own: the
         * room is that which suits the stage, all along.
         *
         * @param standing What casts a shadow now; if that is not known yet, the last one stays.
         */
        void prepareStage(const Stage& stage, const std::optional<std::vector<application::service::Standing>>& standing);

        /** @brief What is shown, if anything is yet. */
        [[nodiscard]] const application::service::Workshop* workshop() const noexcept
        {
            return workshop_.get();
        }

        /** @brief Where the middle of the support is, in the scene. */
        [[nodiscard]] const application::service::Vec3& seat() const noexcept
        {
            return seat_;
        }

        /** @brief Whether every model is known, and the workshop that suits them shown. */
        [[nodiscard]] bool isSettled() const;

      private:
        using Workshops = std::vector<std::shared_ptr<const application::service::Workshop>>;

        // What a model covers of the ground, for as long as it is the same mesh turned the same way.
        struct Foot
        {
            const void*                                            mesh = nullptr;
            std::array<double, 3>                                  turned{};
            std::shared_ptr<const application::service::Footprint> print; // of those, or of what it was before
            bool                                                   isKnown = false;
            std::uint64_t                                          request = 0; // what works it out, if something does
        };

        struct Stood
        {
            application::service::ModelId id   = 0;
            const void*                   mesh = nullptr;
            std::array<double, 6>         at{};

            friend bool operator==(const Stood&, const Stood&) = default;
        };

        void               follow(const std::vector<Model>& models, bool isMoving);
        void               suit(const application::service::Box3& standing);
        void               updateFeet(const std::vector<Model>& models, bool isMoving);
        void               want(const application::service::WorkshopPlan& plan);
        void               show(std::shared_ptr<const application::service::Workshop> workshop);
        void               moveTo(const application::service::Vec3& seat);
        void               castShadow(const std::vector<application::service::Standing>& standing, const application::service::Box3& within = {});
        void               display(const occ::handle<AIS_InteractiveObject>& object) const;
        void               clear();
        void               arrange() const;
        [[nodiscard]] bool isKnown(const std::vector<Model>& models) const;

        occ::handle<AIS_InteractiveContext>        context_;
        occ::handle<V3d_View>                      view_;
        std::function<void(std::function<void()>)> runOnUi_;
        std::function<void()>                      onChanged_;
        Graphic3d_ZLayerId                         layer_ = Graphic3d_ZLayerId_Default;
        bool                                       isOn_  = false;
        application::service::BuildVolume          printer_;
        bool                                       isEvening_ = false;

        Workshops                                             built_; // the last ones, the latest first
        std::optional<application::service::WorkshopPlan>     wanted_;
        std::shared_ptr<const application::service::Workshop> workshop_; // shown
        std::vector<occ::handle<AIS_InteractiveObject>>       pieces_;   // of it, in order
        occ::handle<AIS_InteractiveObject>                    shadow_;
        application::service::Vec3                            seat_;
        application::service::Box3                            box_;      // around the models
        application::service::Box3                            standing_; // around those that stand on the support: the same, but on a stage
        std::vector<application::service::Standing>           cast_;     // what the shadow is that of, in the scene
        application::service::Vec3                            castFrom_; // where the seat was then

        std::map<application::service::ModelId, Foot> feet_;
        std::vector<Stood>                            stood_;             // the models as they were when last followed
        bool                                          areNew_    = false; // others than those the room was put around
        bool                                          isStale_   = true;  // something else changed since
        bool                                          isOnStage_ = false; // see prepareStage()
        std::uint64_t                                 requests_  = 0;
    };
} // namespace ui::framework::occt
