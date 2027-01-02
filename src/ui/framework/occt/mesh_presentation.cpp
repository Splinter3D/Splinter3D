#include "mesh_presentation.hpp"

#include "colour.hpp"
#include "platform/threading/dispatcher.hpp"

#include <AIS_DisplayMode.hxx>
#include <Graphic3d_BoundBuffer.hxx>
#include <Graphic3d_Group.hxx>
#include <Graphic3d_MaterialAspect.hxx>
#include <Poly_Triangulation.hxx>
#include <Precision.hxx>
#include <Prs3d_Presentation.hxx>
#include <Prs3d_ShadingAspect.hxx>
#include <Quantity_Color.hxx>
#include <TopoDS_Shape.hxx>
#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <iterator>
#include <limits>
#include <memory>
#include <new>
#include <optional>
#include <span>
#include <utility>
#include <vector>

namespace ui::framework::occt
{
    namespace
    {
        // Nodes or triangles one parallelFor call handles.
        constexpr std::size_t kChunk = std::size_t{1} << 14U;

        // Runs body(begin, end) on consecutive ranges covering [0, count), spread over the Dispatcher's workers.
        template <typename Body>
        void forChunks(std::size_t count, const Body& body)
        {
            const std::size_t chunks = (count + kChunk - 1) / kChunk;
            platform::threading::Dispatcher::getInstance().parallelFor(0, chunks, [&](std::size_t chunk) {
                body(chunk * kChunk, std::min(count, (chunk + 1) * kChunk));
            });
        }

        // Frees floats from std::allocator<float>().allocate(count).
        struct FreeFloats
        {
            std::size_t count = 0;

            void operator()(float* at) const noexcept
            {
                std::allocator<float>().deallocate(at, count);
            }
        };

        // Writes xyz as vertex `vertex`'s position (slot 0) or normal (slot 1) in the interleaved buffer.
        void put(Graphic3d_Buffer& vertices, std::size_t vertex, std::size_t slot, const std::array<float, 3>& xyz) noexcept
        {
            std::memcpy(vertices.ChangeData() + static_cast<std::size_t>(vertices.Stride) * vertex + slot * sizeof(xyz), xyz.data(),
                        sizeof(xyz));
        }

        void addTo(float& target, float value) noexcept
        {
            if (value != 0.0F)
                std::atomic_ref<float>(target).fetch_add(value, std::memory_order_relaxed);
        }

        // Positions, and the mesh's own normals if it has any; the bounds of the positions.
        void fillVertices(const Poly_Triangulation& mesh, Graphic3d_Buffer& vertices, PreparedMesh& prepared)
        {
            const auto                         nodes      = static_cast<std::size_t>(mesh.NbNodes());
            const bool                         hasNormals = mesh.HasNormals();
            constexpr double                   kInf       = std::numeric_limits<double>::infinity();
            const std::size_t                  chunks     = (nodes + kChunk - 1) / kChunk;
            std::vector<std::array<double, 6>> bounds(chunks, {kInf, kInf, kInf, -kInf, -kInf, -kInf});
            forChunks(nodes, [&](std::size_t begin, std::size_t end) {
                auto& box = bounds[begin / kChunk];
                for (std::size_t i = begin; i < end; ++i)
                {
                    const int            node  = static_cast<int>(i) + 1;
                    const gp_Pnt         point = mesh.Node(node);
                    std::array<float, 3> position{};
                    for (std::size_t axis = 0; axis < 3; ++axis)
                    {
                        const double coordinate = point.Coord(static_cast<int>(axis) + 1);
                        position.at(axis)       = static_cast<float>(coordinate);
                        box.at(axis)            = std::min(box.at(axis), coordinate);
                        box.at(3 + axis)        = std::max(box.at(3 + axis), coordinate);
                    }
                    put(vertices, i, 0, position);
                    if (hasNormals)
                    {
                        NCollection_Vec3<float> normal;
                        mesh.Normal(node, normal);
                        put(vertices, i, 1, {normal.x(), normal.y(), normal.z()});
                    }
                }
            });
            prepared.min = {kInf, kInf, kInf};
            prepared.max = {-kInf, -kInf, -kInf};
            for (const auto& box : bounds)
                for (std::size_t axis = 0; axis < 3; ++axis)
                {
                    prepared.min.at(axis) = std::min(prepared.min.at(axis), box.at(axis));
                    prepared.max.at(axis) = std::max(prepared.max.at(axis), box.at(3 + axis));
                }
        }

        constexpr std::size_t kBeforeColour = 6 * sizeof(float); // the position and the normal of a vertex

        // As a vertex has it: linear, for the renderer.
        std::array<std::uint8_t, 4> bytesOf(const Quantity_Color& colour)
        {
            const auto byte = [](double value) { return static_cast<std::uint8_t>(std::lround(std::clamp(value, 0.0, 1.0) * 255.0)); };
            return {byte(colour.Red()), byte(colour.Green()), byte(colour.Blue()), 255};
        }

        // `vertexOf(triangle, node)` tells which vertex draws a node there.
        template <typename VertexOf>
        void fillIndices(const Poly_Triangulation& mesh, Graphic3d_IndexBuffer& indices, const VertexOf& vertexOf)
        {
            forChunks(static_cast<std::size_t>(mesh.NbTriangles()), [&](std::size_t begin, std::size_t end) {
                for (std::size_t t = begin; t < end; ++t)
                {
                    std::array<int, 3> n{};
                    mesh.Triangle(static_cast<int>(t) + 1).Get(n[0], n[1], n[2]);
                    for (int corner = 0; corner < 3; ++corner)
                        indices.SetIndex(static_cast<int>(3 * t) + corner, static_cast<int>(vertexOf(t, static_cast<std::uint32_t>(n.at(static_cast<std::size_t>(corner)) - 1))));
                }
            });
        }

        // Which vertex draws each node in which colour: the node itself for
        // the first colour there, and more vertices, after them, for the others.
        class PaintedNodes
        {
          public:
            PaintedNodes(const Poly_Triangulation& mesh, const application::service::Paint& paint)
                : paint_(&paint)
                , first_(static_cast<std::size_t>(mesh.NbNodes()), kNone)
            {
                const auto triangles = static_cast<std::size_t>(mesh.NbTriangles());
                const auto corners   = [&mesh](std::size_t t) {
                    std::array<int, 3> n{};
                    mesh.Triangle(static_cast<int>(t) + 1).Get(n[0], n[1], n[2]);
                    return n;
                };
                forChunks(triangles, [&](std::size_t begin, std::size_t end) {
                    for (std::size_t t = begin; t < end; ++t)
                        for (const int node : corners(t))
                            lower(first_[static_cast<std::size_t>(node - 1)], paint_->numberAt(t));
                });
                std::vector<std::vector<Key>> found((triangles + kChunk - 1) / kChunk);
                forChunks(triangles, [&](std::size_t begin, std::size_t end) {
                    for (std::size_t t = begin; t < end; ++t)
                        for (const int node : corners(t))
                            if (const std::uint16_t number = paint_->numberAt(t); number != first_[static_cast<std::size_t>(node - 1)])
                                found[begin / kChunk].push_back(keyOf(static_cast<std::uint32_t>(node - 1), number));
                });
                for (const auto& keys : found)
                    others_.insert(others_.end(), keys.begin(), keys.end());
                std::ranges::sort(others_);
                const auto twice = std::ranges::unique(others_);
                others_.erase(twice.begin(), twice.end());
            }

            // How many vertices there are besides the nodes.
            [[nodiscard]] std::size_t added() const noexcept
            {
                return others_.size();
            }

            [[nodiscard]] std::size_t vertexOf(std::size_t triangle, std::uint32_t node) const
            {
                const std::uint16_t number = paint_->numberAt(triangle);
                if (number == first_[node])
                    return node;
                return first_.size() + static_cast<std::size_t>(std::ranges::lower_bound(others_, keyOf(node, number)) - others_.begin());
            }

            // Colours every vertex, and gives those added the position and the normal of their node.
            void fill(Graphic3d_Buffer& vertices) const
            {
                std::vector<std::array<std::uint8_t, 4>> colours{bytesOf(toQuantity(application::service::kUnpainted))};
                std::ranges::transform(paint_->colours(), std::back_inserter(colours), [](const auto& colour) { return bytesOf(toQuantity(colour)); });
                const auto stride = static_cast<std::size_t>(vertices.Stride);
                const auto at     = [&](std::size_t vertex) { return vertices.ChangeData() + stride * vertex; };
                const auto paint  = [&](std::size_t vertex, std::size_t number) { std::memcpy(at(vertex) + kBeforeColour, colours[number].data(), sizeof(colours[number])); };
                forChunks(first_.size(), [&](std::size_t begin, std::size_t end) {
                    for (std::size_t node = begin; node < end; ++node)
                        paint(node, first_[node] == kNone ? 0 : first_[node]);
                });
                forChunks(others_.size(), [&](std::size_t begin, std::size_t end) {
                    for (std::size_t i = begin; i < end; ++i)
                    {
                        std::memcpy(at(first_.size() + i), at(static_cast<std::size_t>(others_[i] >> kNumberBits)), kBeforeColour);
                        paint(first_.size() + i, static_cast<std::size_t>(others_[i] & ((1U << kNumberBits) - 1U)));
                    }
                });
            }

          private:
            using Key = std::uint64_t; // a node, and the number of a colour

            static constexpr std::uint16_t kNone       = 0xffffU;
            static constexpr unsigned      kNumberBits = 16;

            static Key keyOf(std::uint32_t node, std::uint16_t number) noexcept
            {
                return (Key{node} << kNumberBits) | number;
            }

            static void lower(std::uint16_t& value, std::uint16_t to) noexcept
            {
                const std::atomic_ref<std::uint16_t> shared(value);
                std::uint16_t                        now = shared.load(std::memory_order_relaxed);
                while (to < now && !shared.compare_exchange_weak(now, to, std::memory_order_relaxed))
                {
                }
            }

            const application::service::Paint* paint_;
            std::vector<std::uint16_t>         first_; // the colour each node has itself
            std::vector<Key>                   others_;
        };

        // Smooth normals, as Poly_Triangulation::ComputeNormals(): each node's
        // is the sum of its triangles' cross products (larger triangles weigh
        // more), normalised; (0, 0, 1) for a node of degenerate triangles only.
        void computeNormals(const Poly_Triangulation& mesh, Graphic3d_Buffer& vertices)
        {
            const auto nodes = static_cast<std::size_t>(mesh.NbNodes());
            // Not a std::vector: it would zero all of it on this thread (Lucy:
            // 168 MB); the workers zero their own chunks instead.
            const std::unique_ptr<float, FreeFloats> storage(std::allocator<float>().allocate(3 * nodes), FreeFloats{3 * nodes});
            const std::span<float>                   sums(storage.get(), 3 * nodes);
            forChunks(3 * nodes, [&](std::size_t begin, std::size_t end) {
                std::fill(sums.begin() + static_cast<std::ptrdiff_t>(begin), sums.begin() + static_cast<std::ptrdiff_t>(end), 0.0F);
            });
            forChunks(static_cast<std::size_t>(mesh.NbTriangles()), [&](std::size_t begin, std::size_t end) {
                for (std::size_t t = begin; t < end; ++t)
                {
                    std::array<int, 3> n{};
                    mesh.Triangle(static_cast<int>(t) + 1).Get(n[0], n[1], n[2]);
                    const gp_Pnt p0     = mesh.Node(n[0]);
                    const gp_Vec normal = gp_Vec(p0, mesh.Node(n[1])) ^ gp_Vec(p0, mesh.Node(n[2]));
                    for (const int node : n)
                        for (std::size_t axis = 0; axis < 3; ++axis)
                            addTo(sums[3 * static_cast<std::size_t>(node - 1) + axis],
                                  static_cast<float>(normal.Coord(static_cast<int>(axis) + 1)));
                }
            });
            forChunks(nodes, [&](std::size_t begin, std::size_t end) {
                for (std::size_t i = begin; i < end; ++i)
                {
                    const float x      = sums[3 * i];
                    const float y      = sums[3 * i + 1];
                    const float z      = sums[3 * i + 2];
                    const float length = std::sqrt(x * x + y * y + z * z);
                    put(vertices, i, 1, length > 0.0F ? std::array<float, 3>{x / length, y / length, z / length} : std::array<float, 3>{0.0F, 0.0F, 1.0F});
                }
            });
        }

        // The colours of values from 0 to 1, in 256 steps. ColorBrewer's
        // RdYlBu, the other way round: told apart by colour-blind people too.
        std::array<std::array<std::uint8_t, 4>, 256> makeRamp()
        {
            constexpr std::array<std::array<double, 3>, 5> kStops{{{0x2c, 0x7b, 0xb6}, {0xab, 0xd9, 0xe9}, {0xff, 0xff, 0xbf}, {0xfd, 0xae, 0x61}, {0xd7, 0x19, 0x1c}}};
            std::array<std::array<std::uint8_t, 4>, 256>   ramp{};
            for (std::size_t i = 0; i < ramp.size(); ++i)
            {
                const double         at    = static_cast<double>(i) / 255.0 * static_cast<double>(kStops.size() - 1);
                const std::size_t    stop  = std::min(static_cast<std::size_t>(at), kStops.size() - 2);
                const double         share = at - static_cast<double>(stop);
                const auto           mixed = [&](std::size_t c) { return std::lerp(kStops.at(stop).at(c), kStops.at(stop + 1).at(c), share) / 255.0; };
                const Quantity_Color colour(mixed(0), mixed(1), mixed(2), Quantity_TOC_sRGB); // the renderer takes linear values
                ramp.at(i) = bytesOf(colour);
            }
            return ramp;
        }

        void fillColours(std::span<const float> shades, Graphic3d_Buffer& vertices)
        {
            static const auto kRamp = makeRamp();
            forChunks(shades.size(), [&](std::size_t begin, std::size_t end) {
                for (std::size_t i = begin; i < end; ++i)
                {
                    const auto& colour = kRamp.at(static_cast<std::size_t>(std::lround(std::clamp(shades[i], 0.0F, 1.0F) * 255.0F)));
                    std::memcpy(vertices.ChangeData() + static_cast<std::size_t>(vertices.Stride) * i + kBeforeColour, colour.data(), sizeof(colour));
                }
            });
        }
    } // namespace

    std::shared_ptr<const PreparedMesh> prepareMesh(const application::service::Shape& shape, const std::vector<float>* shades, const application::service::Paint* paint)
    {
        const occ::handle<Poly_Triangulation> mesh = shape.mesh();
        if (mesh.IsNull() || !shape.value().Location().IsIdentity() || shape.value().Orientation() != TopAbs_FORWARD ||
            mesh->NbNodes() < 3 || mesh->NbTriangles() <= 0 || mesh->NbTriangles() > std::numeric_limits<int>::max() / 3)
            return nullptr;
        const auto nodes     = static_cast<std::size_t>(mesh->NbNodes());
        const int  triangles = mesh->NbTriangles();

        auto prepared      = std::make_shared<PreparedMesh>();
        prepared->vertices = new Graphic3d_Buffer(Graphic3d_Buffer::DefaultAllocator());
        prepared->indices  = new Graphic3d_IndexBuffer(Graphic3d_Buffer::DefaultAllocator());
        const std::array<Graphic3d_Attribute, 3> layout{{{Graphic3d_TOA_POS, Graphic3d_TOD_VEC3}, {Graphic3d_TOA_NORM, Graphic3d_TOD_VEC3}, {Graphic3d_TOA_COLOR, Graphic3d_TOD_VEC4UB}}};
        const bool                               isShaded     = shades != nullptr && shades->size() == nodes;
        const bool                               isPainted    = !isShaded && paint != nullptr && paint->size() == static_cast<std::size_t>(triangles);
        const auto                               painted      = isPainted ? std::optional(PaintedNodes(*mesh, *paint)) : std::nullopt;
        const std::size_t                        vertices     = nodes + (painted ? painted->added() : 0);
        const bool                               shortIndices = vertices < std::numeric_limits<unsigned short>::max();
        if (!prepared->vertices->Init(static_cast<int>(vertices), layout.data(), isShaded || isPainted ? 3 : 2) ||
            !(shortIndices ? prepared->indices->Init<unsigned short>(3 * triangles)
                           : prepared->indices->Init<unsigned int>(3 * triangles)))
            return nullptr; // out of memory

        fillVertices(*mesh, *prepared->vertices, *prepared);
        if (painted)
            fillIndices(*mesh, *prepared->indices, [&](std::size_t triangle, std::uint32_t node) { return painted->vertexOf(triangle, node); });
        else
            fillIndices(*mesh, *prepared->indices, [](std::size_t /*triangle*/, std::uint32_t node) { return node; });
        if (!mesh->HasNormals())
            computeNormals(*mesh, *prepared->vertices);
        if (isShaded)
            fillColours(*shades, *prepared->vertices);
        if (painted)
            painted->fill(*prepared->vertices);
        return prepared;
    }

    void paintPlastic(AIS_Shape& drawn, const Quantity_Color& colour, double glow)
    {
        Graphic3d_MaterialAspect plastic(Graphic3d_NameOfMaterial_UserDefined);
        plastic.SetAmbientColor(colour);
        plastic.SetDiffuseColor(colour);
        plastic.SetSpecularColor(Quantity_Color(0.07, 0.07, 0.07, Quantity_TOC_RGB)); // a soft shine, as printed layers have
        plastic.SetShininess(0.15F);
        plastic.SetEmissiveColor(Quantity_Color(colour.Red() * glow, colour.Green() * glow, colour.Blue() * glow, Quantity_TOC_RGB));
        drawn.UnsetColor(); // it would take the place of the material's
        drawn.SetMaterial(plastic);
        drawn.SynchronizeAspects();
    }

    MeshPresentation::MeshPresentation(const TopoDS_Shape& shape)
        : AIS_Shape(shape)
    {
        // A mesh face has no surface to mesh again: draw its triangulation as is.
        Attributes()->SetAutoTriangulation(false);
    }

    void MeshPresentation::setPending(std::uint64_t generation)
    {
        prepared_.reset();
        pending_    = true;
        generation_ = generation;
    }

    bool MeshPresentation::setPrepared(std::uint64_t generation, std::shared_ptr<const PreparedMesh> prepared)
    {
        if (!pending_ || generation != generation_)
            return false;
        pending_  = false;
        prepared_ = std::move(prepared);
        if (prepared_)
        {
            // The box AIS_Shape would compute from every node (picking, the
            // gizmo's pivot) on the UI thread.
            myBB.SetVoid();
            myBB.Update(prepared_->min[0], prepared_->min[1], prepared_->min[2], prepared_->max[0], prepared_->max[1],
                        prepared_->max[2]);
            myBB.Enlarge(Precision::Confusion());
            myCompBB = false;
        }
        return true;
    }

    void MeshPresentation::Compute(const occ::handle<PrsMgr_PresentationManager>& manager,
                                   const occ::handle<Prs3d_Presentation>&         presentation,
                                   int                                            mode)
    {
        if (mode != AIS_Shaded)
        {
            AIS_Shape::Compute(manager, presentation, mode);
            return;
        }
        if (pending_)
            return; // drawn once prepared (see setPrepared())
        const auto prepared = std::exchange(prepared_, nullptr);
        if (!prepared)
        {
            AIS_Shape::Compute(manager, presentation, mode);
            return;
        }

        // What StdPrs_ShadedShape does for a face, with the arrays ready.
        const occ::handle<Graphic3d_Group> group = presentation->NewGroup();
        group->SetClosed(false);
        group->SetGroupPrimitivesAspect(myDrawer->ShadingAspect()->Aspect());
        group->SetMinMaxValues(prepared->min[0], prepared->min[1], prepared->min[2], prepared->max[0], prepared->max[1],
                               prepared->max[2]);
        group->AddPrimitiveArray(Graphic3d_TOPA_TRIANGLES, prepared->indices, prepared->vertices, occ::handle<Graphic3d_BoundBuffer>(),
                                 /*theToEvalMinMax=*/false);
        if (const double transparency = Transparency(); transparency > 0.0)
            SetTransparency(transparency);
    }
} // namespace ui::framework::occt
