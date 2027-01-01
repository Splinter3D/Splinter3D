#pragma once

#include "geometry/section/contact.hpp"
#include "geometry/section/joint.hpp"
#include "geometry/section/loads.hpp"

#include <span>
#include <vector>

/**
 * @file strength.hpp
 * @brief Whether joints hold what they have to.
 */

namespace geometry::section
{

    /** @brief What each joint of a contact bears, at worst, over what it can: 1 breaks it. */
    struct JointStress
    {
        double pull  = 0.0; // share due to pulling, 0 for joints that are only pressed
        double total = 0.0;

        /** @brief How many times the load it would hold; infinite without any. */
        [[nodiscard]] double safety() const noexcept;
    };

    /**
     * @brief How a contact's joints bear a load.
     *
     * As bolts holding a stiff plate: what presses goes through the faces, and
     * what opens the cut turns the part above around the far edge of the
     * contact, each joint pulling more the further it is from there; pulled
     * straight off, joints share the load. Glue
     * between the faces is not counted, nor friction. A joint printed with its
     * part breaks between two layers; a loose dowel, printed lying down, has to
     * be torn across its lines. Those too thick to be all walls are sparse
     * inside (see Material::core), and hold less.
     */
    [[nodiscard]] JointStress stressOf(std::span<const Joint> joints, const Contact& contact, const CutLoad& load, const Material& material);

    /**
     * @brief How many times their loads the joints of a cut would hold, for each of its
     * contacts; infinite for those no load is known of, and those without
     * joints that hardly bear any: other contacts take it over.
     *
     * Two parts that touch in several places are held by the joints of all of
     * them: they get the same answer.
     */
    [[nodiscard]] std::vector<double> safetyOf(std::span<const Contact> contacts, std::span<const std::vector<Joint>> joints, const Material& material);

    /**
     * @brief The joints of every contact of a cut: JointType::designTogether(),
     * then again with more of them, and larger, while the loads known on
     * contacts are more than JointSettings::safety allows.
     */
    [[nodiscard]] std::vector<std::vector<Joint>> designJoints(const JointType& type, std::span<const Contact> contacts, const JointSettings& settings,
                                                               const Monitor& monitor = {});
} // namespace geometry::section
