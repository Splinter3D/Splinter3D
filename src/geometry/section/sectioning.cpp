#include "geometry/section/sectioning.hpp"

#include "geometry/section/contact.hpp"
#include "geometry/section/numbered.hpp"
#include "geometry/section/parallel.hpp"
#include "geometry/section/planner.hpp"
#include "geometry/section/strength.hpp"
#include "geometry/section/watcher.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <iterator>
#include <limits>
#include <map>
#include <numeric>
#include <optional>
#include <span>
#include <utility>

namespace geometry::section
{
    namespace
    {
        constexpr double kSmallPart = 15.0; // mm: a part smaller than this in every direction is worth a warning

        double& component(Vec3& p, std::size_t axis)
        {
            if (axis == 0)
                return p.x;
            return axis == 1 ? p.y : p.z;
        }

        bool isIdentity(const Rotation& r)
        {
            return r.rows == Rotation{}.rows;
        }

        void turn(Mesh& mesh, const Rotation& rotation, const Monitor& monitor)
        {
            if (!isIdentity(rotation))
                forEachItem(monitor, mesh.vertices.size(), [&](std::size_t i) { mesh.vertices[i] = rotation * mesh.vertices[i]; });
        }

        // What joints do to one part on one cut.
        struct FaceJoints
        {
            Side              side = Side::Below;
            std::vector<Loft> lofts;
        };

        // Gives joints to the parts of a plan.
        class Joiner
        {
          public:
            // down: in the axes of the plan. strain: null if there are no loads.
            Joiner(Plan& plan, const SectionSettings& settings, const BuildVolume& volume, const Vec3& down, const StressField* stress, Monitor monitor)
                : plan_(&plan)
                , settings_(&settings)
                , volume_(volume)
                , monitor_(std::move(monitor))
                , reach_(settings.joint != nullptr ? settings.joint->reach(settings.joints) : 0.0)
                , taken_(plan.parts.size())
                , faces_(plan.parts.size())
                , plugs_(plan.parts.size())
            {
                meshes_.reserve(plan.parts.size());
                for (auto& part : plan.parts)
                {
                    sizes_.push_back(sizeWithJoints(part.box, part.plugs, reach_));
                    meshes_.push_back(std::move(part.mesh));
                }
                onCuts_.resize(meshes_.size());
                weights_.resize(meshes_.size());
                monitor_.forEach(meshes_.size(), [&](std::size_t p) {
                    onCuts_[p]  = CutFaces(meshes_[p], monitor_);
                    weights_[p] = {centroid(meshes_[p], monitor_), down * (std::abs(volumeOf(meshes_[p], monitor_)) * settings.joints.material.density * kGravity)};
                });
                if (stress != nullptr)
                    std::ranges::transform(stress->between(meshes_, monitor_), std::inserter(loads_, loads_.end()),
                                           [](PartLoad& between) { return std::pair{std::pair{between.part, between.other}, std::move(between.on)}; });
            }

            void run()
            {
                std::size_t done = 0;
                for (const auto& wave : waves())
                {
                    std::vector<Joined> joined(wave.size());
                    monitor_.forEach(wave.size(), [&](std::size_t i) { joined[i] = joinAcross(wave[i]); });
                    for (std::size_t i = 0; i < wave.size(); ++i)
                        for (std::size_t c = 0; c < joined[i].contacts.size(); ++c)
                            record(joined[i].contacts[c], joined[i].joints[c], joined[i].safety[c], wave[i]);
                    done += wave.size();
                    monitor_.report(static_cast<double>(done) / static_cast<double>(plan_->cuts.size() + 1));
                }
                std::ranges::stable_sort(connections, {}, &Connection::cut);
                monitor_.forEach(meshes_.size(), [&](std::size_t p) {
                    for (const auto& [cut, face] : faces_[p])
                        addLofts(meshes_[p], plan_->cuts[cut], static_cast<std::int32_t>(cut), face.side, face.lofts);
                });
            }

            std::vector<Mesh>& meshes()
            {
                return meshes_;
            }

            [[nodiscard]] const std::vector<PlugAxis>& plugs(std::size_t part) const
            {
                return plugs_[part];
            }

            std::vector<Connection> connections;
            std::vector<LooseItem>  loose; // only where they go, along the axes of the plan

          private:
            // What was found on one cut.
            struct Joined
            {
                std::vector<Contact>            contacts;
                std::vector<std::vector<Joint>> joints; // of each contact
                std::vector<double>             safety; // same
            };

            // The cuts, in groups to do one after the other. Joints keep clear
            // of those of the cuts before that touch the same part: cuts with
            // no part in common don't wait for each other.
            [[nodiscard]] std::vector<std::vector<std::size_t>> waves() const
            {
                std::vector<std::vector<std::size_t>> touching(plan_->cuts.size()); // parts, by cut
                for (std::size_t part = 0; part < onCuts_.size(); ++part)
                    for (const auto cut : onCuts_[part].cuts())
                        touching[static_cast<std::size_t>(cut)].push_back(part);
                std::vector<std::vector<std::size_t>> result;
                std::vector<std::size_t>              next(onCuts_.size(), 0); // by part, the first wave it is free in
                for (std::size_t cut = 0; cut < touching.size(); ++cut)
                {
                    const std::size_t wave = std::accumulate(touching[cut].begin(), touching[cut].end(), std::size_t{0},
                                                             [&](std::size_t latest, std::size_t part) { return std::max(latest, next[part]); });
                    for (const auto part : touching[cut])
                        next[part] = wave + 1;
                    result.resize(std::max(result.size(), wave + 1));
                    result[wave].push_back(cut);
                }
                return result;
            }

            // Tells contacts what they bear.
            void addLoads(std::vector<Contact>& contacts, const Plane& plane) const
            {
                const Basis basis = plane.basis();
                for (std::size_t i = 0; i < contacts.size(); ++i)
                {
                    // Held by the other, the smaller part weighs on it: down if it is the one above, up if it is below, as what holds it pulls it.
                    Contact&    contact = contacts[i];
                    const Vec3  middle  = to3d(basis, plane.offset, contact.center());
                    const Force above   = weights_[contact.above];
                    const Force below   = weights_[contact.below];
                    const bool  isAbove = length(above.newtons) <= length(below.newtons);
                    contact.standing    = loadOn(std::array{isAbove ? above : Force{below.at, -below.newtons}}, middle, basis);

                    const auto known = loads_.find(std::minmax(contact.below, contact.above));
                    if (known == loads_.end())
                        continue;
                    std::vector<Force> here;
                    for (const Force& f : known->second)
                        if (nearestTo(contacts, i, to2d(basis, f.at)) == i) // known as done to the part of the lower number
                            here.push_back({f.at, contact.below < contact.above ? f.newtons : -f.newtons});
                    contact.load = loadOn(here, middle, basis);
                }
            }

            // Two parts may touch in several places, as that contact's: the nearest to a point.
            static std::size_t nearestTo(std::span<const Contact> contacts, std::size_t contact, const Vec2& at)
            {
                double      distance = std::numeric_limits<double>::infinity();
                std::size_t nearest  = contact;
                for (std::size_t i = 0; i < contacts.size(); ++i)
                {
                    if (contacts[i].below != contacts[contact].below || contacts[i].above != contacts[contact].above)
                        continue;
                    const double away = contacts.size() == 1 ? 0.0 : contacts[i].distanceTo(at);
                    if (away < distance)
                    {
                        distance = away;
                        nearest  = i;
                    }
                }
                return nearest;
            }

            static std::size_t axisOf(const Plane& plane)
            {
                if (plane.normal.x != 0.0)
                    return 0;
                return plane.normal.y != 0.0 ? 1 : 2;
            }

            [[nodiscard]] Joined joinAcross(std::size_t cut) const
            {
                const Plane& plane = plan_->cuts[cut];
                const auto   axis  = axisOf(plane);
                Joined       result;
                auto&        contacts = result.contacts;
                auto&        joints   = result.joints;
                contacts              = findContacts(meshes_, onCuts_, taken_, plane, static_cast<std::int32_t>(cut), monitor_);
                joints.resize(contacts.size());
                if (settings_->joint != nullptr)
                {
                    for (auto& contact : contacts)
                    {
                        Vec3 size = sizes_[contact.above];
                        component(size, axis) += reach_;
                        contact.mayPointDown = fits(volume_, size);
                    }
                    addLoads(contacts, plane);
                    joints = designJoints(*settings_->joint, contacts, settings_->joints, monitor_);
                    monitor_.forEach(contacts.size(), [&](std::size_t i) { dropMisplaced(joints[i], contacts[i], cut); });
                }
                else
                    addLoads(contacts, plane); // for what will hold them to know
                result.safety = safetyOf(contacts, joints, settings_->joints.material);
                return result;
            }

            // The faces of a damaged model can be tangled where its gaps were closed: a joint less there, rather than no result.
            void dropMisplaced(std::vector<Joint>& joints, const Contact& contact, std::size_t cut) const
            {
                for (const auto& [part, side] : {std::pair{contact.below, Side::Below}, std::pair{contact.above, Side::Above}})
                {
                    if (joints.empty())
                        return;
                    std::vector<Loft> lofts(joints.size());
                    std::ranges::transform(joints, lofts.begin(), [&](const Joint& joint) { return loftOn(joint, side); });
                    const auto  face   = onCuts_[part].on(static_cast<std::int32_t>(cut));
                    const auto  stands = standWithinFace(meshes_[part], face, plan_->cuts[cut], side, lofts);
                    std::size_t kept   = 0;
                    for (std::size_t i = 0; i < joints.size(); ++i)
                        if (stands[i] && kept++ != i)
                            joints[kept - 1] = std::move(joints[i]);
                    joints.resize(kept);
                }
            }

            void record(const Contact& contact, const std::vector<Joint>& joints, double safety, std::size_t cut)
            {
                const Plane& plane = plan_->cuts[cut];
                auto         known = std::ranges::find_if(connections, [&](const Connection& c) {
                    return c.cut == cut && c.below == contact.below && c.above == contact.above;
                });
                if (known == connections.end())
                {
                    connections.push_back({.below = contact.below, .above = contact.above, .cut = cut, .types = {}, .apart = plane.normal, .slide = {}, .at = {}, .seams = {}, .load = {}});
                    known             = connections.end() - 1;
                    const Basis basis = plane.basis();
                    known->plane      = {inverse(Rotation{{basis.u, basis.v, basis.n}}), basis.n * plane.offset};
                }
                known->seams.push_back(seamOf(contact, joints));
                known->area += contact.area;
                if (joints.empty() && known->joints == 0)
                    known->at.push_back(to3d(plane.basis(), plane.offset, contact.clearance(0.0, 0.0).best().position));
                else if (!joints.empty() && known->joints == 0)
                    known->at.clear();
                known->joints += joints.size();
                if (contact.load)
                {
                    const Basis    basis = plane.basis();
                    const CutLoad& load  = *contact.load;
                    known->load          = known->load + basis.u * load.shear.x + basis.v * load.shear.y + basis.n * load.pull;
                }
                if (settings_->joint != nullptr)
                    known->safety = safety;
                for (const auto& joint : joints)
                {
                    const auto type = std::ranges::find(known->types, joint.type, &JointCount::type);
                    if (type == known->types.end())
                        known->types.push_back({joint.type, 1});
                    else
                        ++type->count;
                    known->jointSize = std::max(known->jointSize, joint.size);
                    known->strength += joint.strength;
                    known->at.push_back(to3d(plane.basis(), plane.offset, joint.position));
                    known->slide = plane.basis().u * joint.slide.x + plane.basis().v * joint.slide.y;
                    if (joint.loose)
                        loose.push_back(itemOf(joint, contact, cut));
                    const auto boxes = boxesOf(joint, plane);
                    taken_[contact.below].push_back(boxes.below);
                    taken_[contact.above].push_back(boxes.above);
                    for (const auto& [part, side] : {std::pair{contact.below, Side::Below}, std::pair{contact.above, Side::Above}})
                    {
                        auto& face = faces_[part][cut];
                        face.side  = side;
                        face.lofts.push_back(loftOn(joint, side));
                    }
                    if (joint.loose)
                        continue; // nothing sticks out of either
                    const std::size_t holder = joint.pointsDown ? contact.above : contact.below;
                    plugs_[holder].push_back({plane.normal, joint.strength});
                }
                if (std::ranges::any_of(joints, &Joint::pointsDown))
                    component(sizes_[contact.above], axisOf(plane)) += reach_;
            }

            [[nodiscard]] LooseItem itemOf(const Joint& joint, const Contact& contact, std::size_t cut) const
            {
                const Plane& plane = plan_->cuts[cut];
                const Basis  basis = plane.basis();
                LooseItem    item{.piece = *joint.loose, .below = contact.below, .above = contact.above, .cut = cut, .assembled = {}, .printed = {}};
                item.assembled = {inverse(Rotation{{basis.u, basis.v, basis.n}}), to3d(basis, plane.offset, joint.position)};
                return item;
            }

            Plan*                                          plan_;
            const SectionSettings*                         settings_;
            BuildVolume                                    volume_;
            Monitor                                        monitor_;
            double                                         reach_;
            std::vector<Mesh>                              meshes_;
            std::vector<CutFaces>                          onCuts_;  // per part, before joints are added
            std::vector<Vec3>                              sizes_;   // with the joints that may stick out
            std::vector<std::vector<Box3>>                 taken_;   // per part, by joints
            std::vector<std::map<std::size_t, FaceJoints>> faces_;   // per part, by cut
            std::vector<std::vector<PlugAxis>>             plugs_;   // per part
            std::vector<Force>                             weights_; // per part: its weight, at its middle
            // What the second of two parts does to the first, by their numbers, the lower one first.
            std::map<std::pair<std::size_t, std::size_t>, std::vector<Force>> loads_;
        };

        // A cut chosen by hand, once the model is turned for it to be across an axis.
        struct StraightCut
        {
            Rotation    frame;
            std::size_t axis   = 2;
            double      offset = 0.0;

            explicit StraightCut(const Plane& plane)
            {
                constexpr double kStraight = 1e-9; // across an axis already, but for rounding
                const double     size      = length(plane.normal);
                const Vec3       normal    = normalized(plane.normal);
                offset                     = plane.offset / size;
                for (std::size_t i = 0; i < 3; ++i)
                    if (const double along = dot(normal, axisVector(i)); std::abs(along) > 1.0 - kStraight)
                    {
                        axis = i;
                        offset *= along > 0.0 ? 1.0 : -1.0;
                        return;
                    }
                frame = rotationToZ(normal);
            }
        };

        // How to print a part: turned at best, or as it is if that fits. Returns whether it fits at all.
        bool orient(SectionPart& part, std::span<const PlugAxis> plugs, const SectionSettings& settings, const BuildVolume& volume, const Monitor& monitor)
        {
            const OrientationSettings  how{volume, settings.overhangAngle, OrientationSettings{}.firstLayer};
            std::optional<Orientation> best;
            if (!settings.orient && bounds(part.mesh, monitor).size().z <= volume.height)
                if (const auto rotation = placedOnBed(part.mesh, {}, volume, monitor))
                    best = Orientation{*rotation, printCost(part.mesh, {0.0, 0.0, 1.0}, plugs, how, monitor)};
            if (!best)
                best = bestOrientation(part.mesh, plugs, how, monitor);
            const bool isPlaced = best.has_value();
            if (!isPlaced) // planCuts() made sure it does: if rounding says otherwise, the slicer will tell. A cut made by hand can leave it too large.
                best = Orientation{{}, printCost(part.mesh, {0.0, 0.0, 1.0}, plugs, how, monitor)};
            part.printed.rotation = best->rotation;
            part.cost             = best->cost;
            return isPlaced;
        }

        // What is found out while a part is finished.
        struct Finished
        {
            Box3 printed; // turned to be printed
            bool isTiny     = false;
            bool isTooLarge = false;
        };

        // Makes the parts of the result.
        class PartFinisher
        {
          public:
            // `back`: from the way the plan turned the model to the way it was given.
            PartFinisher(const SectionSettings& settings, const BuildVolume& volume, const Rotation& back, Monitor monitor)
                : settings_(&settings)
                , volume_(volume)
                , back_(back)
                , monitor_(std::move(monitor))
            {
                monitor_.progress = {}; // parts are made on several threads, and only the first may report
            }

            // A part around its own middle, and how to print it.
            Finished finish(SectionPart& part, Mesh mesh, std::vector<PlugAxis> plugs) const
            {
                part.mesh = std::move(mesh);
                turn(part.mesh, back_, monitor_);
                const Box3 box    = bounds(part.mesh, monitor_);
                const Vec3 center = box.center();
                forEachItem(monitor_, part.mesh.vertices.size(), [&](std::size_t v) { part.mesh.vertices[v] = part.mesh.vertices[v] - center; });
                part.assembled.move = center;
                part.volume         = volumeOf(part.mesh, monitor_); // not the build volume
                for (auto& plug : plugs)
                    plug.direction = back_ * plug.direction;

                Finished result;
                result.isTiny     = std::max({box.size().x, box.size().y, box.size().z}) < kSmallPart;
                result.isTooLarge = !orient(part, plugs, *settings_, volume_, monitor_);
                result.printed    = gather(
                    monitor_, part.mesh.vertices.size(), Box3{}, [&](Box3& all, std::size_t v) { all.add(part.printed.rotation * part.mesh.vertices[v]); },
                    [](Box3& all, const Box3& more) { all.add(more); });
                part.size = result.printed.size();
                return result;
            }

          private:
            const SectionSettings* settings_;
            BuildVolume            volume_;
            Rotation               back_;
            Monitor                monitor_;
        };

        // Puts each part on its plate. Dowels go where there is room left, lying down.
        std::size_t layOut(SectionResult& result, std::span<const Finished> finished, const SectionSettings& settings, const BuildVolume& volume)
        {
            auto&             parts = result.parts;
            std::vector<Vec2> footprints(parts.size());
            std::ranges::transform(parts, footprints.begin(), [](const SectionPart& part) { return Vec2{part.size.x, part.size.y}; });
            std::vector<LooseItem*> dowels;
            for (auto& item : result.loose)
                if (item.piece.kind == LoosePiece::Kind::Dowel)
                {
                    dowels.push_back(&item);
                    footprints.push_back({item.piece.length, item.piece.diameter});
                }
            const auto  positions = arrangeOnPlates(footprints, volume, settings.gap);
            std::size_t plates    = 0;
            for (std::size_t i = 0; i < parts.size(); ++i)
            {
                const Box3& box       = finished[i].printed;
                const Vec3  center    = box.center();
                parts[i].plate        = positions[i].plate;
                parts[i].printed.move = {positions[i].center.x - center.x, positions[i].center.y - center.y, -box.min.z};
                plates                = std::max(plates, parts[i].plate + 1);
            }
            for (std::size_t i = 0; i < dowels.size(); ++i)
            {
                // Its length, along Z, goes along X, and its flat side, facing -Y, down.
                constexpr Rotation kLying{{Vec3{0.0, 0.0, 1.0}, Vec3{1.0, 0.0, 0.0}, Vec3{0.0, 1.0, 0.0}}};
                const double       low      = std::min(0.0, bounds(meshOf(dowels[i]->piece)).min.y);
                const auto&        position = positions[parts.size() + i];
                dowels[i]->plate            = position.plate;
                dowels[i]->printed          = {kLying, {position.center.x, position.center.y, -low}};
                plates                      = std::max(plates, position.plate + 1);
            }
            return plates;
        }

        // Two parts touching without a joint only matter if nothing else holds
        // them together: in a stack of parts, corners often touch a neighbour's.
        std::vector<Issue> loosePairs(const SectionResult& result)
        {
            auto       held  = numbered<std::size_t>(result.parts.size()); // the way to a part it is held to, through joints
            const auto group = [&](std::size_t part) {
                while (held[part] != part)
                    part = held[part] = held[held[part]];
                return part;
            };
            for (const auto& c : result.connections)
                if (c.joints > 0)
                    held[group(c.below)] = group(c.above);
            std::vector<Issue> issues;
            for (const auto& c : result.connections)
                if (c.joints == 0 && group(c.below) != group(c.above))
                    issues.push_back({IssueKind::NoJoint, c.below, c.above});
            return issues;
        }

        void addStrainIssues(SectionResult& result, double safety)
        {
            constexpr double kRounding = 0.99;
            if (result.strain->field().isLoose())
                result.issues.push_back({IssueKind::LooseLoad, 0, 0});
            if (!result.strain->field().isSure())
                result.issues.push_back({IssueKind::UnsureLoad, 0, 0});
            if (result.strain->worst() > 1.0)
                result.issues.push_back({IssueKind::Overloaded, 0, 0});
            for (const auto& c : result.connections)
                if (c.safety < safety * kRounding)
                    result.issues.push_back({IssueKind::WeakJoint, c.below, c.above});
        }

        void addSizeIssues(SectionResult& result, std::span<const Finished> finished, bool isByHand)
        {
            for (std::size_t i = 0; i < finished.size() && finished.size() > 1; ++i)
                if (finished[i].isTiny)
                    result.issues.push_back({IssueKind::SmallPart, i, 0});
            for (std::size_t i = 0; i < finished.size() && isByHand; ++i)
                if (finished[i].isTooLarge)
                    result.issues.push_back({IssueKind::TooLarge, i, 0});
        }

        PlanSettings planningOf(const SectionSettings& settings, const BuildVolume& volume)
        {
            PlanSettings planning;
            planning.volume       = volume;
            planning.joint        = settings.joint;
            planning.joints       = settings.joints;
            planning.minThickness = std::min(planning.minThickness, 0.1 * std::min({volume.width, volume.depth, volume.height}));
            return planning;
        }

        // Passes on what is done to a model that was turned, as it was given.
        class TurnedWatcher final : public Watcher
        {
          public:
            TurnedWatcher(Watcher* whole, const Rotation& back)
                : whole_(whole)
                , back_(back)
            { }

            void entered(Stage stage) override
            {
                if (whole_ != nullptr)
                    whole_->entered(stage);
            }

            void cut(const std::vector<Segment>& outline) override
            {
                std::vector<Segment> turned(outline.size());
                std::ranges::transform(outline, turned.begin(), [&](const Segment& s) { return Segment{back_ * s.from, back_ * s.to}; });
                whole_->cut(turned);
            }

            // Those of connections turned back already.
            void joined(const std::vector<Vec3>& at) override
            {
                whole_->joined(at);
            }

            void joined(const SectionResult& result)
            {
                std::vector<Vec3> at;
                for (const auto& connection : result.connections)
                    if (connection.joints > 0)
                        at.insert(at.end(), connection.at.begin(), connection.at.end());
                if (whole_ != nullptr)
                    joined(at);
            }

            // What a monitor is to have: nothing if nobody looks on.
            [[nodiscard]] Watcher* get()
            {
                return whole_ != nullptr ? this : nullptr;
            }

          private:
            Watcher* whole_;
            Rotation back_;
        };

        // Turns what holds the parts together back to the way the model was given.
        void turnBack(SectionResult& result, const Rotation& back)
        {
            for (auto& connection : result.connections)
            {
                connection.apart = back * connection.apart;
                connection.slide = back * connection.slide;
                connection.load  = back * connection.load;
                connection.plane = Placement{back, {}}.after(connection.plane);
                std::ranges::transform(connection.at, connection.at.begin(), [&](const Vec3& p) { return back * p; });
            }
            for (auto& item : result.loose)
                item.assembled = Placement{back, {}}.after(item.assembled);
        }

        // How far a point is from a triangle, squared (Ericson, Real-Time Collision Detection, 5.1.5).
        double squaredDistance(const Vec3& p, const std::array<Vec3, 3>& triangle)
        {
            const auto& [a, b, c] = triangle;
            const auto   from     = [&](const Vec3& q) { return dot(p - q, p - q); };
            const Vec3   ab       = b - a;
            const Vec3   ac       = c - a;
            const double d1       = dot(ab, p - a);
            const double d2       = dot(ac, p - a);
            if (d1 <= 0.0 && d2 <= 0.0)
                return from(a);
            const double d3 = dot(ab, p - b);
            const double d4 = dot(ac, p - b);
            if (d3 >= 0.0 && d4 <= d3)
                return from(b);
            const double vc = d1 * d4 - d3 * d2;
            if (vc <= 0.0 && d1 >= 0.0 && d3 <= 0.0 && d1 > d3)
                return from(a + ab * (d1 / (d1 - d3)));
            const double d5 = dot(ab, p - c);
            const double d6 = dot(ac, p - c);
            if (d6 >= 0.0 && d5 <= d6)
                return from(c);
            const double vb = d5 * d2 - d1 * d6;
            if (vb <= 0.0 && d2 >= 0.0 && d6 <= 0.0 && d2 > d6)
                return from(a + ac * (d2 / (d2 - d6)));
            const double va = d3 * d6 - d5 * d4;
            if (const double along = d4 - d3; va <= 0.0 && along >= 0.0 && d5 - d6 >= 0.0 && along + d5 - d6 > 0.0)
                return from(b + (c - b) * (along / (along + d5 - d6)));
            const double sum = va + vb + vc;
            return sum > 0.0 ? from(a + ab * (vb / sum) + ac * (vc / sum)) : from(a);
        }
    } // namespace

    std::vector<std::size_t> partsAt(std::span<const SectionPart> parts, std::span<const Vec3> points, const Monitor& monitor)
    {
        std::vector<std::size_t> nearest(points.size(), 0);
        if (points.empty())
            return nearest;
        constexpr double    kInfinity = std::numeric_limits<double>::infinity();
        std::vector<double> least(points.size(), kInfinity);
        for (std::size_t part = 0; part < parts.size(); ++part)
        {
            const Placement   back = inverse(parts[part].assembled);
            std::vector<Vec3> here(points.size());
            std::ranges::transform(points, here.begin(), back);
            const auto away = gather(
                monitor, parts[part].mesh.triangles.size(), std::vector<double>(points.size(), kInfinity),
                [&](std::vector<double>& best, std::size_t i) {
                    const auto& triangle = parts[part].mesh.triangles[i];
                    if (triangle.cut != kModelSurface)
                        return;
                    const auto corners = parts[part].mesh.corners(triangle);
                    for (std::size_t p = 0; p < here.size(); ++p)
                        best[p] = std::min(best[p], squaredDistance(here[p], corners));
                },
                [](std::vector<double>& best, const std::vector<double>& other) { std::ranges::transform(best, other, best.begin(), [](double x, double y) { return std::min(x, y); }); });
            for (std::size_t p = 0; p < points.size(); ++p)
                if (away[p] < least[p])
                {
                    least[p]   = away[p];
                    nearest[p] = part;
                }
        }
        return nearest;
    }

    SectionResult sectionMesh(Mesh mesh, const SectionSettings& settings, const Monitor& monitor)
    {
        Monitor           own    = monitor; // with a watcher that is told where things are in the model as it was given
        const BuildVolume volume = settings.volume.shrunk(settings.margin);
        if (volume.empty())
            throw SectionError(Failure::VolumeTooSmall, "The build volume is empty");
        if (mesh.triangles.empty())
            throw SectionError(Failure::NotAMesh, "The model has no triangle");

        const bool closed = repair(mesh, own);
        own.check();

        PlanSettings               planning = planningOf(settings, volume);
        std::optional<StraightCut> byHand;
        if (settings.plane)
            byHand.emplace(*settings.plane);
        const Rotation frame = byHand ? byHand->frame : planningFrame(mesh, planning, own);
        turn(mesh, frame, own);
        TurnedWatcher watcher(monitor.watcher, inverse(frame));
        own.watcher = watcher.get();
        watcher.entered(Stage::Cutting);

        SectionResult result;
        if (!settings.loads.empty())
        {
            result.strain = std::make_shared<const Strain>(mesh, settings.loads, settings.joints.material, Strain::Options{.safety = settings.joints.safety, .frame = frame, .cells = settings.strainCells}, own);
            // Joints can take up about a third of a section, and bear all that
            // goes through it. Squared: far under that, any place will do.
            constexpr double kJointShare = 0.3;
            planning.strain              = [&strain = *result.strain](std::size_t axis, double offset, const Box3& within) {
                const double used = strain.field().worstAcross(axis, offset, within) / (kJointShare * strain.allowed());
                return used * used;
            };
        }
        Plan plan   = byHand ? cutAcross(std::move(mesh), byHand->axis, byHand->offset, own) : planCuts(std::move(mesh), planning, own.part(0.0, 0.5));
        result.cuts = plan.cuts.size();
        watcher.entered(Stage::Joining);
        Joiner joiner(plan, settings, volume, frame * settings.loads.down, result.strain ? &result.strain->field() : nullptr, own.part(0.5, 0.65));
        joiner.run();
        result.connections = std::move(joiner.connections);
        result.loose       = std::move(joiner.loose);

        // Back to the way the model was given, each part around its own middle.
        const Rotation back = inverse(frame);
        turnBack(result, back);
        watcher.joined(result);
        watcher.entered(Stage::Finishing);
        result.parts.resize(joiner.meshes().size());
        own.report(0.65);
        const PartFinisher    finisher(settings, volume, back, own);
        std::vector<Finished> finished(result.parts.size());
        own.forEach(result.parts.size(), [&](std::size_t i) { finished[i] = finisher.finish(result.parts[i], std::move(joiner.meshes()[i]), joiner.plugs(i)); });
        result.plates = layOut(result, finished, settings, volume);

        if (!closed || !plan.closed)
            result.issues.push_back({IssueKind::OpenSurface, 0, 0});
        if (settings.joint != nullptr)
            std::ranges::move(loosePairs(result), std::back_inserter(result.issues));
        if (result.strain)
            addStrainIssues(result, settings.joints.safety);
        addSizeIssues(result, finished, settings.plane.has_value());
        own.report(1.0);
        return result;
    }
} // namespace geometry::section
