#pragma once

#include "application/service/scene_geometry.hpp"
#include "application/service/scene_service.hpp"
#include "geometry/occt/shape.hpp"
#include "geometry/section/loads.hpp"
#include "geometry/section/placement.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace application::service
{
    using geometry::section::Force;
    using geometry::section::Loads;

    /** @brief A point of a model's surface, in the scene. */
    struct SurfacePoint
    {
        Vec3 at;
        Vec3 normal; // unit vector, outwards
    };

    /** @brief Which way a force goes: along the scene's axes, or the surface it is put on. */
    enum class ForceDirection : std::uint8_t
    {
        Down,
        Up,
        Into,
        OutOf,
        Left,  // -X
        Right, // +X
        Front, // -Y
        Back,  // +Y
    };

    inline constexpr std::array kForceDirections{ForceDirection::Down, ForceDirection::Up, ForceDirection::Into, ForceDirection::OutOf,
                                                 ForceDirection::Left, ForceDirection::Right, ForceDirection::Front, ForceDirection::Back};

    /** @brief What a click on a model puts there, besides selecting it. */
    enum class LoadTool : std::uint8_t
    {
        None,
        Force,
        Hold, // a point that can't move
    };

    /** @brief That direction as a unit vector, in the scene. */
    [[nodiscard]] Vec3 vectorOf(ForceDirection direction, const Vec3& normal);

    /** @brief An arrow to draw, from a point on. */
    [[nodiscard]] Shape arrow(const Vec3& from, const Vec3& way, double length);

    /** @brief Loads placed in the scene, as a model has them: in its own coordinates. */
    [[nodiscard]] Loads toModel(const Loads& loads, const Transform& placement);

    /**
     * @brief The forces put on the models of a scene, and the points that hold
     * them (see docs/SECTIONING.md). They stick to their model: they move and
     * turn with it. Kept for models that are gone, which undoing may bring back.
     */
    class ModelLoads // NOLINT(bugprone-exception-escape): only Microsoft's std::map may throw when it is moved
    {
      public:
        /** @brief One of them, as a list shows it. */
        struct Row
        {
            ModelId     model = 0;
            std::string name;           // the model's
            bool        isForce = true; // else a point that holds the model
            std::size_t index   = 0;    // among those of its kind on that model
            double      newtons = 0.0;
            Vec3        direction; // unit vector, in the scene

            std::optional<ForceDirection> way = std::nullopt; // that direction, if it is one of these

            friend bool operator==(const Row&, const Row&) = default;
        };

        /** @param way What `newtons` was made from: on a flat top, down is also into the surface. */
        void addForce(const SceneService& scene, ModelId model, const SurfacePoint& where, const Vec3& newtons, std::optional<ForceDirection> way = std::nullopt);
        void addHold(const SceneService& scene, ModelId model, const Vec3& at);
        /** @brief Changes how strong a force is; does nothing to a point that holds. */
        void setNewtons(const Row& row, double newtons);
        /** @brief Changes a force; without a direction, it keeps its own. Does nothing to a point that holds. */
        void edit(const SceneService& scene, const Row& row, std::optional<ForceDirection> way, double newtons);
        /** @brief Puts one elsewhere on its model. What goes into the surface, or out of it, does so there too. */
        void move(const SceneService& scene, const Row& row, const SurfacePoint& where);
        void remove(const Row& row);
        /** @brief Gives a model those of another. */
        void copy(ModelId from, ModelId to);
        /** @brief Gives a model, placed there, those of the models it replaces, where each of them was. */
        void merge(const std::vector<SceneService::Model>& replaced, ModelId to, const Transform& where);

        /** @brief The parts a model was split into, and which of them has each of its forces and holds. */
        struct Parts
        {
            std::vector<ModelId>     models;
            std::vector<Placement>   places; // in the model's own axes
            std::vector<std::size_t> forces; // as indices of these
            std::vector<std::size_t> holds;
        };

        /**
         * @brief Gives the parts of a model its loads, where each was. The model
         * keeps its own, for when the split is undone. Nothing if they were
         * changed since it was told which part has which.
         */
        void share(ModelId from, const Parts& parts);

        /**
         * @brief Where models are drawn, for those that are elsewhere than the
         * scene has them: loads are then put, and their directions told, as
         * they are seen.
         */
        void setShownAt(std::function<std::optional<Transform>(ModelId)> shownAt);

        /** @brief Keeps those of a model where they are on it, once its points were moved there. Forces stay as strong, and go the same way. */
        void stretch(ModelId model, const Linear& how);
        /** @brief Takes those of another scene whose models come to this one with their ids. */
        void adopt(const ModelLoads& other);

        /** @brief Those of a model, in its own coordinates; its weight is not counted. */
        [[nodiscard]] Loads of(ModelId model) const;

        /** @brief Those of these models, forces first. */
        [[nodiscard]] std::vector<Row> rows(const SceneService& scene, const std::vector<ModelId>& models) const;

        /** @brief What to draw on a model, in its own coordinates; null shapes for what it has none of. */
        struct Marks
        {
            Shape forces; // an arrow each: to the point it pushes, or from the one it pulls
            Shape holds;  // a ball each
        };

        /** @param size How long arrows are, mm. */
        [[nodiscard]] Marks marks(ModelId model, double size) const;

      private:
        // What a force is put on.
        struct Spot
        {
            Vec3                          normal; // of the surface, outwards
            std::optional<ForceDirection> way;    // as it was asked for: the model may have turned since
        };

        // Those of one model, in its own coordinates.
        struct Placed
        {
            Loads             loads;
            std::vector<Spot> spots; // for each force
        };

        // Which way a force goes now, if it is one of those there are.
        [[nodiscard]] static std::optional<ForceDirection> wayOf(const Force& force, const Spot& spot, const geometry::section::Rotation& turn);

        [[nodiscard]] Placement placementOf(const SceneService& scene, ModelId id) const;

        std::map<ModelId, Placed>                        placed_;
        std::function<std::optional<Transform>(ModelId)> shownAt_;
    };
} // namespace application::service
