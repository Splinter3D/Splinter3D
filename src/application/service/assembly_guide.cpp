#include "application/service/assembly_guide.hpp"

#include "application/service/part_colours.hpp"
#include "geometry/section/mesh.hpp"
#include "platform/locale/locale_manager.hpp"
#include "platform/utils/non_copyable.hpp"
#include "rendering/document/pdf.hpp"
#include "rendering/renderer/figure.hpp"
#include "rendering/renderer/illustrator.hpp"
#include "rendering/renderer/palette.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <functional>
#include <iterator>
#include <limits>
#include <numeric>
#include <optional>
#include <set>
#include <string_view>
#include <tuple>

namespace application::service
{
    namespace
    {
        namespace section = geometry::section;
        using renderer::Color;
        using rendering::Drawn;
        using rendering::DrawnLine;
        using rendering::Figure;
        using rendering::OrthographicCamera;
        using rendering::document::Align;
        using rendering::document::Page;
        using rendering::document::Point;
        using rendering::document::Rectangle;
        using rendering::document::TextStyle;
        using section::LoosePiece;
        using section::Vec2;
        using section::Vec3;

        // An A4 page lying on its side, mm.
        constexpr double kWidth  = 297.0;
        constexpr double kHeight = 210.0;
        constexpr double kMargin = 12.0;
        constexpr double kDpi    = 170.0;
        constexpr double kPerMm  = kDpi / 25.4; // pixels

        constexpr std::size_t kPagesAtOnce = 8; // each holds the samples of its pictures while it is drawn

        constexpr Color kInk{0x26, 0x2b, 0x33};
        constexpr Color kSoft{0x6b, 0x72, 0x80};
        constexpr Color kPaper{0xff, 0xff, 0xff};
        constexpr Color kBox{0xe4, 0xef, 0xf7};
        constexpr Color kBoxLine{0x8f, 0xa9, 0xbd};
        constexpr Color kArrow{0xe2, 0x3b, 0x1f};

        constexpr Color toColor(const Rgb& colour)
        {
            return {colour.red, colour.green, colour.blue};
        }

        constexpr Color kSteel = toColor(kMagnetColour);
        constexpr Color kWood  = toColor(kDowelColour);

        constexpr auto kColors = std::apply([](const auto&... colour) { return std::array{toColor(colour)...}; }, kPartColours);

        // As something already built, in the background.
        Color pale(const Color& color)
        {
            const auto mixed = [](std::uint8_t v) { return static_cast<std::uint8_t>((static_cast<unsigned>(v) * 22U + 238U * 78U) / 100U); };
            return {mixed(color.r), mixed(color.g), mixed(color.b)};
        }

        // Where a scene point is on a page.
        struct View
        {
            OrthographicCamera camera;
            Rectangle          where;

            [[nodiscard]] Point operator()(const Vec3& p) const
            {
                const Vec3 at = camera.project(p);
                return where.center() + Point{at.x, at.y} * (1.0 / kPerMm);
            }
        };

        std::size_t pixelsOf(double millimeters)
        {
            return static_cast<std::size_t>(std::max(std::lround(millimeters * kPerMm), 1L));
        }

        // From where a scene is drawn, and on what.
        struct Look
        {
            OrthographicCamera camera;
            double             margin = 0.0; // around the scene, mm
            Color              background{kPaper};
        };

        // Draws a scene to fill a place.
        std::pair<View, std::vector<std::optional<rendering::Picture::Name>>> picture(Page& page, const Rectangle& where, std::span<const Drawn> scene,
                                                                                      std::span<const DrawnLine> lines, const Look& look, const section::Monitor& monitor)
        {
            const rendering::Canvas canvas{pixelsOf(where.width), pixelsOf(where.height), look.background};
            const auto              camera = rendering::fitted(look.camera, scene, canvas.width, canvas.height, look.margin * kPerMm);
            auto                    drawn  = rendering::draw(scene, lines, camera, canvas, monitor);
            page.picture(where, drawn.image);
            return {View{camera, where}, std::move(drawn.names)};
        }

        // A number on a part. Where it does not fit, it is beside it all the same: a part without a number is worse.
        void badge(Page& page, const Point& at, const std::string& text, double size = 9.0)
        {
            const TextStyle style{.size = size, .bold = true, .color = kInk, .align = Align::Center};
            const double    height = size * 0.52;
            const double    width  = std::max(rendering::document::textWidth(text, style) + height * 0.6, height);
            page.rectangle({at.x - width / 2.0, at.y - height / 2.0, width, height}, {.fill = kPaper, .line = kInk, .lineWidth = 0.25}, height / 2.0);
            page.text({at.x, at.y + size * 0.125}, text, style);
        }

        void arrow(Page& page, const Point& from, const Point& to, double width)
        {
            const Point  along = to - from;
            const double size  = std::max(length(along), 1e-6);
            const Point  d     = along * (1.0 / size);
            const Point  side{-d.y, d.x};
            const double head = std::min(2.2 * width, 0.6 * size);
            const Point  neck = to - d * head;
            page.polygon(std::array{from + side * (width / 2.0), neck + side * (width / 2.0), neck + side * (1.25 * width), to, neck - side * (1.25 * width),
                                    neck - side * (width / 2.0), from - side * (width / 2.0)},
                         {.fill = kArrow, .line = kPaper, .lineWidth = 0.35});
        }

        std::string rounded(double value)
        {
            return std::to_string(std::llround(value));
        }

        // Everything about one model, and its pages.
        class Chapter : private platform::utils::NonCopyable
        {
          public:
            Chapter(const AssemblyPlan& plan, const GuideTexts& texts, const section::Monitor& monitor)
                : plan_(plan)
                , texts_(texts)
                , steps_(section::assemblySteps(plan.parts.size(), plan.connections))
                , counts_(looseCounts(plan.loose))
            {
                std::vector<std::optional<Figure>> figures(plan.parts.size());
                monitor.forEach(plan.parts.size(), [&](std::size_t i) { figures[i].emplace(section::fromShape(plan.parts[i].shape, monitor), monitor); });
                std::ranges::transform(figures, std::back_inserter(figures_), [](std::optional<Figure>& figure) { return std::move(*figure); });
                for (const auto& [piece, count] : counts_)
                    looseFigures_.emplace_back(section::meshOf(piece), monitor);
                chooseColors();
            }

            // What draws each of its pages, in order. They may be drawn at the same time.
            [[nodiscard]] std::vector<std::function<void(Page&, const section::Monitor&)>> pages() const
            {
                std::vector<std::function<void(Page&, const section::Monitor&)>> result;
                result.emplace_back([this](Page& page, const section::Monitor& monitor) { drawCover(page, monitor); });

                if (plan_.onPlates)
                {
                    const std::size_t perPage = plan_.plates <= 4 ? 2 : 6;
                    for (std::size_t first = 0; first < plan_.plates; first += perPage)
                        result.emplace_back([this, first, perPage](Page& page, const section::Monitor& monitor) { drawPlates(page, first, perPage, monitor); });
                }

                const std::size_t cells = plan_.parts.size() + counts_.size();
                for (std::size_t first = 0; first < cells; first += kCellsPerPage)
                    result.emplace_back([this, first](Page& page, const section::Monitor& monitor) { drawParts(page, first, monitor); });

                for (std::size_t i = 0; i < steps_.size();)
                {
                    // Two small steps in a row share a page.
                    const auto        isSmall = [&](std::size_t step) { return step < steps_.size() && steps_[step].parts().size() == steps_[step].pieces.size() && steps_[step].pieces.size() <= 2; };
                    const std::size_t count   = isSmall(i) && isSmall(i + 1) ? 2 : 1;
                    result.emplace_back([this, i, count](Page& page, const section::Monitor& monitor) {
                        const double width = (kWidth - 2.0 * kMargin - (count == 2 ? 10.0 : 0.0)) / static_cast<double>(count);
                        for (std::size_t n = 0; n < count; ++n)
                            drawStep(page, {kMargin + static_cast<double>(n) * (width + 10.0), kMargin, width, 181.0}, i + n, monitor);
                        if (count == 2)
                            page.line({kWidth / 2.0, kMargin + 4.0}, {kWidth / 2.0, 188.0}, kBoxLine, 0.3);
                        drawProgress(page, i + count);
                    });
                    i += count;
                }
                return result;
            }

          private:
            static constexpr std::size_t kColumns      = 5;
            static constexpr std::size_t kRows         = 3;
            static constexpr std::size_t kCellsPerPage = kColumns * kRows;

            // Parts that touch get different colours, all of them being used about as much.
            void chooseColors()
            {
                std::vector<std::vector<std::size_t>> touching(plan_.parts.size());
                for (const auto& connection : plan_.connections)
                {
                    touching[connection.below].push_back(connection.above);
                    touching[connection.above].push_back(connection.below);
                }
                colors_ = coloursOf(touching);
            }

            [[nodiscard]] const Color& colorOf(std::size_t part) const
            {
                return kColors[colors_[part]];
            }

            [[nodiscard]] Drawn drawn(std::size_t part, const section::Placement& where, const Color& color, bool named = false) const
            {
                return {&figures_[part], where, color, named};
            }

            [[nodiscard]] std::size_t kindOf(const LoosePiece& piece) const
            {
                return static_cast<std::size_t>(std::ranges::find(counts_, piece, [](const auto& c) { return c.first; }) - counts_.begin());
            }

            static const Color& colorOf(const LoosePiece& piece)
            {
                return piece.kind == LoosePiece::Kind::Magnet ? kSteel : kWood;
            }

            // The usual view: from the front, on the left, a little above. The parts of a step are
            // seen from another side only if they would hide what is between them.
            static OrthographicCamera viewFor(const Vec3& apart)
            {
                for (const double azimuth : {-60.0, -150.0, 30.0})
                    if (const auto camera = OrthographicCamera::from(azimuth, 28.0); std::abs(dot(camera.toward, apart)) < 0.8)
                        return camera;
                return OrthographicCamera::from(-60.0, 28.0);
            }

            void drawCover(Page& page, const section::Monitor& monitor) const
            {
                page.rectangle({0.0, 0.0, kWidth, 16.0}, {.fill = renderer::Palette::Accent, .line = {}});
                page.text({kWidth - kMargin, 10.2}, "Splinter3D", {.size = 13.0, .bold = true, .color = kPaper, .align = Align::Right});

                std::vector<Drawn> scene;
                scene.reserve(plan_.parts.size());
                for (std::size_t i = 0; i < plan_.parts.size(); ++i)
                    scene.push_back(drawn(i, plan_.parts[i].assembled, colorOf(i)));
                (void) picture(page, {118.0, 22.0, 167.0, 178.0}, scene, {}, {viewFor({}), 4.0, kPaper}, monitor);

                double          y = 52.0;
                const TextStyle title{.size = 28.0, .bold = true, .color = kInk};
                auto            lines = rendering::document::wrapped(plan_.name, title, 100.0);
                if (lines.size() > 3)
                    lines.resize(3);
                for (const auto& line : lines)
                {
                    page.text({kMargin, y}, line, title);
                    y += 11.5;
                }
                page.text({kMargin, y}, texts_("title"), {.size = 16.0, .color = kSoft});
                y += 16.0;
                const auto fact = [&](const std::string& text) {
                    page.circle({kMargin + 1.2, y - 1.4}, 1.2, {.fill = renderer::Palette::Accent, .line = {}});
                    page.text({kMargin + 5.0, y}, text, {.size = 12.0, .color = kInk});
                    y += 7.5;
                };
                fact(texts_("fact.parts", {{"count", std::to_string(plan_.parts.size())}}));
                if (plan_.onPlates)
                    fact(texts_("fact.plates", {{"count", std::to_string(plan_.plates)}}));
                fact(texts_("fact.steps", {{"count", std::to_string(steps_.size())}}));
                for (const auto& [piece, count] : counts_)
                    fact(std::to_string(count) + " \u00d7 " + nameOf(piece));
            }

            [[nodiscard]] std::string nameOf(const LoosePiece& piece) const
            {
                return texts_(piece.kind == LoosePiece::Kind::Magnet ? "magnet" : "dowel", {{"size", sizeOf(piece)}});
            }

            void drawPlates(Page& page, std::size_t first, std::size_t count, const section::Monitor& monitor) const
            {
                page.text({kMargin, 20.0}, texts_("plates"), {.size = 20.0, .bold = true, .color = kInk});
                const std::size_t columns = count == 2 ? 2 : 3;
                const std::size_t rows    = count / columns;
                const double      width   = (kWidth - 2.0 * kMargin - 8.0 * static_cast<double>(columns - 1)) / static_cast<double>(columns);
                const double      height  = 170.0 / static_cast<double>(rows);
                for (std::size_t plate = first; plate < std::min(first + count, plan_.plates); ++plate)
                {
                    const std::size_t column = (plate - first) % columns;
                    const std::size_t row    = (plate - first) / columns;
                    const Rectangle   place{kMargin + static_cast<double>(column) * (width + 8.0), 28.0 + static_cast<double>(row) * height, width, height};
                    page.text({place.x, place.y + 4.5}, texts_("plate", {{"number", std::to_string(plate + 1)}}), {.size = 12.0, .bold = true, .color = kInk});

                    // The bed, to scale, then what is on it.
                    const Rectangle          room{place.x, place.y + 7.0, place.width, place.height - 13.0};
                    const auto&              volume = plan_.volume;
                    const bool               round  = volume.shape == section::BedShape::Round;
                    const double             depth  = round ? volume.width : volume.depth;
                    const double             scale  = std::min(room.width / volume.width, room.height / depth); // mm on paper for each of the bed
                    const Rectangle          bed{room.center().x - volume.width * scale / 2.0, room.center().y - depth * scale / 2.0, volume.width * scale, depth * scale};
                    std::vector<Drawn>       scene;
                    std::vector<std::size_t> parts;
                    for (std::size_t i = 0; i < plan_.parts.size(); ++i)
                        if (plan_.parts[i].plate == plate)
                        {
                            scene.push_back(drawn(i, plan_.parts[i].printed, colorOf(i), true));
                            parts.push_back(i);
                        }
                    for (const auto& item : plan_.loose)
                        if (item.piece.kind == LoosePiece::Kind::Dowel && item.plate == plate)
                            scene.push_back({&looseFigures_[kindOf(item.piece)], item.printed, colorOf(item.piece)});
                    OrthographicCamera camera = OrthographicCamera::from(-90.0, 90.0);
                    camera.scale              = scale * kPerMm;
                    const auto map            = rendering::draw(scene, {}, camera, {pixelsOf(bed.width), pixelsOf(bed.height), round ? kPaper : kBox}, monitor);
                    page.picture(bed, map.image);
                    if (round)
                        page.circle(bed.center(), bed.width / 2.0, {.fill = {}, .line = kBoxLine, .lineWidth = 0.6});
                    else
                        page.rectangle(bed, {.fill = {}, .line = kBoxLine, .lineWidth = 0.6});
                    for (std::size_t i = 0; i < parts.size(); ++i)
                        if (const auto& name = map.names[i])
                            badge(page, Point{bed.x, bed.y} + name->at * (1.0 / kPerMm), plan_.parts[parts[i]].number);
                }
            }

            void drawParts(Page& page, std::size_t first, const section::Monitor& monitor) const
            {
                page.text({kMargin, 20.0}, texts_("parts"), {.size = 20.0, .bold = true, .color = kInk});
                const double      width  = (kWidth - 2.0 * kMargin) / static_cast<double>(kColumns);
                const double      height = 56.5;
                const std::size_t last   = std::min(first + kCellsPerPage, plan_.parts.size() + counts_.size());
                for (std::size_t cell = first; cell < last; ++cell)
                {
                    const std::size_t column = (cell - first) % kColumns;
                    const std::size_t row    = (cell - first) / kColumns;
                    const Rectangle   box    = Rectangle{kMargin + static_cast<double>(column) * width, 26.0 + static_cast<double>(row) * height, width, height}.inside(1.5);
                    page.rectangle(box, {.fill = kBox, .line = kBoxLine}, 2.5);
                    const Rectangle place{box.x + 2.0, box.y + 2.0, box.width - 4.0, box.height - 15.0};
                    const TextStyle note{.size = 8.0, .color = kSoft};
                    if (cell < plan_.parts.size())
                    {
                        const auto& part = plan_.parts[cell];
                        (void) picture(page, place, std::array{drawn(cell, part.assembled, colorOf(cell))}, {}, {viewFor({}), 1.0, kBox}, monitor);
                        page.text({box.x + 3.0, box.y + box.height - 7.5}, part.number, {.size = 12.0, .bold = true, .color = kInk});
                        page.text({box.x + 3.0, box.y + box.height - 3.0},
                                  rounded(part.size.x) + " \u00d7 " + rounded(part.size.y) + " \u00d7 " + rounded(part.size.z) + " mm", note);
                        if (plan_.onPlates)
                            page.text({box.x + box.width - 3.0, box.y + box.height - 7.5}, texts_("plate", {{"number", std::to_string(part.plate + 1)}}),
                                      {.size = 8.0, .color = kSoft, .align = Align::Right});
                        continue;
                    }
                    const auto& [piece, count] = counts_[cell - plan_.parts.size()];
                    drawLoose(page, place, piece, 9.0, monitor);
                    page.text({box.x + 3.0, box.y + box.height - 7.5}, std::to_string(count) + " \u00d7", {.size = 12.0, .bold = true, .color = kInk});
                    page.text({box.x + 3.0, box.y + box.height - 3.0}, rendering::document::shortened(nameOf(piece), note, box.width - 6.0), note);
                    page.text({box.x + box.width - 3.0, box.y + box.height - 7.5}, texts_(piece.kind == LoosePiece::Kind::Magnet ? "to_buy" : "printed"),
                              {.size = 8.0, .color = kSoft, .align = Align::Right});
                }
            }

            // A dowel or a magnet alone, a little on its side.
            void drawLoose(Page& page, const Rectangle& where, const LoosePiece& piece, double margin, const section::Monitor& monitor) const
            {
                const section::Placement lying{section::rotationToZ({0.5, 0.0, 1.0}), {}};
                (void) picture(page, where, std::array{Drawn{&looseFigures_[kindOf(piece)], lying, colorOf(piece)}}, {},
                               {viewFor({}), std::min(margin, where.height / 4.0), kBox}, monitor);
            }

            // What a step needs, in a box from `corner` on: returns where it ends.
            double drawNeeded(Page& page, const Point& corner, double width, const section::AssemblyStep& step, std::span<const std::pair<LoosePiece, std::size_t>> loose,
                              const section::Monitor& monitor) const
            {
                constexpr double kCell   = 25.0;
                constexpr double kCellUp = 29.0;
                const auto       columns = static_cast<std::size_t>(std::max(std::floor((width - 4.0) / kCell), 1.0));
                const auto       cells   = step.pieces.size() + loose.size();
                const auto       rows    = (cells + columns - 1) / columns;
                const Rectangle  box{corner.x, corner.y, static_cast<double>(std::min(cells, columns)) * kCell + 4.0, static_cast<double>(rows) * kCellUp + 3.0};
                page.rectangle(box, {.fill = kBox, .line = kBoxLine, .lineWidth = 0.4}, 3.0);
                for (std::size_t cell = 0; cell < cells; ++cell)
                {
                    const std::size_t column = cell % columns;
                    const std::size_t row    = cell / columns;
                    const Rectangle   place{box.x + 2.0 + static_cast<double>(column) * kCell, box.y + 2.0 + static_cast<double>(row) * kCellUp, kCell, kCellUp};
                    const Rectangle   image{place.x + 1.0, place.y + 1.0, kCell - 2.0, kCellUp - 9.0};
                    const Point       label{place.center().x, place.y + kCellUp - 3.0};
                    if (cell >= step.pieces.size())
                    {
                        const auto& [piece, count] = loose[cell - step.pieces.size()];
                        drawLoose(page, image, piece, 4.0, monitor);
                        page.text(label, std::to_string(count) + " \u00d7", {.size = 11.0, .bold = true, .color = kInk, .align = Align::Center});
                        continue;
                    }
                    const auto&        piece = step.pieces[cell];
                    std::vector<Drawn> scene;
                    scene.reserve(piece.parts.size());
                    std::ranges::transform(piece.parts, std::back_inserter(scene), [&](std::size_t part) { return drawn(part, plan_.parts[part].assembled, colorOf(part)); });
                    (void) picture(page, image, scene, {}, {viewFor(step.apart), 0.8, kBox}, monitor);
                    const std::string text = piece.step ? texts_("step", {{"number", std::to_string(*piece.step + 1)}}) : plan_.parts[piece.parts.front()].number;
                    page.text(label, text, {.size = piece.step ? 8.5 : 11.0, .bold = !piece.step, .color = piece.step ? kSoft : kInk, .align = Align::Center});
                }
                return box.y + box.height;
            }

            // The loose pieces that go in between those of a step.
            [[nodiscard]] std::vector<section::LooseItem> looseIn(const section::AssemblyStep& step) const
            {
                std::vector<section::LooseItem> items;
                std::ranges::copy_if(plan_.loose, std::back_inserter(items), [&](const section::LooseItem& item) {
                    return std::ranges::any_of(step.connections, [&](std::size_t c) {
                        const auto& connection = plan_.connections[c];
                        return connection.cut == item.cut && connection.below == item.below && connection.above == item.above;
                    });
                });
                return items;
            }

            // How far apart to draw the pieces of a step: enough to see the joints in between.
            [[nodiscard]] double gapOf(const section::AssemblyStep& step, std::span<const section::LooseItem> loose) const
            {
                section::Box3 whole;
                for (const auto part : step.parts())
                {
                    const auto& box = figures_[part].box();
                    whole.add(section::Box3{box.min + plan_.parts[part].assembled.move, box.max + plan_.parts[part].assembled.move});
                }
                const double joint = std::accumulate(step.connections.begin(), step.connections.end(), 0.0, [&](double most, std::size_t c) { return std::max(most, plan_.connections[c].jointSize); });
                return std::accumulate(loose.begin(), loose.end(), std::max({0.16 * length(whole.size()), 3.0 * joint, 8.0}),
                                       [](double gap, const section::LooseItem& item) { return std::max(gap, 2.2 * item.piece.length); });
            }

            // The pieces of a step, apart.
            struct Apart
            {
                Vec3                            raised; // how far up what is put on is
                Vec3                            lifted; // the same, and aside if it slides
                std::vector<Drawn>              scene;  // the parts first
                std::vector<std::size_t>        parts;
                std::vector<DrawnLine>          lines;
                std::vector<section::LooseItem> loose;
            };

            [[nodiscard]] Apart apartFor(const section::AssemblyStep& step) const
            {
                Apart result;
                result.loose     = looseIn(step);
                const double gap = gapOf(step, result.loose);
                result.raised    = step.apart * gap;
                result.lifted    = result.raised - step.slide;

                // New parts stand out from what is already built. If nothing is new, what is put on does.
                const bool anyNew = std::ranges::any_of(step.pieces, [](const auto& piece) { return !piece.step; });
                for (const auto& piece : step.pieces)
                    for (const auto part : piece.parts)
                    {
                        section::Placement where = plan_.parts[part].assembled;
                        if (piece.above)
                            where.move = where.move + result.lifted;
                        const bool bright = anyNew ? !piece.step : piece.above;
                        result.scene.push_back(drawn(part, where, bright ? colorOf(part) : pale(colorOf(part)), !piece.step));
                        result.parts.push_back(part);
                    }
                for (const auto& item : result.loose)
                {
                    const auto at = [&](double height) {
                        section::Placement where = item.assembled;
                        where.move               = where.move + step.apart * height;
                        result.scene.push_back({&looseFigures_[kindOf(item.piece)], where, colorOf(item.piece)});
                    };
                    if (item.piece.kind == LoosePiece::Kind::Dowel)
                        at(gap / 2.0);
                    else
                    {
                        at(gap * 0.3);
                        at(gap * 0.7);
                    }
                }
                result.lines = linesOf(step, result.lifted);
                return result;
            }

            // A line from each joint to where it goes; in a large step, none: they would hide it.
            [[nodiscard]] std::vector<DrawnLine> linesOf(const section::AssemblyStep& step, const Vec3& lifted) const
            {
                constexpr std::size_t  kMostLines = 24;
                constexpr double       kLine      = 2.5; // pixels
                std::vector<DrawnLine> lines;
                for (const auto c : step.connections)
                {
                    if (plan_.connections[c].joints == 0)
                        continue;
                    for (const auto& p : plan_.connections[c].at)
                    {
                        lines.push_back({p + lifted, p - step.slide, kLine, kArrow});
                        if (length(step.slide) > 0.0)
                            lines.push_back({p - step.slide, p, kLine, kArrow});
                    }
                }
                if (lines.size() > kMostLines)
                    lines.clear();
                return lines;
            }

            // The whole model in a corner, with the parts of a step in their colours.
            void drawWhole(Page& page, const Rectangle& box, const section::AssemblyStep& step, const section::Monitor& monitor) const
            {
                page.rectangle(box, {.fill = kPaper, .line = kBoxLine, .lineWidth = 0.4}, 3.0);
                const auto         inStep = step.parts();
                std::vector<Drawn> all;
                all.reserve(plan_.parts.size());
                for (std::size_t i = 0; i < plan_.parts.size(); ++i)
                    all.push_back(drawn(i, plan_.parts[i].assembled, std::ranges::binary_search(inStep, i) ? colorOf(i) : Color{0xee, 0xf0, 0xf2}));
                (void) picture(page, box.inside(1.5), all, {}, {viewFor(step.apart), 0.5, kPaper}, monitor);
            }

            void drawStep(Page& page, const Rectangle& area, std::size_t index, const section::Monitor& monitor) const
            {
                const auto& step    = steps_[index];
                const bool  compact = area.width < 200.0;
                const Apart apart   = apartFor(step);

                // Step number, what is needed, then the step itself.
                page.text({area.x, area.y + 14.0}, std::to_string(index + 1), {.size = compact ? 36.0 : 44.0, .bold = true, .color = kInk});
                const double left  = area.x + (compact ? 20.0 : 28.0);
                const double top   = drawNeeded(page, {left, area.y}, area.x + area.width - left, step, looseCounts(apart.loose), monitor) + 3.0;
                const double inset = compact ? 34.0 : 46.0;
                const double notes = 7.0;
                // The small picture of the whole model has its corner, unless it would show the same thing.
                const bool      partial = step.parts().size() < plan_.parts.size();
                const Rectangle where{area.x, top, area.width - (partial && !compact ? inset + 4.0 : 0.0),
                                      area.y + area.height - notes - top - (partial && compact ? inset * 0.55 : 0.0)};
                const auto [view, names] = picture(page, where, apart.scene, apart.lines, {viewFor(step.apart), 13.0, kPaper}, monitor);
                for (std::size_t i = 0; i < apart.parts.size(); ++i)
                    if (const auto& name = names[i])
                        badge(page, Point{where.x, where.y} + name->at * (1.0 / kPerMm), plan_.parts[apart.parts[i]].number, compact ? 9.0 : 10.0);
                drawMove(page, view, step, std::span(apart.scene).first(apart.parts.size()), apart.raised);
                if (partial)
                    drawWhole(page, {area.x + area.width - inset, area.y + area.height - inset - (compact ? 0.0 : notes), inset, inset}, step, monitor);

                const TextStyle style{.size = 10.0, .color = kInk};
                double          y       = area.y + area.height - 1.0;
                const auto      written = rendering::document::wrapped(noteOn(step), style, area.width - (partial ? inset + 3.0 : 0.0));
                for (auto line = written.rbegin(); line != written.rend(); ++line, y -= 4.6)
                    page.text({area.x, y}, *line, style);
            }

            [[nodiscard]] std::string noteOn(const section::AssemblyStep& step) const
            {
                const std::size_t joints = std::accumulate(step.connections.begin(), step.connections.end(), std::size_t{0}, [&](std::size_t sum, std::size_t c) { return sum + plan_.connections[c].joints; });
                std::string       note;
                if (joints > 0)
                {
                    // Every type of joint in the step: automatic ones can differ from one contact to the next.
                    std::set<std::string_view> types;
                    for (const auto c : step.connections)
                        std::ranges::transform(plan_.connections[c].types, std::inserter(types, types.end()), &section::JointCount::type);
                    std::string key = "push";
                    for (const char* type : {"dovetails", "magnets", "dowels"})
                        if (types.contains(type))
                        {
                            key = type;
                            break;
                        }
                    if (key == "dowels" && types.size() > 1)
                        key = "some_dowels";
                    note = texts_("note." + key, {{"count", std::to_string(joints)}});
                }
                if (step.glue)
                    note += (note.empty() ? "" : " ") + texts_(joints > 0 ? "note.glue_some" : "note.glue");
                return note;
            }

            // Arrows beside what is put on: down, then sideways if it slides.
            static void drawMove(Page& page, const View& view, const section::AssemblyStep& step, std::span<const Drawn> parts, const Vec3& raised)
            {
                const Vec3   origin = view.camera.middle;
                const Point  down   = view(origin - raised) - view(origin);
                const double size   = length(down);
                if (size < 0.5)
                    return;
                const Point d = down * (1.0 / size);
                const Point side{-d.y, d.x};

                // How far what is put on goes on each side, and where it ends towards the rest.
                double      least = std::numeric_limits<double>::infinity();
                double      most  = -std::numeric_limits<double>::infinity();
                double      front = -std::numeric_limits<double>::infinity();
                std::size_t i     = 0;
                for (const auto& piece : step.pieces)
                    for (std::size_t n = 0; n < piece.parts.size() && i < parts.size(); ++n, ++i)
                        if (piece.above)
                            for (const auto& p : parts[i].figure->levels().back().points)
                            {
                                const Point at = view(parts[i].placement({static_cast<double>(p[0]), static_cast<double>(p[1]), static_cast<double>(p[2])}));
                                least          = std::min(least, dot(at, side));
                                most           = std::max(most, dot(at, side));
                                front          = std::max(front, dot(at, d));
                            }
                if (least > most)
                    return;
                const Point  center  = view.where.center();
                const bool   onLeast = side.x > 0.0 ? dot(center, side) - least < most - dot(center, side) : dot(center, side) - least > most - dot(center, side);
                const double beside  = onLeast ? least - 6.0 : most + 6.0;
                const double reach   = std::clamp(size, 9.0, 26.0);
                const Point  tail    = side * beside + d * (front - 0.6 * reach);
                const Point  tip     = tail + d * reach;
                arrow(page, tail, tip, 2.6);
                const Point slide = view(origin + step.slide) - view(origin);
                if (length(slide) < 0.1)
                    return;
                const Point from = tip + d * 3.0;
                arrow(page, from, from + slide * (std::clamp(length(slide), 9.0, 18.0) / length(slide)), 2.6);
                badge(page, tail - d * 3.5, "1", 8.0);
                badge(page, from - slide * (3.5 / length(slide)), "2", 8.0);
            }

            void drawProgress(Page& page, std::size_t done) const
            {
                const Rectangle bar{kMargin, 199.0, kWidth - 2.0 * kMargin - 14.0, 1.6};
                page.rectangle(bar, {.fill = kBox, .line = {}}, 0.8);
                page.rectangle({bar.x, bar.y, bar.width * static_cast<double>(done) / static_cast<double>(steps_.size()), bar.height},
                               {.fill = renderer::Palette::Accent, .line = {}}, 0.8);
            }

            const AssemblyPlan&                             plan_;
            const GuideTexts&                               texts_;
            std::vector<section::AssemblyStep>              steps_;
            std::vector<std::pair<LoosePiece, std::size_t>> counts_;
            std::vector<Figure>                             figures_;      // of the parts
            std::vector<Figure>                             looseFigures_; // as counts_
            std::vector<std::size_t>                        colors_;       // of the parts, in kColors
        };
    } // namespace

    std::vector<std::pair<LoosePiece, std::size_t>> looseCounts(std::span<const section::LooseItem> loose)
    {
        std::vector<std::pair<LoosePiece, std::size_t>> counts;
        for (const auto& item : loose)
        {
            auto known = std::ranges::find(counts, item.piece, [](const auto& c) { return c.first; });
            if (known == counts.end())
            {
                counts.emplace_back(item.piece, 0);
                known = counts.end() - 1;
            }
            known->second += item.piece.kind == LoosePiece::Kind::Magnet ? 2 : 1;
        }
        std::ranges::sort(counts, [](const auto& a, const auto& b) {
            const auto key = [](const LoosePiece& p) { return std::tuple(p.kind, -p.diameter, -p.length, p.square); };
            return key(a.first) < key(b.first);
        });
        return counts;
    }

    std::string sizeOf(const LoosePiece& piece)
    {
        const auto text = [](double millimeters) { // to a tenth
            const long long tenths = std::llround(millimeters * 10.0);
            return std::to_string(tenths / 10) + (tenths % 10 != 0 ? "." + std::to_string(tenths % 10) : std::string());
        };
        return text(piece.diameter) + " \u00d7 " + text(piece.length);
    }

    GuideTexts::GuideTexts()
    {
        for (const char* key : {"title", "fact.parts", "fact.plates", "fact.steps", "plates", "plate", "parts", "step", "dowel", "magnet", "printed", "to_buy", "note.push",
                                "note.dovetails", "note.dowels", "note.some_dowels", "note.magnets", "note.glue", "note.glue_some"})
            texts_[key] = platform::locale::tr(std::string("guide.") + key);
    }

    std::string GuideTexts::operator()(const std::string& key, std::initializer_list<std::pair<std::string, std::string>> args) const
    {
        std::string text = texts_.at(key);
        for (const auto& [name, value] : args)
        {
            const std::string token = "{" + name + "}";
            if (const auto at = text.find(token); at != std::string::npos)
                text.replace(at, token.size(), value);
        }
        return text;
    }

    std::string assemblyGuide(std::span<const std::shared_ptr<const AssemblyPlan>> plans, const GuideTexts& texts, const section::Monitor& monitor)
    {
        section::Monitor quiet = monitor; // only this thread may report
        quiet.progress         = {};

        std::vector<std::unique_ptr<Chapter>>                            chapters;
        std::vector<std::function<void(Page&, const section::Monitor&)>> drawings;
        for (const auto& plan : plans)
        {
            chapters.push_back(std::make_unique<Chapter>(*plan, texts, quiet));
            std::ranges::move(chapters.back()->pages(), std::back_inserter(drawings));
            monitor.report(0.3 * static_cast<double>(chapters.size()) / static_cast<double>(plans.size()));
        }

        std::vector<Page> pages(drawings.size(), Page(kWidth, kHeight));
        for (std::size_t first = 0; first < pages.size(); first += kPagesAtOnce)
        {
            quiet.forEach(std::min(kPagesAtOnce, pages.size() - first), [&](std::size_t i) {
                const std::size_t number = first + i;
                drawings[number](pages[number], quiet);
                if (number > 0) // not on the cover
                    pages[number].text({kWidth - kMargin, 201.5}, std::to_string(number + 1), {.size = 10.0, .bold = true, .color = kSoft, .align = Align::Right});
            });
            monitor.report(0.3 + 0.7 * static_cast<double>(std::min(first + kPagesAtOnce, pages.size())) / static_cast<double>(pages.size()));
        }
        std::string title = texts("title");
        for (std::size_t i = 0; i < plans.size(); ++i)
            title += (i == 0 ? " - " : ", ") + plans[i]->name;
        return rendering::document::toPdf(pages, title);
    }
} // namespace application::service
