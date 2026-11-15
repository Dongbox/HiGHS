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

#define HIGHS_HAS_PATH_WORK_QUOTA 1
#define HIGHS_HAS_HEURISTIC_LIMITS 1

inline constexpr std::uint32_t kHighsSeparationWorkPerPoll = 1024;

// Each reservation covers at most one poll block. The last partial block of
// every CMIR call is deliberately charged in full. This is a conservative work
// account, not a wall-clock estimate or a proof about the generated cuts.
class HighsSeparationBudget {
 public:
  explicit HighsSeparationBudget(std::uint64_t limit = 0)
      : limit_(limit), remaining_(limit) {}

  bool nextBlock() {
    if (limit_ == 0) return false;
    if (yielded_) return true;
    if (remaining_ < kHighsSeparationWorkPerPoll) {
      yielded_ = true;
      return true;
    }
    remaining_ -= kHighsSeparationWorkPerPoll;
    return false;
  }
  bool exhausted() const { return yielded_; }
  bool enabled() const { return limit_ != 0; }
  std::uint64_t limit() const { return limit_; }
  std::uint64_t reserved() const { return limit_ - remaining_; }

 private:
  const std::uint64_t limit_;
  std::uint64_t remaining_;
  bool yielded_ = false;
};

// Poll by elementary work, rather than only once per potentially very large
// aggregated row. Once stopped, never resume a partly generated cut.
class HighsSeparationPoller {
 public:
  static constexpr std::uint32_t kWorkPerPoll = kHighsSeparationWorkPerPoll;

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
