#include "workshop.hpp"

#include "platform/threading/dispatcher.hpp"

#include <algorithm>
#include <cmath>

namespace application::service
{
    namespace
    {
        constexpr double kTallestOnDesk     = 900.0; // mm
        constexpr double kWidestOnPedestal  = 1200.0;
        constexpr double kTallestOnPedestal = 1800.0;
        constexpr double kWidestPlate       = 700.0; // the desk holds no larger one
        constexpr double kDeepestPlate      = 620.0;

        // The next size up in steps of a quarter: rooms are not built for every millimeter.
        double stepped(double size, double usual)
        {
            double step = usual;
            while (step < size)
                step *= 1.25;
            return step;
        }

        geometry::occt::ParallelFor onThreads()
        {
            return [](std::size_t first, std::size_t last, const std::function<void(std::size_t)>& body) { platform::threading::Dispatcher::getInstance().parallelFor(first, last, body); };
        }

        bool isHeldBy(const Vec3& size, double wide, double deep, double high)
        {
            constexpr double kSlack = 1e-3; // what is just as large as a plate is on it
            return size.x <= wide + kSlack && size.y <= deep + kSlack && size.z <= high + kSlack;
        }
    } // namespace

    WorkshopPlan workshopFor(const Box3& models, const BuildVolume& printer, bool isEvening)
    {
        const Vec3   size = models.size();
        WorkshopPlan plan;
        plan.isEvening = isEvening;
        if (isHeldBy(size, printer.width, printer.depth, printer.height) && printer.width <= kWidestPlate && printer.depth <= kDeepestPlate && !printer.empty())
        {
            plan.top     = {printer.width, printer.depth};
            plan.isRound = printer.shape == BedShape::Round;
            return plan;
        }
        plan.top    = {};
        plan.height = 0.0;
        if (isHeldBy(size, rendering::scene::kFreeDesk.x, rendering::scene::kFreeDesk.y, kTallestOnDesk))
        {
            plan.support = Support::Desk;
            return plan;
        }
        if (isHeldBy(size, kWidestOnPedestal, kWidestOnPedestal, kTallestOnPedestal))
        {
            const auto side = [](double of) { return std::max(450.0, std::ceil(of * 1.2 / 50.0) * 50.0); };
            plan.support    = Support::Pedestal;
            plan.top        = {side(size.x), side(size.y)};
            plan.height     = std::clamp(1000.0 - std::ceil(size.z / 200.0) * 75.0, 350.0, 850.0); // the taller, the lower
            return plan;
        }
        const WorkshopPlan usual;
        plan.support = Support::Floor;
        plan.room    = {stepped(2.0 * size.x + 3000.0, usual.room.x), stepped(1.9 * size.y + 3000.0, usual.room.y), stepped(1.25 * size.z + 400.0, usual.room.z)};
        return plan;
    }

    Box3 groundOf(const WorkshopPlan& plan)
    {
        Vec2 half = plan.top * 0.5;
        if (plan.support == Support::Desk)
            half = {rendering::scene::kDesk.x / 2.0, rendering::scene::kDesk.y / 2.0 - 30.0};
        else if (plan.support == Support::Floor)
            half = {plan.room.x * 0.4, plan.room.y * 0.4};
        Box3 ground;
        ground.add(Vec3{-half.x, -half.y, 0.0});
        ground.add(Vec3{half.x, half.y, 0.0});
        return ground;
    }

    Vec3 seatOf(const Box3& models, const WorkshopPlan& plan, const std::optional<Vec3>& before)
    {
        if (models.empty())
            return before.value_or(Vec3{});
        const Box3 ground = groundOf(plan);
        const auto isOver = [&](const Vec3& seat) {
            return models.min.x >= seat.x + ground.min.x && models.max.x <= seat.x + ground.max.x && models.min.y >= seat.y + ground.min.y && models.max.y <= seat.y + ground.max.y;
        };
        const Vec3 middle = before && isOver(*before) ? *before : models.center();
        return {middle.x, middle.y, models.min.z};
    }

    std::vector<Footprint> footprintsOf(const std::vector<Turned>& shapes)
    {
        constexpr std::size_t  kCells = 96;
        constexpr int          kLarge = 500'000; // triangles: worth several threads
        std::vector<Footprint> prints(shapes.size());
        const auto             fill = [&](std::size_t i, const geometry::occt::ParallelFor& parallelFor) {
            auto placement = placementOf(shapes[i].transform);
            placement.move = {};
            prints[i]      = geometry::occt::footprintOf(shapes[i].shape, placement, kCells, parallelFor);
        };
        std::vector<std::size_t> others; // one thread each
        for (std::size_t i = 0; i < shapes.size(); ++i)
            if (shapes[i].shape.triangleCount() >= kLarge)
                fill(i, onThreads());
            else
                others.push_back(i);
        geometry::occt::runParallel(onThreads(), 0, others.size(), [&](std::size_t i) { fill(others[i], {}); });
        return prints;
    }

    Workshop buildWorkshop(const WorkshopPlan& plan)
    {
        return rendering::scene::buildWorkshop(plan, onThreads());
    }
} // namespace application::service
