#include "workshop.hpp"

#include "rendering/scene/furniture.hpp"

#include <algorithm>
#include <cmath>
#include <utility>

namespace rendering::scene
{
    namespace
    {
        constexpr double kWallCell    = 130.0; // how far apart light is worked out, mm
        constexpr double kFloorCell   = 90.0;
        constexpr double kUsualHeight = 3200.0; // of a room
        constexpr double kReveal      = 170.0;  // how deep windows are in the wall

        // Builds a workshop around the middle of its floor; what it is for then becomes its origin.
        class Works
        {
          public:
            explicit Works(const WorkshopPlan& plan)
                : plan_(plan)
            {
                const Vec3 half = plan.room * 0.5;
                room_.add(Vec3{-half.x, -half.y, 0.0});
                room_.add(Vec3{half.x, half.y, plan.room.z});
            }

            Workshop build(const geometry::occt::ParallelFor& parallelFor)
            {
                addShell();
                addCeiling();
                addSupport();
                addFurniture();

                const lights::Setting setting{.shell = {.box = room_, .colours = colours_, .windows = windows_}, .lamps = std::move(lampsOfAll_), .sun = sun_, .usual = plan_.isEvening ? 0.6 : 0.95};
                const double          dimmed = lights::bake(pieces_, solids_, setting, parallelFor);

                Workshop workshop{.plan = plan_, .pieces = std::move(pieces_), .desk = deskPiece_, .room = {}, .windows = windows_, .sky = sky(), .sun = sun_, .lamps = lamps_};
                workshop.sun.brightness   = workshop.sun.brightness * dimmed;
                workshop.lamps.brightness = workshop.lamps.brightness * dimmed;
                moveTo(workshop, -origin_);
                return workshop;
            }

          private:
            // A new piece, built around a point.
            template <typename Build>
            void addPiece(Role role, const Vec3& at, double turn, const Build& fill)
            {
                pieces_.push_back({.role = role, .vertices = {}, .triangles = {}, .solids = {}, .box = {}});
                fill(Builder(pieces_.back(), solids_).at(at, turn));
            }

            [[nodiscard]] Vec3 sky() const
            {
                return plan_.isEvening ? Vec3{0.16, 0.22, 0.44} : Vec3{7.0, 8.0, 9.4};
            }

            void addShell()
            {
                const double cell = std::max(1.0, plan_.room.x / 12000.0);
                colours_          = {light(0xDEDCD6), light(0xDEDCD6), light(0xDEDCD6), light(0x39424F), light(0xA9A7A2), light(0xE6E5E0)};
                const auto  wall  = [](const Vec3& colour) { return Material{colour, Finish::Plaster, 0.1}; };
                const auto& low   = room_.min;
                const auto& high  = room_.max;
                const Vec3  size  = room_.size();
                addPiece(Role::Shell, {}, 0.0, [&](const Builder& at) {
                    at.sheet(low, {size.x, 0.0, 0.0}, {0.0, size.y, 0.0}, {colours_[4], Finish::Concrete, 0.55}, kFloorCell * cell);
                    at.sheet({low.x, low.y, high.z}, {0.0, size.y, 0.0}, {size.x, 0.0, 0.0}, wall(colours_[5]), 2.0 * kWallCell * cell);
                    at.sheet({low.x, high.y, 0.0}, {size.x, 0.0, 0.0}, {0.0, 0.0, size.z}, wall(colours_[3]), kWallCell * cell);
                    at.sheet({high.x, low.y, 0.0}, {-size.x, 0.0, 0.0}, {0.0, 0.0, size.z}, wall(colours_[2]), 1.5 * kWallCell * cell);
                    at.sheet({high.x, high.y, 0.0}, {0.0, -size.y, 0.0}, {0.0, 0.0, size.z}, wall(colours_[1]), 1.5 * kWallCell * cell);
                    addWindows(at, kWallCell * cell);
                });
                addPiece(Role::Furniture, {0.0, high.y, 0.0}, 0.0, [&](const Builder& at) { at.box({0.0, -7.0, 0.0}, {size.x, 14.0, 90.0}, materials::black(), 2.0, 300.0 * cell); });
                addPiece(Role::Furniture, {low.x, 0.0, 0.0}, 90.0, [&](const Builder& at) { at.box({0.0, -7.0, 0.0}, {size.y, 14.0, 90.0}, materials::black(), 2.0, 300.0 * cell); });
                addPiece(Role::Furniture, {high.x, 0.0, 0.0}, -90.0, [&](const Builder& at) { at.box({0.0, -7.0, 0.0}, {size.y, 14.0, 90.0}, materials::black(), 2.0, 300.0 * cell); });
            }

            // The wall at the lowest X, around its windows; what is seen through them, and their frames.
            void addWindows(const Builder& at, double cell)
            {
                const double x      = room_.min.x;
                const double depth  = room_.size().y;
                const double height = room_.size().z;
                windows_.count      = std::max(1, static_cast<int>(depth / 3400.0));
                windows_.pitch      = depth / windows_.count;
                windows_.width      = windows_.pitch * 0.48;
                windows_.first      = room_.min.y + windows_.pitch * 0.2;
                windows_.bottom     = 900.0;
                windows_.top        = height - 620.0;
                const double tall   = windows_.top - windows_.bottom;

                const Material wall{colours_[0], Finish::Plaster, 0.1};
                // From the inside, Y goes to the left along this wall: sheets start from their right.
                const auto sheet = [&](double y, double wide, double z, double high) { at.sheet({x, y, z}, {0.0, wide, 0.0}, {0.0, 0.0, high}, wall, cell); };
                sheet(room_.min.y, depth, 0.0, windows_.bottom);
                sheet(room_.min.y, depth, windows_.top, height - windows_.top);
                double from = room_.min.y;
                for (int i = 0; i < windows_.count; ++i)
                {
                    const double y = windows_.first + windows_.pitch * i;
                    sheet(from, y - from, windows_.bottom, tall);
                    from = y + windows_.width;
                    addWindow(at, y, tall, wall);
                    lampsOfAll_.push_back({{x + 1.0, y, windows_.bottom}, {0.0, windows_.width, 0.0}, {0.0, 0.0, tall}, sky()});
                }
                sheet(from, room_.max.y - from, windows_.bottom, tall);
            }

            void addWindow(const Builder& at, double y, double tall, const Material& wall)
            {
                const double x    = room_.min.x;
                const double wide = windows_.width;
                const double low  = windows_.bottom;
                at.sheet({x - kReveal, y, low}, {0.0, wide, 0.0}, {0.0, 0.0, tall}, {sky(), Finish::Sky, 0.0}, tall);
                // The sides of the opening.
                at.sheet({x - kReveal, y, low}, {kReveal, 0.0, 0.0}, {0.0, wide, 0.0}, wall, 400.0);
                at.sheet({x - kReveal, y + wide, low + tall}, {kReveal, 0.0, 0.0}, {0.0, -wide, 0.0}, wall, 400.0);
                at.sheet({x - kReveal, y, low + tall}, {kReveal, 0.0, 0.0}, {0.0, 0.0, -tall}, wall, 400.0);
                at.sheet({x - kReveal, y + wide, low}, {kReveal, 0.0, 0.0}, {0.0, 0.0, tall}, wall, 400.0);
                // The frame: four panes wide, three tall, as the sun on the floor has it.
                const double inside = x - kReveal + 40.0;
                const auto   frame  = [&](double across, double up, double w, double h) { at.box({inside, across, up}, {34.0, w, h}, materials::black(), 3.0); };
                for (int i = 0; i <= kPanes.first; ++i)
                    frame(y + wide * i / kPanes.first, low, i == 0 || i == kPanes.first ? 90.0 : 34.0, tall);
                for (int i = 0; i <= kPanes.second; ++i)
                    frame(y + wide / 2.0, low + tall * i / kPanes.second - (i == 0 ? 0.0 : 22.0), wide, i == 0 || i == kPanes.second ? 50.0 : 34.0);
            }

            void addCeiling()
            {
                const Vec3 size  = room_.size();
                const int  along = std::clamp(static_cast<int>(size.x / 2600.0), 2, 4);
                const int  deep  = std::clamp(static_cast<int>(size.y / 2900.0), 2, 3);
                lamps_.alongX    = along;
                lamps_.alongY    = deep;
                lamps_.pitch     = {size.x / along, size.y / deep};
                lamps_.first     = {room_.min.x + lamps_.pitch.x / 2.0, room_.min.y + lamps_.pitch.y / 2.0};
                lamps_.half      = {lamps_.pitch.x * 0.3, std::min(lamps_.pitch.x * 0.06, 400.0)};
                lamps_.z         = room_.max.z - 60.0 * size.z / kUsualHeight;
                // As much light on the floor however high and large the room is.
                const double strength = (plan_.isEvening ? 34.0 : 17.0) * (size.z / kUsualHeight) * (size.z / kUsualHeight) * std::max(1.0, kUsualHeight / size.z);
                lamps_.brightness     = (plan_.isEvening ? Vec3{1.0, 0.82, 0.6} : Vec3{1.0, 0.96, 0.9}) * strength;
                addPiece(Role::Furniture, {}, 0.0, [&](const Builder& at) {
                    for (int i = 0; i < along; ++i)
                        for (int j = 0; j < deep; ++j)
                        {
                            const Vec3 middle{lamps_.first.x + lamps_.pitch.x * i, lamps_.first.y + lamps_.pitch.y * j, lamps_.z};
                            const Vec3 u{2.0 * lamps_.half.x, 0.0, 0.0};
                            const Vec3 v{0.0, -2.0 * lamps_.half.y, 0.0};
                            at.box(middle, {u.x + 30.0, -v.y + 30.0, room_.max.z - lamps_.z}, materials::charcoal(), 4.0);
                            const Vec3 corner = middle - (u + v) * 0.5 - Vec3{0.0, 0.0, 1.0};
                            at.sheet(corner, u, v, {lamps_.brightness * 0.35, Finish::Light, 0.0}, 1e9);
                            lampsOfAll_.push_back({corner - Vec3{0.0, 0.0, 1.0}, u, v, lamps_.brightness});
                        }
                });
                // An air duct, along the room.
                const double radius = 0.045 * size.z;
                addPiece(Role::Furniture, {room_.max.x - 5.5 * radius, room_.max.y, room_.max.z - 1.6 * radius}, 0.0, [&](const Builder& at) {
                    const Builder along2 = at.at({}, 0.0, 90.0);
                    along2.cylinder({0.0, 0.0, 0.0}, radius, size.y, {light(0xB9BDC1), Finish::Metal, 0.4}, 2.0, 32);
                    for (double y = 500.0; y < size.y; y += std::max(900.0, size.y / 8.0))
                        along2.cylinder({0.0, 0.0, y}, radius * 1.05, 40.0, {light(0xA9ADB1), Finish::Metal, 0.4}, 3.0, 32);
                });
                if (!plan_.isEvening)
                    sun_ = {normalized(Vec3{-1.0, -0.32, 0.86}), {7.5, 6.6, 5.2}};
            }

            [[nodiscard]] bool isOnDesk() const
            {
                return plan_.support == Support::Plate || plan_.support == Support::Desk;
            }

            void addSupport()
            {
                desk_      = {plan_.room.x * 0.02, room_.max.y - kDesk.y / 2.0 - 30.0, 0.0};
                deskPiece_ = pieces_.size();
                addPiece(isOnDesk() ? Role::Support : Role::Furniture, desk_, 0.0, [](const Builder& at) { addDesk(at); });
                constexpr double kPlate = 15.0; // its top over the desk's
                switch (plan_.support)
                {
                    case Support::Plate:
                        origin_ = desk_ + Vec3{0.0, -30.0, kDesk.z + kPlate};
                        addPiece(Role::Support, origin_, 0.0, [&](const Builder& at) { addPrintPlate(at, plan_.top, plan_.isRound); });
                        break;
                    case Support::Desk:
                        origin_ = desk_ + Vec3{0.0, -30.0, kDesk.z};
                        break;
                    case Support::Pedestal:
                        origin_ = {0.0, -plan_.room.y * 0.05, plan_.height};
                        addPiece(Role::Support, {origin_.x, origin_.y, 0.0}, 0.0, [&](const Builder& at) { addPedestal(at, plan_.top, plan_.height); });
                        break;
                    case Support::Floor:
                    default:
                        origin_ = {0.0, -plan_.room.y * 0.05, 0.0};
                        break;
                }
            }

            void addFurniture()
            {
                const Vec3   top    = desk_ + Vec3{0.0, 0.0, kDesk.z};
                const double beside = plan_.support == Support::Plate ? plan_.top.x / 2.0 : kFreeDesk.x / 2.0;
                const auto   onDesk = [&](double x, double y, double turn, const auto& add) { addPiece(Role::OnDesk, top + Vec3{x, y, 0.0}, turn, add); };
                onDesk(870.0, 60.0, 0.0, [](const Builder& at) { addPrinter(at); });
                onDesk(-1000.0, 180.0, 0.0, [&](const Builder& at) {
                    lampsOfAll_.push_back(addDeskLamp(at, (plan_.isEvening ? Vec3{1.0, 0.76, 0.48} : Vec3{1.0, 0.84, 0.64}) * (plan_.isEvening ? 95.0 : 26.0)));
                });
                onDesk(-beside - 130.0, 150.0, 200.0, [](const Builder& at) { addMug(at); });
                onDesk(-beside - 270.0, 300.0, 0.0, [](const Builder& at) { addPencils(at); });
                onDesk(-beside - 70.0, -130.0, 84.0, [](const Builder& at) { addRuler(at); });
                onDesk(std::min(beside + 110.0, 590.0), -190.0, 64.0, [](const Builder& at) { addCaliper(at); });
                onDesk(-830.0, -170.0, 15.0, [](const Builder& at) { addSpool(at, 0xF0922B); });

                const auto& low  = room_.min;
                const auto& high = room_.max;
                addPiece(Role::Furniture, {desk_.x, high.y, 1560.0}, 0.0, [](const Builder& at) { addPegboard(at); });
                addPiece(Role::Furniture, {desk_.x + kDesk.x / 2.0 + 900.0, high.y - 250.0, 0.0}, 0.0, [](const Builder& at) { addShelves(at); });
                addPiece(Role::Furniture, {desk_.x - 620.0, desk_.y - 640.0, 0.0}, 20.0, [](const Builder& at) { addStool(at); });
                addPiece(Role::Furniture, {low.x + 420.0, high.y - 420.0, 0.0}, 0.0, [](const Builder& at) { addPlant(at); });
                addPiece(Role::Furniture, {high.x - 270.0, low.y + plan_.room.y * 0.42, 0.0}, -90.0, [](const Builder& at) { addToolChest(at); });
                addPiece(Role::Furniture, {low.x + plan_.room.x * 0.3, low.y, 0.0}, 180.0, [](const Builder& at) { addDoor(at); });
                addPiece(Role::Furniture, {low.x + plan_.room.x * 0.3 + 800.0, low.y, 700.0}, 180.0, [](const Builder& at) { addExtinguisher(at); });
            }

            // Moves everything: what was at -offset is the origin after that.
            void moveTo(Workshop& workshop, const Vec3& offset) const
            {
                const std::array<float, 3> by{static_cast<float>(offset.x), static_cast<float>(offset.y), static_cast<float>(offset.z)};
                for (Piece& piece : workshop.pieces)
                {
                    for (Vertex& vertex : piece.vertices)
                        for (std::size_t axis = 0; axis < 3; ++axis)
                            vertex.position.at(axis) += by.at(axis);
                    piece.box.min = piece.box.min + offset;
                    piece.box.max = piece.box.max + offset;
                    piece.solids  = {}; // only the light needed them
                }
                workshop.room.add(room_.min + offset);
                workshop.room.add(room_.max + offset);
                workshop.windows.first += offset.y;
                workshop.windows.bottom += offset.z;
                workshop.windows.top += offset.z;
                workshop.lamps.first = workshop.lamps.first + Vec2{offset.x, offset.y};
                workshop.lamps.z += offset.z;
            }

            static constexpr std::pair<int, int> kPanes{4, 3};

            WorkshopPlan              plan_;
            Box3                      room_;
            std::vector<Piece>        pieces_;
            std::vector<Solid>        solids_;
            std::array<Vec3, 6>       colours_{};
            lights::Windows           windows_;
            lights::Sun               sun_;
            CeilingLamps              lamps_;
            std::vector<lights::Lamp> lampsOfAll_;
            Vec3                      desk_;
            std::size_t               deskPiece_ = 0;
            Vec3                      origin_;
        };

        // Whether the way from one point to another goes through a box.
        bool crosses(const Box3& box, const Vec3& from, const Vec3& to)
        {
            double enter = 0.0;
            double leave = 1.0;
            for (std::size_t axis = 0; axis < 3; ++axis)
            {
                const double along = to[axis] - from[axis];
                if (std::abs(along) < 1e-9)
                {
                    if (from[axis] < box.min[axis] || from[axis] > box.max[axis])
                        return false;
                    continue;
                }
                const double a = (box.min[axis] - from[axis]) / along;
                const double b = (box.max[axis] - from[axis]) / along;
                enter          = std::max(enter, std::min(a, b));
                leave          = std::min(leave, std::max(a, b));
            }
            return enter <= leave;
        }

        // Whether something is between the eye and the models, or against a wall the eye is behind.
        bool isInTheWay(const Workshop& workshop, const Box3& box, const Vec3& eye, const Box3& models)
        {
            constexpr double kAgainst = 60.0; // mm from a wall: stands against it
            for (std::size_t axis = 0; axis < 3; ++axis)
            {
                if (eye[axis] < workshop.room.min[axis] && box.min[axis] < workshop.room.min[axis] + kAgainst)
                    return true;
                if (eye[axis] > workshop.room.max[axis] && box.max[axis] > workshop.room.max[axis] - kAgainst)
                    return true;
            }
            if (models.empty())
                return false;
            // Around half of them: what only hides their rim may stay.
            const Vec3 margin = models.size() * 0.3;
            return crosses({box.min - margin, box.max + margin}, eye, models.center());
        }
    } // namespace

    Workshop buildWorkshop(const WorkshopPlan& plan, const geometry::occt::ParallelFor& parallelFor)
    {
        return Works(plan).build(parallelFor);
    }

    bool isInSight(const Workshop& workshop, const Piece& piece, const Vec3& eye, const Box3& models)
    {
        if (piece.role == Role::Shell)
            return true;
        const auto isThere = [&](const Piece& other) { return other.role == Role::Support ? eye.z > 0.0 : !isInTheWay(workshop, other.box, eye, models); };
        // What is on the desk goes with it.
        return isThere(piece) && (piece.role != Role::OnDesk || isThere(workshop.pieces[workshop.desk]));
    }
} // namespace rendering::scene
