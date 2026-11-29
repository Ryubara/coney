// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <cstddef>
#include <map>
#include <span>

// The hits each human has landed, step to step, for the held-object wear (docs/research/objects.md#held-break).

namespace coney {

/// Each human's landed-hit count at the last step he was seen, by his handle (ids not pointers,
/// docs/guides/network-architecture.md#checklist), so the held-object wear can take the hits he landed since.
/// @coney-only the held wear's stand-in reads a landed hit as the held object's contact with a human
class LandedHits {
  public:
    /// The hits the human `handle` landed since the last step he was seen, his count then being `landed`; 0 the first
    /// time he is seen. His count is now `landed`.
    [[nodiscard]] int since(double handle, int landed);
    /// Forgets every human not in `present`, so a human who has gone takes no count with him and one seen later starts
    /// afresh.
    void keepOnly(std::span<const double> present);
    /// The humans counted.
    [[nodiscard]] std::size_t size() const { return m_landed.size(); }

  private:
    std::map<double, int> m_landed; // each human's count at the last step he was seen, by handle
};

} // namespace coney
