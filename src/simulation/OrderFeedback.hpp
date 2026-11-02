#pragma once
#include "world/Entity.hpp"

namespace strategy {
enum class OrderOutcome {
    accepted,
    queued,
    ineligible,
    invalidTarget,
    unreachable,
    unavailable,
    queueFull
};
// Transient execution feedback; no save or checksum state.
struct OrderFeedback {
    PlayerId player{};
    unsigned accepted{}, failed{}, unavailable{}, queueFull{};
    void record(OrderOutcome outcome) {
        if (outcome == OrderOutcome::accepted || outcome == OrderOutcome::queued)
            ++accepted;
        else if (outcome == OrderOutcome::unreachable || outcome == OrderOutcome::invalidTarget)
            ++failed;
        else if (outcome == OrderOutcome::unavailable)
            ++unavailable;
        else if (outcome == OrderOutcome::queueFull)
            ++queueFull;
    }
};
} // namespace strategy
