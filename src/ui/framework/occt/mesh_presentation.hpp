#pragma once

#include "application/service/paint.hpp"
#include "application/service/scene_geometry.hpp"

#include <AIS_Shape.hxx>
#include <Graphic3d_Buffer.hxx>
#include <Graphic3d_IndexBuffer.hxx>
#include <Quantity_Color.hxx>
#include <array>
#include <cstdint>
#include <memory>
#include <vector>

namespace ui::framework::occt
{
    /**
     * @brief What the GPU needs to draw a mesh shaded: one vertex (position
     * and smooth normal, as floats) per node, three indices per triangle,
     * and their bounds. Built off the UI thread by prepareMesh().
     */
    struct PreparedMesh
    {
        occ::handle<Graphic3d_Buffer>      vertices;
        occ::handle<Graphic3d_IndexBuffer> indices;
        std::array<double, 3>              min{};
        std::array<double, 3>              max{};
    };

    /**
     * @brief Builds the shaded presentation data of a mesh shape (see
     * Shape::fromMesh()), the work spread over the calling Dispatcher run's
     * workers (one thread outside a run).
     *
     * Each node's normal is the sum of its triangles' (area-weighted)
     * normals, normalised, as OCCT computes them: the model looks the same
     * as through AIS_Shape. Triangles are kept as they are (OCCT drops the
     * degenerate ones: they draw nothing either way).
     *
     * @param shades A value from 0 to 1 for each node, drawn from blue (0)
     * through yellow to red (1), on a white model; ignored if there are not as
     * many as nodes.
     *
     * @param paint The colour of each triangle, drawn in them, or in that of
     * what is not painted for those without; ignored with shades, or if there
     * are not as many as triangles. Nodes between colours are drawn several
     * times, so they stay sharp. The normals stay smooth across them.
     *
     * @return null if shape is not a mesh shape (with no location of its
     * own, not reversed), has no triangle, or memory ran out.
     */
    [[nodiscard]] std::shared_ptr<const PreparedMesh> prepareMesh(const application::service::Shape& shape, const std::vector<float>* shades = nullptr,
                                                                  const application::service::Paint* paint = nullptr);

    /** @brief Makes a presentation look like printed plastic of that colour; `glow` (0 to 1) brightens it, for what is selected. */
    void paintPlastic(AIS_Shape& drawn, const Quantity_Color& colour, double glow = 0.0);

    /**
     * @brief An AIS_Shape whose shaded mode is drawn from a PreparedMesh, so
     * the UI thread only hands the buffers to the viewer.
     *
     * While pending (data being prepared), the shaded mode draws nothing; once
     * setPrepared() is called, Redisplay() it. The prepared data is used by
     * the next shaded Compute() only, then freed (the GPU keeps its own copy):
     * a later recompute falls back to AIS_Shape's own (slow on large meshes).
     * Every other mode, and a shape that is not a mesh, is AIS_Shape's.
     */
    class MeshPresentation : public AIS_Shape
    {
        DEFINE_STANDARD_RTTI_INLINE(MeshPresentation, AIS_Shape)

      public:
        explicit MeshPresentation(const TopoDS_Shape& shape);

        /**
         * @brief Marks the data as being prepared, for generation (unique
         * across presentations: setPrepared() must match it). Drops any
         * prepared data not used yet.
         */
        void setPending(std::uint64_t generation);

        /** @brief Whether data is being prepared. */
        [[nodiscard]] bool isPending() const noexcept
        {
            return pending_;
        }

        /**
         * @brief Hands over the data prepared for generation (see
         * setPending()); false, and ignored, if another preparation started.
         * A null prepared ends the wait: the shape is drawn by AIS_Shape.
         */
        bool setPrepared(std::uint64_t generation, std::shared_ptr<const PreparedMesh> prepared);

      protected:
        void Compute(const occ::handle<PrsMgr_PresentationManager>& manager,
                     const occ::handle<Prs3d_Presentation>&         presentation,
                     int                                            mode) override;

      private:
        std::shared_ptr<const PreparedMesh> prepared_;
        std::uint64_t                       generation_ = 0;
        bool                                pending_    = false;
    };
} // namespace ui::framework::occt
