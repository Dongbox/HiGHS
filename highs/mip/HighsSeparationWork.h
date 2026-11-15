#ifndef MIP_HIGHSSEPARATIONWORK_H_
#define MIP_HIGHSSEPARATIONWORK_H_

#include <HConfig.h>

#include <cstdint>

#include "mip/HighsMipSolver.h"
#include "mip/HighsMipSolverData.h"

// Respect the worker's existing synchronization boundary. Parallel helpers may
// observe a deadline/terminator, but must not mutate the master's status or call
// its user callback while the shared MIP state is locked.
inline bool highsSeparationStopRequested(const HighsMipSolver& mip) {
#if HIGHS_VERSION_MAJOR > 1 || HIGHS_VERSION_MINOR >= 15
  const auto& data = *mip.mipdata_;
  if (data.parallelLockActive()) {
    return (data.terminatorActive() &&
            mip.terminator_.terminationStatus() != HighsModelStatus::kNotset) ||
           (mip.submip && mip.taskYieldRequested()) ||
           (mip.options_mip_->time_limit < kHighsInf &&
            mip.timer_.read() >= mip.options_mip_->time_limit);
  }
#endif
  return mip.mipdata_->checkLimits();
}

#define HIGHS_HAS_HEURISTIC_LIMITS 1

// Poll by elementary work, rather than only once per potentially very large
// aggregated row. Once stopped, never resume a partly generated cut.
class HighsSeparationPoller {
 public:
  static constexpr std::uint32_t kWorkPerPoll = 1024;

  template <class StopPredicate>
  bool stop(StopPredicate&& predicate) {
    if (stopped_) return true;
    if (remaining_ != 0) {
      --remaining_;
      return false;
    }
    remaining_ = kWorkPerPoll - 1;
    stopped_ = predicate();
    return stopped_;
  }

 private:
  std::uint32_t remaining_ = 0;
  bool stopped_ = false;
};

#endif
