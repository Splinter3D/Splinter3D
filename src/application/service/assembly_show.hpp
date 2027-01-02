#pragma once

#include "application/service/assembly_motion.hpp"

#include <cstddef>
#include <vector>

namespace application::service
{
    /**
     * @brief Split models that go back together one after the other, and where
     * it is at: played at some speed, or held still at any moment of it.
     */
    class AssemblyShow
    {
      public:
        /** @brief A step, and when it is over. */
        struct Step
        {
            std::size_t model  = 0; // as an index of motions()
            std::size_t number = 0; // in that one's assembly
            double      over   = 0.0;
        };

        explicit AssemblyShow(std::vector<AssemblyMotion> motions);

        [[nodiscard]] const std::vector<AssemblyMotion>& motions() const noexcept;
        [[nodiscard]] const std::vector<Step>&           steps() const noexcept;
        /** @brief Seconds, at the usual speed. */
        [[nodiscard]] double duration() const noexcept;
        [[nodiscard]] double time() const noexcept;
        /** @brief When what it shows was so: time(), or when the last step that is over ended, if it goes step by step. */
        [[nodiscard]] double shown() const noexcept;
        /** @brief That for one of the models: its start before its turn, its end after. */
        [[nodiscard]] double timeOf(std::size_t model) const;
        /** @brief The step under way, as an index; the last one once all are over. */
        [[nodiscard]] std::size_t step() const noexcept;
        [[nodiscard]] bool        isOver() const noexcept;
        [[nodiscard]] bool        isPlaying() const noexcept;
        [[nodiscard]] double      speed() const noexcept;
        [[nodiscard]] bool        isLooping() const noexcept;

        /** @brief Plays from there, or from the start if it is over. */
        void play();
        void pause() noexcept;
        /** @brief Goes to that moment; if it was playing, it goes on from there. */
        void seek(double moment) noexcept;
        /** @brief Goes to where the next step is over, and stays there. */
        void toNext() noexcept;
        /** @brief Goes to where the step before was over, or to the start, and stays there. */
        void toPrevious() noexcept;
        void setSpeed(double times) noexcept;
        /** @brief Whether it starts again by itself, a moment after the end. */
        void setLooping(bool on) noexcept;

        /** @brief Whether nothing is seen moving: each step is only shown once it is over. */
        void setStepped(bool on) noexcept;

        /** @brief Time goes by. False if it is still: paused, or over. */
        bool advance(double seconds) noexcept;

      private:
        std::vector<AssemblyMotion> motions_;
        std::vector<double>         starts_; // of each
        std::vector<Step>           steps_;
        double                      duration_  = 0.0;
        double                      time_      = 0.0;
        double                      speed_     = 1.0;
        double                      waited_    = 0.0; // at the end, seconds
        bool                        isPlaying_ = false;
        bool                        isLooping_ = false;
        bool                        isStepped_ = false;
    };
} // namespace application::service
