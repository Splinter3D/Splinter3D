#pragma once

#include "application/service/paint.hpp"
#include "application/service/scene_geometry.hpp"
#include "application/service/scene_service.hpp"
#include "scene_editor.hpp"
#include "task.hpp"

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <vector>

namespace application::tasks
{
    /// The Dispatcher operation models are painted under.
    inline constexpr const char* kPaintOperation = "model.paint";

    /**
     * @brief "Paint <model>": gives what a brush went over a colour, or takes
     * its paint off. Changes nothing if the model is not as it was when the
     * stroke started.
     */
    [[nodiscard]] Task strokeTask(const service::SceneService& scene, SceneEditor& editor, service::ModelId id, std::shared_ptr<const service::Stroke> stroke,
                                  const std::optional<service::Rgb>& colour);

    /**
     * @brief "Paint <model>": gives a colour to all that is around one of its
     * triangles, up to the edges, or to the whole model (without one); or
     * takes the paint off.
     */
    [[nodiscard]] Task fillTask(const service::SceneService& scene, SceneEditor& editor, service::ModelId id, std::optional<std::uint32_t> triangle,
                                const std::optional<service::Rgb>& colour);

    /**
     * @brief Finds what colour the triangles of a mesh made from painted
     * models have: that of the one they lie on.
     */
    class PaintTransfer
    {
      public:
        /** @brief A model the mesh is made from, painted or not, placed as it is now. */
        void add(const service::SceneService::Model& model);

        /** @brief Whether none of them has any paint: no need for the rest. */
        [[nodiscard]] bool isBlank() const noexcept;

        /** @brief What onto() needs, and takes a while. */
        void prepare(const geometry::occt::ParallelFor& parallelFor);

        /**
         * @brief The colours of `count` triangles; null if none has any.
         *
         * @param spot Where each is in the scene, and which way it faces; an
         * empty normal for those that are on none of the models (joints).
         */
        [[nodiscard]] std::shared_ptr<const service::Paint> onto(std::size_t count, const std::function<geometry::paint::Spot(std::size_t)>& spot,
                                                                 const geometry::occt::ParallelFor& parallelFor) const;

      private:
        struct Source
        {
            geometry::occt::Shape                         shape;
            std::shared_ptr<const service::MeshPickIndex> index; // from prepare()
            geometry::section::Placement                  placement;
            std::shared_ptr<const service::Paint>         paint;
        };

        std::vector<Source>         sources_; // those with paint
        std::optional<service::Rgb> rest_;    // what nothing was on before: all of them are painted all over
        bool                        isAll_ = true;
    };
} // namespace application::tasks
