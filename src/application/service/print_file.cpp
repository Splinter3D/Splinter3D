#include "print_file.hpp"

#include "geometry/section/layout.hpp"
#include "platform/utils/version.hpp"
#include "rendering/document/zip.hpp"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <functional>
#include <iterator>
#include <optional>
#include <span>
#include <string_view>
#include <utility>

namespace application::service
{
    namespace
    {
        namespace section = geometry::section;
        using rendering::document::ZipWriter;

        constexpr std::size_t kPiece = 16'384; // vertices or triangles written by a thread at once

        // A text as an attribute has it; letters XML does not take are left out.
        std::string escaped(std::string_view text)
        {
            std::string safe;
            for (const char c : text)
                switch (c)
                {
                    case '&':
                        safe += "&amp;";
                        break;
                    case '<':
                        safe += "&lt;";
                        break;
                    case '>':
                        safe += "&gt;";
                        break;
                    case '"':
                        safe += "&quot;";
                        break;
                    default:
                        if (static_cast<unsigned char>(c) >= 0x20U)
                            safe.push_back(c);
                }
            return safe;
        }

        // Adds a number: floats are as precise as the meshes, and short.
        template <typename Number>
        void put(std::string& text, Number value)
        {
            std::array<char, 32> digits{};
            const auto           result = std::to_chars(digits.data(), digits.data() + digits.size(), value);
            text.append(digits.data(), result.ptr);
        }

        // The filaments of a plate.
        class Filaments
        {
          public:
            // The place of a colour's filament: the nearest, once there are as many as can be.
            std::size_t placeOf(const Rgb& colour)
            {
                if (const auto known = std::ranges::find(colours_, colour); known != colours_.end())
                    return static_cast<std::size_t>(known - colours_.begin());
                if (colours_.size() == kMostFilaments)
                    return nearestOf(colours_, colour);
                colours_.push_back(colour);
                return colours_.size() - 1;
            }

            [[nodiscard]] const std::vector<Rgb>& colours() const noexcept
            {
                return colours_;
            }

          private:
            std::vector<Rgb> colours_;
        };

        struct Object
        {
            const SceneService::Model* model = nullptr;
            const PrintItem*           item  = nullptr;
            std::size_t                own   = 0; // the filament of what is not painted another
            std::vector<std::size_t>   filaments; // that of each number in its paint
        };

        Object objectOf(const SceneService::Model& model, const PrintItem& item, Filaments& filaments)
        {
            Object object{.model = &model, .item = &item, .own = 0, .filaments = {}};
            if (!model.paint)
            {
                object.own = filaments.placeOf(kUnpainted);
                return object;
            }
            const auto counts = model.paint->counts();
            object.filaments.assign(counts.size(), 0);
            for (std::size_t number = 0; number < counts.size(); ++number)
                if (counts[number] > 0)
                    object.filaments[number] = filaments.placeOf(number == 0 ? kUnpainted : model.paint->colours()[number - 1]);
            // The inside is printed with it too: as what is not painted, if anything is not.
            object.own = object.filaments[counts[0] > 0 ? 0 : static_cast<std::size_t>(std::ranges::max_element(counts) - counts.begin())];
            return object;
        }

        // The words of a slicer for what the standard has none for.
        struct Words
        {
            std::string_view space;    // of names, as an attribute of the model
            std::string_view about;    // what tells the slicer to read the rest
            std::string_view painting; // the attribute of a triangle
            std::string_view objects;  // the file of the objects' settings
        };

        Words wordsOf(Slicer slicer)
        {
            switch (slicer)
            {
                case Slicer::PrusaSlicer:
                    return {R"( xmlns:slic3rpe="http://schemas.slic3r.org/3mf/2017/06")",
                            "<metadata name=\"slic3rpe:Version3mf\">1</metadata>\n<metadata name=\"slic3rpe:MmPaintingVersion\">1</metadata>\n",
                            "slic3rpe:mmu_segmentation", "Metadata/Slic3r_PE_model.config"};
                case Slicer::BambuStudio:
                    // It only takes settings from files that say they are of its kind.
                    return {R"( xmlns:BambuStudio="http://schemas.bambulab.com/package/2021")",
                            "<metadata name=\"Application\">BambuStudio-01.08.00.00</metadata>\n<metadata name=\"BambuStudio:3mfVersion\">1</metadata>\n",
                            "paint_color", "Metadata/model_settings.config"};
                case Slicer::Any:
                case Slicer::Splinter3D:
                default:
                    return {};
            }
        }

        void writeVertices(ZipWriter& zip, const section::Mesh& mesh, const section::Placement& place, const ZipWriter::ParallelFor& loop)
        {
            zip.write("<vertices>\n");
            const std::size_t count = mesh.vertices.size();
            zip.write(
                (count + kPiece - 1) / kPiece,
                [&](std::size_t piece) {
                    std::string text;
                    for (std::size_t i = piece * kPiece; i < std::min(count, (piece + 1) * kPiece); ++i)
                    {
                        const Vec3 at = place(mesh.vertices[i]);
                        text += "<vertex x=\"";
                        put(text, static_cast<float>(at.x));
                        text += "\" y=\"";
                        put(text, static_cast<float>(at.y));
                        text += "\" z=\"";
                        put(text, static_cast<float>(at.z));
                        text += "\"/>\n";
                    }
                    return text;
                },
                loop);
            zip.write("</vertices>\n");
        }

        void writeTriangles(ZipWriter& zip, const section::Mesh& mesh, const Object& object, std::string_view painting, const ZipWriter::ParallelFor& loop)
        {
            // What a triangle of each colour has besides its corners: nothing for those as the model.
            std::vector<std::string> colours(object.filaments.size());
            std::ranges::transform(object.filaments, colours.begin(), [&](std::size_t filament) {
                if (filament == object.own)
                    return std::string();
                std::string text = R"( pid="1" p1=")" + std::to_string(filament) + "\"";
                if (!painting.empty())
                    text += " " + std::string(painting) + "=\"" + paintingCode(filament + 1) + "\"";
                return text;
            });
            zip.write("<triangles>\n");
            const std::size_t count = mesh.triangles.size();
            zip.write(
                (count + kPiece - 1) / kPiece,
                [&](std::size_t piece) {
                    std::string text;
                    for (std::size_t i = piece * kPiece; i < std::min(count, (piece + 1) * kPiece); ++i)
                    {
                        const auto& corners = mesh.triangles[i].v;
                        text += "<triangle v1=\"";
                        put(text, corners[0]);
                        text += "\" v2=\"";
                        put(text, corners[1]);
                        text += "\" v3=\"";
                        put(text, corners[2]);
                        text += "\"";
                        if (!colours.empty())
                            text += colours[object.model->paint->numberAt(i)];
                        text += "/>\n";
                    }
                    return text;
                },
                loop);
            zip.write("</triangles>\n");
        }

        // Objects are numbered from 2: the materials are 1.
        std::string idOf(std::size_t object)
        {
            return std::to_string(object + 2);
        }

        // Each model stands on its own origin, and is moved to where it goes:
        // slicers turn and copy objects around it.
        void writeModel(ZipWriter& zip, const std::vector<Object>& objects, const Filaments& filaments, const PrintSettings& settings, const Words& words, const section::Monitor& monitor)
        {
            zip.begin("3D/3dmodel.model");
            std::string head = "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<model unit=\"millimeter\" xml:lang=\"en-US\" xmlns=\"http://schemas.microsoft.com/3dmanufacturing/core/2015/02\"";
            head += std::string(words.space) + ">\n" + std::string(words.about);
            if (settings.slicer != Slicer::BambuStudio)
                head += "<metadata name=\"Application\">Splinter3D " + std::string(platform::utils::kVersion) + "</metadata>\n";
            head += "<resources>\n<basematerials id=\"1\">\n";
            for (const auto& colour : filaments.colours())
                head += "<base name=\"" + (settings.machine ? std::string(settings.machine->material.id) + " " : std::string()) + hexOf(colour) + "\" displaycolor=\"" + hexOf(colour) + "\"/>\n";
            zip.write(head + "</basematerials>\n");
            const auto loop = [&monitor](std::size_t first, std::size_t last, const std::function<void(std::size_t)>& piece) {
                monitor.forEach(last - first, [&](std::size_t i) { piece(first + i); });
            };
            section::Monitor quiet = monitor;
            quiet.progress         = nullptr;

            std::string build = "</resources>\n<build>\n";
            for (std::size_t i = 0; i < objects.size(); ++i)
            {
                const Object&       object = objects[i];
                const section::Mesh mesh   = section::fromShape(object.model->shape, quiet);
                section::Placement  place  = placementOf(object.model->transform);
                const Vec3          origin{std::round(object.item->center.x), std::round(object.item->center.y), 0.0};
                place.move = place.move + object.item->move - origin;
                zip.write("<object id=\"" + idOf(i) + R"(" type="model" name=")" + escaped(object.model->name) + R"(" pid="1" pindex=")" + std::to_string(object.own) + "\">\n<mesh>\n");
                writeVertices(zip, mesh, place, loop);
                writeTriangles(zip, mesh, object, words.painting, loop);
                zip.write("</mesh>\n</object>\n");
                build += "<item objectid=\"" + idOf(i) + "\" transform=\"1 0 0 0 1 0 0 0 1 " + std::to_string(std::lround(origin.x)) + " " + std::to_string(std::lround(origin.y)) + " 0\"/>\n";
                monitor.report(static_cast<double>(i + 1) / static_cast<double>(objects.size()));
            }
            zip.write(build + "</build>\n</model>\n");
            zip.end();
        }

        // The name, the filament and the settings of each object.
        std::string objectFile(const std::vector<Object>& objects, const PrintSettings& settings)
        {
            const bool  isPrusa = settings.slicer == Slicer::PrusaSlicer;
            const auto  values  = objectSettings(settings);
            std::string text    = "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<config>\n";
            for (std::size_t i = 0; i < objects.size(); ++i)
            {
                const auto add = [&](std::string_view type, std::string_view key, std::string_view value) {
                    text += "<metadata " + (isPrusa ? "type=\"" + std::string(type) + "\" " : std::string()) + "key=\"" + std::string(key) + "\" value=\"" + escaped(value) + "\"/>\n";
                };
                const SceneService::Model& model = *objects[i].model;
                text += "<object id=\"" + idOf(i) + (isPrusa ? R"(" instances_count="1">)" : "\">") + "\n";
                add("object", "name", model.name);
                add("object", "extruder", std::to_string(objects[i].own + 1));
                for (const auto& [key, value] : values)
                    add("object", key, value);
                if (isPrusa)
                    text += R"(<volume firstid="0" lastid=")" + std::to_string(model.shape.triangleCount() - 1) + "\">\n";
                else
                    text += "<part id=\"" + idOf(i) + "\" subtype=\"normal_part\">\n";
                add("volume", "name", model.name);
                text += isPrusa ? "</volume>\n</object>\n" : "</part>\n</object>\n";
            }
            return text + "</config>\n";
        }

        bool isOver(const Box3& a, const Box3& b)
        {
            return a.min.x < b.max.x && b.min.x < a.max.x && a.min.y < b.max.y && b.min.y < a.max.y;
        }

        // Whether any is over another, seen from above.
        bool isCrowded(const std::vector<Box3>& boxes)
        {
            for (std::size_t i = 0; i < boxes.size(); ++i)
                if (std::ranges::any_of(std::span(boxes).subspan(i + 1), [&](const Box3& other) { return isOver(boxes[i], other); }))
                    return true;
            return false;
        }

        // Whether something that wide and deep is on the bed, in the middle of it.
        bool isOnBed(const Vec3& size, const BuildVolume& volume)
        {
            return volume.shape == BedShape::Round ? std::hypot(size.x, size.y) <= volume.width : size.x <= volume.width && size.y <= volume.depth;
        }

        // A model that stands on the bed, its middle there.
        PrintItem standing(std::size_t model, const Box3& box, const Vec3& there)
        {
            const Vec3 middle = box.center();
            return {model, {there.x - middle.x, there.y - middle.y, -box.min.z}, there};
        }
    } // namespace

    std::string paintingCode(std::size_t filament)
    {
        constexpr std::string_view kDigits = "0123456789ABCDEF";
        if (filament < 3)
            return {kDigits[4 * filament]};
        return {kDigits[filament - 3], 'C'};
    }

    Vec3 middleOf(const BuildVolume& volume) noexcept
    {
        return volume.shape == BedShape::Round ? Vec3{} : Vec3{volume.width / 2.0, volume.depth / 2.0, 0.0};
    }

    std::vector<PrintPlate> platesFor(const std::vector<Box3>& boxes, const BuildVolume& volume, double gap)
    {
        if (boxes.empty())
            return {};
        const Vec3 middle = middleOf(volume);
        Box3       all;
        for (const auto& box : boxes)
            all.add(box);
        if (boxes.size() == 1 || (isOnBed(all.size(), volume) && !isCrowded(boxes)))
        {
            PrintPlate plate;
            for (std::size_t i = 0; i < boxes.size(); ++i)
                plate.push_back(standing(i, boxes[i], middle + boxes[i].center() - all.center()));
            return {plate};
        }

        std::vector<std::size_t>   fitting;
        std::vector<section::Vec2> sizes;
        std::vector<PrintPlate>    large; // those that fit no plate
        for (std::size_t i = 0; i < boxes.size(); ++i)
            if (const Vec3 size = boxes[i].size(); isOnBed(size, volume))
            {
                fitting.push_back(i);
                sizes.push_back({size.x, size.y});
            }
            else
                large.push_back({standing(i, boxes[i], middle)});
        std::vector<PrintPlate> plates;
        const auto              positions = section::arrangeOnPlates(sizes, volume, gap);
        for (std::size_t i = 0; i < fitting.size(); ++i)
        {
            const auto& [plate, center] = positions[i];
            plates.resize(std::max(plates.size(), plate + 1));
            plates[plate].push_back(standing(fitting[i], boxes[fitting[i]], middle + Vec3{center.x, center.y, 0.0}));
        }
        plates.insert(plates.end(), std::make_move_iterator(large.begin()), std::make_move_iterator(large.end()));
        return plates;
    }

    void writePrintFile(std::ostream& out, const std::vector<SceneService::Model>& models, const PrintPlate& plate, const PrintSettings& settings, const section::Monitor& monitor)
    {
        Filaments           filaments;
        std::vector<Object> objects(plate.size());
        for (std::size_t i = 0; i < plate.size(); ++i) // in order: filaments are numbered as they come
            objects[i] = objectOf(models[plate[i].model], plate[i], filaments);
        const Words words = wordsOf(settings.slicer);

        ZipWriter zip(out);
        zip.add("[Content_Types].xml", "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
                                       "<Types xmlns=\"http://schemas.openxmlformats.org/package/2006/content-types\">\n"
                                       "<Default Extension=\"rels\" ContentType=\"application/vnd.openxmlformats-package.relationships+xml\"/>\n"
                                       "<Default Extension=\"model\" ContentType=\"application/vnd.ms-package.3dmanufacturing-3dmodel+xml\"/>\n"
                                       "<Default Extension=\"config\" ContentType=\"text/plain\"/>\n"
                                       "</Types>\n");
        zip.add("_rels/.rels", "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
                               "<Relationships xmlns=\"http://schemas.openxmlformats.org/package/2006/relationships\">\n"
                               "<Relationship Target=\"/3D/3dmodel.model\" Id=\"rel-1\" Type=\"http://schemas.microsoft.com/3dmanufacturing/2013/01/3dmodel\"/>\n"
                               "</Relationships>\n");
        writeModel(zip, objects, filaments, settings, words, monitor);
        if (!words.objects.empty())
            zip.add(words.objects, objectFile(objects, settings));
        if (const auto project = projectSettings(settings, filaments.colours()))
            zip.add(project->name, project->content);
        zip.finish();
    }
} // namespace application::service
