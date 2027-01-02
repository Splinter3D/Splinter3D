#include "model_loads.hpp"

#include "geometry/section/mesh.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <iterator>
#include <numbers>
#include <span>
#include <string>
#include <utility>

namespace application::service
{
    namespace
    {
        namespace section = geometry::section;

        Vec3 toModel(const section::Placement& placement, const Vec3& point)
        {
            return section::inverse(placement.rotation) * (point - placement.move);
        }

        // Adds a profile (distance to the axis, height along it) turned around an axis: from a point on it to another.
        void addTurned(section::Mesh& mesh, const Vec3& foot, const Vec3& axis, std::span<const section::Vec2> profile)
        {
            constexpr std::uint32_t kSides = 20;
            const auto              basis  = section::Basis::around(axis);
            const auto              first  = static_cast<std::uint32_t>(mesh.vertices.size());
            for (const auto& p : profile)
                for (std::uint32_t side = 0; side < kSides; ++side)
                {
                    const double angle = 2.0 * std::numbers::pi * static_cast<double>(side) / static_cast<double>(kSides);
                    mesh.vertices.push_back(foot + basis.n * p.y + (basis.u * std::cos(angle) + basis.v * std::sin(angle)) * p.x);
                }
            for (std::uint32_t ring = 0; ring + 1 < profile.size(); ++ring)
                for (std::uint32_t side = 0; side < kSides; ++side)
                {
                    const std::uint32_t a = first + ring * kSides + side;
                    const std::uint32_t b = first + ring * kSides + (side + 1) % kSides;
                    mesh.triangles.push_back({{a, b, b + kSides}});
                    mesh.triangles.push_back({{a, b + kSides, a + kSides}});
                }
        }

        void addArrow(section::Mesh& mesh, const Vec3& from, const Vec3& way, double size)
        {
            const std::array<section::Vec2, 5> outline{
                {{0.0, 0.0}, {0.03 * size, 0.0}, {0.03 * size, 0.7 * size}, {0.09 * size, 0.7 * size}, {0.0, size}}};
            addTurned(mesh, from, way, outline);
        }

        Shape shapeOf(section::Mesh mesh)
        {
            if (mesh.triangles.empty())
                return {};
            section::weld(mesh, 1e-6); // the ends are points
            return section::toShape(mesh);
        }
    } // namespace

    Vec3 vectorOf(ForceDirection direction, const Vec3& normal)
    {
        switch (direction)
        {
            case ForceDirection::Up:
                return {0.0, 0.0, 1.0};
            case ForceDirection::Into:
                return -normal;
            case ForceDirection::OutOf:
                return normal;
            case ForceDirection::Left:
                return {-1.0, 0.0, 0.0};
            case ForceDirection::Right:
                return {1.0, 0.0, 0.0};
            case ForceDirection::Front:
                return {0.0, -1.0, 0.0};
            case ForceDirection::Back:
                return {0.0, 1.0, 0.0};
            case ForceDirection::Down:
            default:
                return {0.0, 0.0, -1.0};
        }
    }

    Shape arrow(const Vec3& from, const Vec3& way, double length)
    {
        section::Mesh mesh;
        addArrow(mesh, from, section::normalized(way), length);
        return shapeOf(std::move(mesh));
    }

    Loads toModel(const Loads& loads, const Transform& placement)
    {
        const auto place = section::fromTransform(placement);
        return section::relocated(loads, [&](const Vec3& point) { return toModel(place, point); }, section::inverse(place.rotation));
    }

    Placement ModelLoads::placementOf(const SceneService& scene, ModelId id) const
    {
        if (const auto shown = shownAt_ ? shownAt_(id) : std::nullopt)
            return section::fromTransform(*shown);
        const auto* model = scene.find(id);
        return model != nullptr ? section::fromTransform(model->transform) : Placement{};
    }

    void ModelLoads::setShownAt(std::function<std::optional<Transform>(ModelId)> shownAt)
    {
        shownAt_ = std::move(shownAt);
    }

    void ModelLoads::addForce(const SceneService& scene, ModelId model, const SurfacePoint& where, const Vec3& newtons, std::optional<ForceDirection> way)
    {
        const auto placement = placementOf(scene, model);
        const auto back      = section::inverse(placement.rotation);
        auto&      placed    = placed_[model];
        placed.loads.forces.push_back({toModel(placement, where.at), back * newtons});
        placed.spots.push_back({back * where.normal, way});
    }

    void ModelLoads::addHold(const SceneService& scene, ModelId model, const Vec3& at)
    {
        placed_[model].loads.held.push_back(toModel(placementOf(scene, model), at));
    }

    void ModelLoads::setNewtons(const Row& row, double newtons)
    {
        const auto placed = placed_.find(row.model);
        if (placed == placed_.end() || !row.isForce || row.index >= placed->second.loads.forces.size())
            return;
        auto& force   = placed->second.loads.forces[row.index];
        force.newtons = section::normalized(force.newtons) * newtons;
    }

    void ModelLoads::edit(const SceneService& scene, const Row& row, std::optional<ForceDirection> way, double newtons)
    {
        const auto placed = placed_.find(row.model);
        if (placed == placed_.end() || !row.isForce || row.index >= placed->second.loads.forces.size())
            return;
        if (way)
        {
            const auto turn                                = placementOf(scene, row.model).rotation;
            auto&      spot                                = placed->second.spots[row.index];
            spot.way                                       = way;
            placed->second.loads.forces[row.index].newtons = section::inverse(turn) * vectorOf(*way, turn * spot.normal);
        }
        setNewtons(row, newtons);
    }

    void ModelLoads::move(const SceneService& scene, const Row& row, const SurfacePoint& where)
    {
        const auto placed = placed_.find(row.model);
        if (placed == placed_.end())
            return;
        auto& [loads, spots] = placed->second;
        const auto placement = placementOf(scene, row.model);
        const Vec3 at        = toModel(placement, where.at);
        if (!row.isForce)
        {
            if (row.index < loads.held.size())
                loads.held[row.index] = at;
            return;
        }
        if (row.index >= loads.forces.size())
            return;
        auto&      force  = loads.forces[row.index];
        auto&      spot   = spots[row.index];
        const auto way    = wayOf(force, spot, placement.rotation);
        const Vec3 normal = section::inverse(placement.rotation) * where.normal;
        if (way == ForceDirection::Into || way == ForceDirection::OutOf)
            force.newtons = vectorOf(*way, normal) * length(force.newtons);
        force.at = at;
        spot     = {normal, way};
    }

    std::optional<ForceDirection> ModelLoads::wayOf(const Force& force, const Spot& spot, const section::Rotation& turn)
    {
        constexpr double kSame  = 1e-4;
        const Vec3       along  = turn * section::normalized(force.newtons);
        const Vec3       normal = turn * spot.normal;
        const auto       goes   = [&](ForceDirection way) { return length(vectorOf(way, normal) - along) < kSame; };
        if (spot.way && goes(*spot.way))
            return spot.way;
        const std::span all(kForceDirections); // an array's iterators are pointers, or not, as the compiler likes
        const auto      found = std::ranges::find_if(all, goes);
        return found != all.end() ? std::optional(*found) : std::nullopt;
    }

    void ModelLoads::remove(const Row& row)
    {
        const auto placed = placed_.find(row.model);
        if (placed == placed_.end())
            return;
        auto& [loads, spots] = placed->second;
        const auto at        = static_cast<std::ptrdiff_t>(row.index);
        if (row.isForce && row.index < loads.forces.size())
        {
            loads.forces.erase(loads.forces.begin() + at);
            spots.erase(spots.begin() + at);
        }
        else if (!row.isForce && row.index < loads.held.size())
            loads.held.erase(loads.held.begin() + at);
        if (loads.forces.empty() && loads.held.empty())
            placed_.erase(placed);
    }

    void ModelLoads::copy(ModelId from, ModelId to)
    {
        if (const auto placed = placed_.find(from); placed != placed_.end() && from != to)
            placed_[to] = placed->second;
    }

    void ModelLoads::merge(const std::vector<SceneService::Model>& replaced, ModelId to, const Transform& where)
    {
        const auto target = section::fromTransform(where);
        const auto back   = section::inverse(target.rotation);
        Placed     all;
        for (const auto& model : replaced)
        {
            const auto placed = placed_.find(model.id);
            if (placed == placed_.end())
                continue;
            const auto placement       = section::fromTransform(model.transform);
            const auto& [loads, spots] = placed->second;
            for (const auto& force : loads.forces)
                all.loads.forces.push_back({toModel(target, placement(force.at)), back * (placement.rotation * force.newtons)});
            for (const Vec3& point : loads.held)
                all.loads.held.push_back(toModel(target, placement(point)));
            for (const auto& spot : spots)
                all.spots.push_back({back * (placement.rotation * spot.normal), spot.way});
        }
        if (!all.loads.forces.empty() || !all.loads.held.empty())
            placed_[to] = std::move(all);
    }

    void ModelLoads::share(ModelId from, const Parts& parts)
    {
        const auto placed = placed_.find(from);
        if (placed == placed_.end() || placed->second.loads.forces.size() != parts.forces.size() || placed->second.loads.held.size() != parts.holds.size())
            return;
        const auto& [loads, spots] = placed->second;
        std::map<ModelId, Placed> shared;
        for (std::size_t i = 0; i < parts.forces.size(); ++i)
        {
            const auto& place = parts.places.at(parts.forces[i]);
            const auto  back  = section::inverse(place.rotation);
            auto&       to    = shared[parts.models.at(parts.forces[i])];
            to.loads.forces.push_back({toModel(place, loads.forces[i].at), back * loads.forces[i].newtons});
            to.spots.push_back({back * spots[i].normal, spots[i].way});
        }
        for (std::size_t i = 0; i < parts.holds.size(); ++i)
            shared[parts.models.at(parts.holds[i])].loads.held.push_back(toModel(parts.places.at(parts.holds[i]), loads.held[i]));
        for (auto& [model, its] : shared)
            placed_[model] = std::move(its);
    }

    void ModelLoads::stretch(ModelId model, const Linear& how)
    {
        const auto placed = placed_.find(model);
        if (placed == placed_.end())
            return;
        // A surface leans the other way than what is stretched along it.
        const auto back       = how.inverse();
        const auto& [x, y, z] = back.rows;
        for (auto& spot : placed->second.spots)
            spot.normal = section::normalized(x * spot.normal.x + y * spot.normal.y + z * spot.normal.z);
        placed->second.loads = section::relocated(std::move(placed->second.loads), [&](const Vec3& point) { return how * point; }, section::Rotation{});
    }

    void ModelLoads::adopt(const ModelLoads& other)
    {
        placed_.insert(other.placed_.begin(), other.placed_.end());
    }

    Loads ModelLoads::of(ModelId model) const
    {
        const auto placed = placed_.find(model);
        return placed == placed_.end() ? Loads{} : placed->second.loads;
    }

    std::vector<ModelLoads::Row> ModelLoads::rows(const SceneService& scene, const std::vector<ModelId>& models) const
    {
        std::vector<Row> rows;
        std::vector<Row> holds;
        for (const auto model : models)
        {
            const auto placed = placed_.find(model);
            if (placed == placed_.end())
                continue;
            const auto& [loads, spots] = placed->second;
            const auto* found          = scene.find(model);
            const auto  name           = found != nullptr ? found->name : std::string();
            const auto& rotation       = placementOf(scene, model).rotation;
            for (std::size_t i = 0; i < loads.forces.size(); ++i)
            {
                const Vec3& newtons = loads.forces[i].newtons;
                rows.push_back({model, name, true, i, length(newtons), rotation * section::normalized(newtons), wayOf(loads.forces[i], spots[i], rotation)});
            }
            for (std::size_t i = 0; i < loads.held.size(); ++i)
                holds.push_back({model, name, false, i, 0.0, {}});
        }
        std::ranges::move(holds, std::back_inserter(rows));
        return rows;
    }

    ModelLoads::Marks ModelLoads::marks(ModelId model, double size) const
    {
        const auto placed = placed_.find(model);
        if (placed == placed_.end())
            return {};
        const auto& [loads, spots] = placed->second;
        std::vector<section::Vec2> ball;
        constexpr int              kSteps = 10;
        for (int i = 0; i <= kSteps; ++i)
        {
            const double angle = std::numbers::pi * static_cast<double>(i) / static_cast<double>(kSteps);
            ball.push_back({0.06 * size * std::sin(angle), -0.06 * size * std::cos(angle)});
        }

        section::Mesh forces;
        for (std::size_t i = 0; i < loads.forces.size(); ++i)
        {
            const Vec3 way   = section::normalized(loads.forces[i].newtons);
            const bool pulls = dot(way, spots[i].normal) > 0.0;
            addArrow(forces, pulls ? loads.forces[i].at : loads.forces[i].at - way * size, way, size);
        }
        section::Mesh holds;
        for (const Vec3& point : loads.held)
            addTurned(holds, point, {0.0, 0.0, 1.0}, ball);
        return {shapeOf(std::move(forces)), shapeOf(std::move(holds))};
    }
} // namespace application::service
