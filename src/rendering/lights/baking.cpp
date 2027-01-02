#include "baking.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <numbers>
#include <numeric>
#include <ranges>
#include <unordered_map>
#include <utility>

namespace rendering::lights
{
    using geometry::section::normalized;
    using scene::Finish;
    using scene::kNoSolid;
    using scene::Piece;
    using scene::Solid;
    using scene::Vertex;

    namespace
    {
        constexpr std::uint32_t kLeaf       = 3;    // solids in a group that is not split further
        constexpr int           kLampSide   = 5;    // a lamp is seen as that many points along each side
        constexpr int           kDirections = 48;   // looked at from each corner, for what the room sends back
        constexpr double        kLift       = 1.0;  // mm: how far from a surface its light is worked out
        constexpr double        kAgain      = 0.55; // of what the room gets, comes back a third time and on
        constexpr std::size_t   kBlock      = 256;  // corners a thread takes at once

        Vec3 times(const Vec3& a, const Vec3& b)
        {
            return {a.x * b.x, a.y * b.y, a.z * b.z};
        }

        double fraction(double value)
        {
            return value - std::floor(value);
        }

        // Whether a ray meets a box before `reach`.
        bool meets(const Box3& box, const Vec3& from, const Vec3& inverse, double reach)
        {
            // Written out: nearly all of the work is done here.
            const double x1 = (box.min.x - from.x) * inverse.x;
            const double x2 = (box.max.x - from.x) * inverse.x;
            const double y1 = (box.min.y - from.y) * inverse.y;
            const double y2 = (box.max.y - from.y) * inverse.y;
            const double z1 = (box.min.z - from.z) * inverse.z;
            const double z2 = (box.max.z - from.z) * inverse.z;
            // In pairs, for the processor to do two at once.
            const double enterXY = std::max(std::min(x1, x2), std::min(y1, y2));
            const double enterZ  = std::max(std::min(z1, z2), 0.0);
            const double leaveXY = std::min(std::max(x1, x2), std::max(y1, y2));
            const double leaveZ  = std::min(std::max(z1, z2), reach);
            return std::max(enterXY, enterZ) <= std::min(leaveXY, leaveZ);
        }

        // One over each, never infinite: 0 times infinity would not be a number.
        Vec3 inverseOf(const Vec3& v)
        {
            const auto inverse = [](double value) { return 1.0 / (std::abs(value) < 1e-12 ? 1e-12 : value); };
            return {inverse(v.x), inverse(v.y), inverse(v.z)};
        }

        // Evenly spread over the half of a sphere around +Z, more of them near it: as light counts.
        const std::array<Vec3, kDirections>& directions()
        {
            static const auto spread = [] {
                std::array<Vec3, kDirections> all{};
                for (int i = 0; i < kDirections; ++i)
                {
                    const double share                  = (i + 0.5) / kDirections;
                    const double radius                 = std::sqrt(share);
                    const double angle                  = i * 2.399963229728653; // the golden angle
                    all.at(static_cast<std::size_t>(i)) = {radius * std::cos(angle), radius * std::sin(angle), std::sqrt(1.0 - share)};
                }
                return all;
            }();
            return spread;
        }

        // Works out the light at points of a room.
        class Light
        {
          public:
            Light(const Solids& solids, const Setting& setting)
                : solids_(&solids)
                , setting_(&setting)
            { }

            // Straight from every lamp, over pi: what a white surface sends back.
            [[nodiscard]] Vec3 straight(const Vec3& point, const Vec3& normal) const
            {
                return std::accumulate(setting_->lamps.begin(), setting_->lamps.end(), Vec3{}, [&](const Vec3& sum, const Lamp& lamp) { return sum + lamp.brightness * given(lamp, point, normal); });
            }

            // How much of the sun gets to a point, whatever the frames of the windows stop: 0 or 1.
            [[nodiscard]] double sun(const Vec3& point) const
            {
                const Vec3& towards = setting_->sun.towards;
                if (setting_->sun.brightness == Vec3{} || towards.x >= 0.0)
                    return 0.0;
                const Shell& shell = setting_->shell;
                const double reach = (shell.box.min.x - point.x) / towards.x;
                const double y     = point.y + towards.y * reach - shell.windows.first;
                const double z     = point.z + towards.z * reach;
                if (reach <= 0.0 || z < shell.windows.bottom || z > shell.windows.top || y < 0.0 || y > shell.windows.pitch * shell.windows.count || std::fmod(y, shell.windows.pitch) > shell.windows.width)
                    return 0.0;
                return solids_->isBlocked(point, towards, reach) ? 0.0 : 1.0;
            }

            // What the room sends back, seen in every direction. `ambient`: what its surfaces get that way themselves.
            [[nodiscard]] Vec3 around(const Vec3& point, const Vec3& normal, const Vec3& ambient) const
            {
                const Vec3 side  = normalized(std::abs(normal.z) < 0.9 ? cross(normal, {0.0, 0.0, 1.0}) : cross(normal, {1.0, 0.0, 0.0}));
                const Vec3 other = cross(normal, side);
                Vec3       sum;
                for (std::size_t i = 0; i < directions().size(); ++i)
                {
                    const Vec3& way = directions().at(i);
                    sum             = sum + seen(point, side * way.x + other * way.y + normal * way.z, i, ambient);
                }
                return sum * (1.0 / kDirections);
            }

          private:
            // One point of a lamp, as seen from another.
            struct Shine
            {
                Vec3   towards;
                double reach = 0.0;
                double share = 0.0; // of its brightness that gets there if nothing is in between, were all of it there
            };

            static Shine shineOf(const Lamp& lamp, double u, double v, const Vec3& point, const Vec3& normal)
            {
                const Vec3   offset  = lamp.corner + lamp.u * u + lamp.v * v - point;
                const double squared = dot(offset, offset);
                const double reach   = std::sqrt(squared);
                const Vec3   towards = offset * (1.0 / reach);
                const double facing  = dot(towards, normal);
                const double area    = -dot(towards, cross(lamp.u, lamp.v)); // as seen from there
                // No more than what a lamp all around would give: it may be closer than it is large.
                return {towards, reach, facing > 0.0 && area > 0.0 ? std::min(facing * area / (squared * std::numbers::pi), 1.0) : 0.0};
            }

            [[nodiscard]] bool isSeen(const Shine& shine, const Vec3& point) const
            {
                return !solids_->isBlocked(point, shine.towards, shine.reach - kLift);
            }

            // How much of a lamp's brightness gets to a point.
            [[nodiscard]] double given(const Lamp& lamp, const Vec3& point, const Vec3& normal) const
            {
                constexpr std::size_t      kPoints = static_cast<std::size_t>(kLampSide) * kLampSide;
                std::array<Shine, kPoints> shines;
                double                     all = 0.0;
                for (std::size_t i = 0; i < kPoints; ++i)
                {
                    const std::size_t across = i / kLampSide;
                    const std::size_t up     = i % kLampSide;
                    shines.at(i)             = shineOf(lamp, (static_cast<double>(across) + 0.5) / kLampSide, (static_cast<double>(up) + 0.5) / kLampSide, point, normal);
                    all += shines.at(i).share;
                }
                if (all <= 0.0)
                    return 0.0;
                // Its corners and its middle tell whether something may be in between at all.
                constexpr std::array<std::size_t, 5> kProbes{0, kLampSide - 1, kPoints / 2, kPoints - kLampSide, kPoints - 1};
                const auto                           lit = std::ranges::count_if(kProbes, [&](std::size_t i) { return isSeen(shines.at(i), point); });
                if (lit == 0)
                    return 0.0;
                if (lit < static_cast<std::ptrdiff_t>(kProbes.size()))
                    all = std::accumulate(shines.begin(), shines.end(), 0.0, [&](double sum, const Shine& shine) { return sum + (shine.share > 0.0 && isSeen(shine, point) ? shine.share : 0.0); });
                return all / static_cast<double>(kPoints);
            }

            // From one point of a lamp, as if all of it was there.
            [[nodiscard]] Vec3 from(const Lamp& lamp, double u, double v, const Vec3& point, const Vec3& normal) const
            {
                const Shine shine = shineOf(lamp, u, v, point, normal);
                return shine.share > 0.0 && isSeen(shine, point) ? lamp.brightness * shine.share : Vec3{};
            }

            // The light that comes back from where a ray ends, one lamp standing for all.
            [[nodiscard]] Vec3 seen(const Vec3& point, const Vec3& way, std::size_t ray, const Vec3& ambient) const
            {
                const Box3& box     = setting_->shell.box;
                const Vec3  inverse = inverseOf(way);
                double      reach   = std::numeric_limits<double>::infinity();
                std::size_t wall    = 0;
                for (std::size_t axis = 0; axis < 3; ++axis)
                {
                    const bool   isUp = way[axis] > 0.0;
                    const double at   = ((isUp ? box.max : box.min)[axis] - point[axis]) * inverse[axis];
                    if (at < reach)
                    {
                        reach = at;
                        wall  = 2 * axis + (isUp ? 1 : 0);
                    }
                }
                const auto solid  = solids_->firstHit(point, way, reach);
                const Vec3 end    = point + way * std::max(reach - kLift, 0.0);
                Vec3       colour = setting_->shell.colours.at(wall);
                Vec3       facing{wall / 2 == 0 ? 1.0 : 0.0, wall / 2 == 1 ? 1.0 : 0.0, wall / 2 == 2 ? 1.0 : 0.0};
                if (wall % 2 == 1)
                    facing = -facing;
                if (solid != kNoSolid)
                {
                    colour = (*solids_)[solid].colour;
                    facing = -way; // near enough: seen head on
                }
                else if (wall == 0 && isWindow(end))
                    return {}; // a lamp, counted already
                Vec3 light = ambient;
                if (const auto& lamps = setting_->lamps; !lamps.empty())
                {
                    const auto   number = static_cast<double>(ray);
                    const double u      = fraction(0.5 + number * 0.7548776662466927); // spread evenly over the lamps and the rays
                    const double v      = fraction(0.5 + number * 0.5698402909980532);
                    light               = light + from(lamps[ray % lamps.size()], u, v, end, facing) * static_cast<double>(lamps.size());
                }
                if (const double facingSun = dot(facing, setting_->sun.towards); facingSun > 0.0)
                    light = light + setting_->sun.brightness * (facingSun * sun(end));
                return times(colour, light);
            }

            [[nodiscard]] bool isWindow(const Vec3& point) const
            {
                const Windows& windows = setting_->shell.windows;
                const double   y       = point.y - windows.first;
                return point.z > windows.bottom && point.z < windows.top && y > 0.0 && y < windows.pitch * windows.count && std::fmod(y, windows.pitch) < windows.width;
            }

            const Solids*  solids_;
            const Setting* setting_;
        };

        // A corner of a piece.
        struct Corner
        {
            std::size_t   piece  = 0;
            Vertex*       vertex = nullptr;
            std::uint32_t own    = kNoSolid;
            Vec3          point; // just off its surface
            Vec3          normal;
            Vec3          light;
            double        sun      = 0.0;
            bool          isShell  = false;
            bool          isBuried = false; // under or inside something
        };

        // Well inside the room: where walls meet, a ray must not start behind one.
        Vec3 inside(const Box3& room, const Vec3& point)
        {
            constexpr double kIn    = 4.0;
            const auto       within = [](double value, double low, double high) { return std::clamp(value, low + kIn, high - kIn); };
            return {within(point.x, room.min.x, room.max.x), within(point.y, room.min.y, room.max.y), within(point.z, room.min.z, room.max.z)};
        }

        std::vector<Corner> cornersOf(std::span<Piece> pieces, const Box3& room)
        {
            std::vector<Corner> corners;
            for (std::size_t number = 0; number < pieces.size(); ++number)
                for (std::size_t i = 0; i < pieces[number].vertices.size(); ++i)
                {
                    Piece&     piece  = pieces[number];
                    Vertex&    vertex = piece.vertices[i];
                    const auto finish = static_cast<Finish>(static_cast<int>(vertex.material[3]));
                    if (finish == Finish::Light || finish == Finish::Sky)
                        continue; // as bright as they are
                    const auto wide   = [](const std::array<float, 3>& v) { return Vec3{static_cast<double>(v[0]), static_cast<double>(v[1]), static_cast<double>(v[2])}; };
                    const Vec3 normal = wide(vertex.normal);
                    corners.push_back({number, &vertex, piece.solids[i], piece.role == scene::Role::Shell ? inside(room, wide(vertex.position)) : wide(vertex.position) + normal * kLift, normal, {}, 0.0, piece.role == scene::Role::Shell});
                }
            return corners;
        }

        struct Sum
        {
            std::array<double, 4> light{};
            double                count = 0.0;
        };

        // For the corners that are buried next to some that are not: the light of those.
        std::unordered_map<std::uint32_t, Sum> lightBeside(const Piece& piece, const std::vector<bool>& isBuried)
        {
            std::unordered_map<std::uint32_t, Sum> beside;
            const auto                             take = [&](std::uint32_t corner, std::uint32_t other) {
                if (!isBuried[corner] || isBuried[other])
                    return;
                Sum& sum = beside[corner];
                for (std::size_t channel = 0; channel < sum.light.size(); ++channel)
                    sum.light.at(channel) += piece.vertices[other].light.at(channel);
                sum.count += 1.0;
            };
            for (std::size_t i = 0; i + 2 < piece.triangles.size(); i += 3)
                for (std::size_t k = 0; k < 3; ++k)
                {
                    take(piece.triangles[i + k], piece.triangles[i + (k + 1) % 3]);
                    take(piece.triangles[i + k], piece.triangles[i + (k + 2) % 3]);
                }
            return beside;
        }

        // Gives the corners that are under or inside something the light of those around
        // them: left black, they would darken all of the faces that are half in sight.
        void fillBuried(Piece& piece, std::vector<bool>& isBuried)
        {
            constexpr double kUnder = 0.8; // a little darker each step further under
            for (auto beside = lightBeside(piece, isBuried); !beside.empty(); beside = lightBeside(piece, isBuried))
                for (const auto& [corner, sum] : beside)
                {
                    for (std::size_t channel = 0; channel < sum.light.size(); ++channel)
                        piece.vertices[corner].light.at(channel) = static_cast<std::uint8_t>(std::lround(sum.light.at(channel) / sum.count * kUnder));
                    isBuried[corner] = false;
                }
        }
    } // namespace

    Solids::Solids(std::span<const Solid> solids)
        : solids_(solids)
        , order_(solids.size())
    {
        std::ranges::copy(std::views::iota(0U, static_cast<std::uint32_t>(solids.size())), order_.begin());
        nodes_.push_back({{}, 0, static_cast<std::uint32_t>(solids.size())});
        for (std::uint32_t node = 0; node < nodes_.size(); ++node)
            split(node);
    }

    void Solids::split(std::uint32_t node)
    {
        const auto members = std::span(order_).subspan(nodes_[node].first, nodes_[node].count);
        Box3       centers;
        for (const std::uint32_t solid : members)
        {
            nodes_[node].box.add(solids_[solid].box());
            centers.add(solids_[solid].center);
        }
        if (members.size() <= kLeaf)
            return;
        const Vec3  size = centers.size();
        std::size_t axis = size.y > size.x ? 1 : 0;
        if (size.z > size[axis])
            axis = 2;
        const auto half = members.size() / 2;
        std::ranges::nth_element(members, members.begin() + static_cast<std::ptrdiff_t>(half), {}, [&](std::uint32_t solid) { return solids_[solid].center[axis]; });
        const std::uint32_t first = nodes_[node].first;
        const std::uint32_t count = nodes_[node].count;
        nodes_[node].first        = static_cast<std::uint32_t>(nodes_.size());
        nodes_[node].count        = 0;
        nodes_.push_back({{}, first, static_cast<std::uint32_t>(half)});
        nodes_.push_back({{}, first + static_cast<std::uint32_t>(half), count - static_cast<std::uint32_t>(half)});
    }

    template <typename Visit>
    bool Solids::meetAlong(const Vec3& from, const Vec3& direction, const double& reach, const Visit& visit) const
    {
        if (solids_.empty())
            return false;
        const Vec3                    inverse = inverseOf(direction);
        std::array<std::uint32_t, 48> waiting{}; // deep enough: groups are cut in half
        std::size_t                   left = 1;
        while (left > 0)
        {
            const Node& node = nodes_[waiting[--left]]; // NOLINT(cppcoreguidelines-pro-bounds-constant-array-index): see its size
            if (!meets(node.box, from, inverse, reach))
                continue;
            if (node.count == 0)
            {
                waiting[left++] = node.first;     // NOLINT(cppcoreguidelines-pro-bounds-constant-array-index)
                waiting[left++] = node.first + 1; // NOLINT(cppcoreguidelines-pro-bounds-constant-array-index)
                continue;
            }
            if (std::ranges::any_of(std::span(order_).subspan(node.first, node.count), visit))
                return true;
        }
        return false;
    }

    std::uint32_t Solids::firstHit(const Vec3& from, const Vec3& along, double& reach) const
    {
        std::uint32_t hit = kNoSolid;
        meetAlong(from, along, reach, [&](std::uint32_t solid) {
            if (solids_[solid].isEntered(from, along, reach))
                hit = solid;
            return false;
        });
        return hit;
    }

    bool Solids::isBlocked(const Vec3& from, const Vec3& along, double reach) const
    {
        return meetAlong(from, along, reach, [&](std::uint32_t solid) {
            double until = reach;
            return solids_[solid].isEntered(from, along, until);
        });
    }

    bool Solids::isBuried(const Vec3& point, std::uint32_t own) const
    {
        // A ray that stays where it is meets the boxes around that point.
        return meetAlong(point, {0.0, 0.0, 1.0}, 0.0, [&](std::uint32_t solid) { return solid != own && solids_[solid].contains(point, kLift / 2.0); });
    }

    double bake(std::span<Piece> pieces, std::span<const Solid> solids, const Setting& setting, const geometry::occt::ParallelFor& parallelFor)
    {
        const Solids tree(solids);
        const Light  light(tree, setting);
        auto         corners = cornersOf(pieces, setting.shell.box);
        const auto   forEach = [&](const auto& body) {
            const std::size_t blocks = (corners.size() + kBlock - 1) / kBlock;
            const auto        block  = [&](std::size_t index) {
                for (std::size_t i = index * kBlock; i < std::min((index + 1) * kBlock, corners.size()); ++i)
                    body(corners[i]);
            };
            geometry::occt::runParallel(parallelFor, 0, blocks, block);
        };

        forEach([&](Corner& corner) {
            corner.isBuried = tree.isBuried(corner.point, corner.own);
            if (corner.isBuried)
                return;
            corner.light = light.straight(corner.point, corner.normal);
            corner.sun   = light.sun(corner.point);
        });

        Vec3   sum;
        double count = 0.0;
        for (const Corner& corner : corners)
            if (corner.isShell && !corner.isBuried)
            {
                sum = sum + corner.light + setting.sun.brightness * (corner.sun * std::max(0.0, dot(corner.normal, setting.sun.towards)));
                count += 1.0;
            }
        const Vec3   mean    = count > 0.0 ? sum * (1.0 / count) : Vec3{};
        const Vec3   ambient = mean * kAgain;
        const double bright  = (mean.x + mean.y + mean.z) / 3.0;
        const double dimmed  = bright > setting.usual ? setting.usual / bright : 1.0;

        forEach([&](const Corner& corner) {
            if (corner.isBuried)
                return;
            const Vec3 all       = (corner.light + light.around(corner.point, corner.normal, ambient)) * dimmed;
            corner.vertex->light = {scene::packLight(all.x), scene::packLight(all.y), scene::packLight(all.z), static_cast<std::uint8_t>(std::lround(corner.sun * 255.0))};
        });

        std::vector<std::vector<bool>> buried(pieces.size());
        for (std::size_t i = 0; i < pieces.size(); ++i)
            buried[i].resize(pieces[i].vertices.size());
        for (const Corner& corner : corners)
            if (corner.isBuried)
                buried[corner.piece][static_cast<std::size_t>(corner.vertex - pieces[corner.piece].vertices.data())] = true;
        geometry::occt::runParallel(parallelFor, 0, pieces.size(), [&](std::size_t i) { fillBuried(pieces[i], buried[i]); });
        return dimmed;
    }
} // namespace rendering::lights
