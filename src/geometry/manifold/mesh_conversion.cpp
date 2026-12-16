#include <Poly_Triangle.hxx>
#include <Poly_Triangulation.hxx>
#include <geometry/manifold/mesh_conversion.hpp>
#include <gp_Pnt.hxx>
#include <stdexcept>

namespace geometry::manifold
{
    ::manifold::Manifold toManifold(const occt::Shape& shape)
    {
        const occ::handle<Poly_Triangulation> triangulation = shape.mesh();
        if (triangulation.IsNull())
            throw std::invalid_argument("toManifold: shape is not a mesh shape");

        ::manifold::MeshGL meshGL;
        meshGL.numProp = 3;
        meshGL.vertProperties.reserve(static_cast<std::size_t>(triangulation->NbNodes()) * 3);
        for (int i = 1; i <= triangulation->NbNodes(); ++i)
        {
            const gp_Pnt node = triangulation->Node(i);
            meshGL.vertProperties.push_back(static_cast<float>(node.X()));
            meshGL.vertProperties.push_back(static_cast<float>(node.Y()));
            meshGL.vertProperties.push_back(static_cast<float>(node.Z()));
        }

        meshGL.triVerts.reserve(static_cast<std::size_t>(triangulation->NbTriangles()) * 3);
        for (int i = 1; i <= triangulation->NbTriangles(); ++i)
        {
            int n1 = 0;
            int n2 = 0;
            int n3 = 0;
            triangulation->Triangle(i).Get(n1, n2, n3);
            // OCCT node indices are 1-based, Manifold's are 0-based.
            meshGL.triVerts.push_back(static_cast<uint32_t>(n1 - 1));
            meshGL.triVerts.push_back(static_cast<uint32_t>(n2 - 1));
            meshGL.triVerts.push_back(static_cast<uint32_t>(n3 - 1));
        }

        return ::manifold::Manifold(meshGL);
    }

    occt::Shape fromManifold(const ::manifold::Manifold& mesh)
    {
        const ::manifold::MeshGL meshGL = mesh.GetMeshGL();
        // A degenerate split candidate (a sliver too thin to keep any
        // geometry) can still report Status() == NoError with zero vertices
        // or triangles - Poly_Triangulation::ResizeNodes/ResizeTriangles
        // reject a non-positive count with its own uncontrolled OCCT
        // exception (NCollection_AliasedArray::Resize), not one of this
        // project's own typed ones callers already know to catch - turn it
        // into one here instead, before that happens.
        if (meshGL.NumVert() == 0 || meshGL.NumTri() == 0)
            throw std::runtime_error("fromManifold: manifold has no geometry (degenerate split result)");

        occ::handle<Poly_Triangulation> triangulation = new Poly_Triangulation();
        triangulation->SetDoublePrecision(false);
        triangulation->ResizeNodes(static_cast<int>(meshGL.NumVert()), false);
        triangulation->ResizeTriangles(static_cast<int>(meshGL.NumTri()), false);

        for (uint32_t i = 0; i < meshGL.NumVert(); ++i)
        {
            const std::size_t base = static_cast<std::size_t>(i) * meshGL.numProp;
            triangulation->SetNode(static_cast<int>(i) + 1,
                                   gp_Pnt(static_cast<double>(meshGL.vertProperties[base]),
                                          static_cast<double>(meshGL.vertProperties[base + 1]),
                                          static_cast<double>(meshGL.vertProperties[base + 2])));
        }

        for (uint32_t i = 0; i < meshGL.NumTri(); ++i)
        {
            const std::size_t base = static_cast<std::size_t>(i) * 3;
            // Manifold's node indices are 0-based, OCCT's are 1-based.
            triangulation->SetTriangle(static_cast<int>(i) + 1,
                                       Poly_Triangle(static_cast<int>(meshGL.triVerts[base]) + 1,
                                                     static_cast<int>(meshGL.triVerts[base + 1]) + 1,
                                                     static_cast<int>(meshGL.triVerts[base + 2]) + 1));
        }

        return occt::Shape::fromMesh(triangulation);
    }
} // namespace geometry::manifold
