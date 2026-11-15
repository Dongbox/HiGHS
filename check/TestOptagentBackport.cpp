#include "Highs.h"
#include "catch.hpp"
#include "lp_data/HighsLpUtils.h"
#include "mip/HighsMipSolver.h"
#include "mip/HighsMipSolverData.h"
#include "parallel/HighsParallel.h"

namespace {
struct ResetScheduler {
  ResetScheduler() { Highs::resetGlobalScheduler(true); }
  ~ResetScheduler() { Highs::resetGlobalScheduler(true); }
};
HighsLp narrowBand(bool reflected) {
  HighsLp lp;
  lp.num_col_ = 5;
  lp.num_row_ = 4;
  lp.col_cost_.assign(5, 0);
  lp.col_lower_ = {-1e-6, -1e-6, 0, -1e-6, -1e-6};
  lp.col_upper_ = {20.000001, 100.000001, 1, 20.000001, 20.000001};
  lp.integrality_.assign(5, HighsVarType::kContinuous);
  lp.integrality_[2] = HighsVarType::kInteger;
  lp.row_lower_ = {-1e-7, -kHighsInf, -1e-7, -kHighsInf};
  lp.row_upper_ = {kHighsInf, 1e-7, kHighsInf, 20};
  lp.a_matrix_.format_ = MatrixFormat::kColwise;
  lp.a_matrix_.start_ = {0, 2, 4, 5, 8, 11};
  lp.a_matrix_.index_ = {0, 3, 1, 2, 3, 0, 1, 2, 0, 1, 2};
  lp.a_matrix_.value_ = {1, 1, 1, 1, 20, -1, -5, -5, -1, -5, -5};
  if (reflected) {
    for (HighsInt col = 0; col < 5; ++col) {
      if (col == 2) continue;
      double lower = lp.col_lower_[col];
      lp.col_lower_[col] = -lp.col_upper_[col];
      lp.col_upper_[col] = -lower;
      for (HighsInt k = lp.a_matrix_.start_[col];
           k < lp.a_matrix_.start_[col + 1]; ++k)
        lp.a_matrix_.value_[k] *= -1;
    }
  }
  lp.setMatrixDimensions();
  return lp;
}
}  // namespace

TEST_CASE("backport-narrow-band-original-model-feasibility",
          "[optagent_backport]") {
  ResetScheduler reset;
  const bool strict = GENERATE(false, true);
  for (bool reflected : {false, true}) {
    for (double tolerance : {1e-10, 1e-7, 1e-6, 1e-5}) {
      DYNAMIC_SECTION("reflected=" << reflected << " tol=" << tolerance) {
        Highs highs;
        highs.setOptionValue("output_flag", false);
        REQUIRE(highs.setOptionValue("mip_strict_numerics", strict) ==
                HighsStatus::kOk);
        highs.setOptionValue("threads", 1);
        highs.setOptionValue("parallel", "off");
        highs.setOptionValue("presolve", "on");
        highs.setOptionValue("time_limit", 5.0);
        highs.setOptionValue("mip_feasibility_tolerance", tolerance);
        HighsLp lp = narrowBand(reflected);
        // Zero is an exact feasible witness, for all rows and bounds.
        for (HighsInt col = 0; col < lp.num_col_; ++col) {
          REQUIRE(lp.col_lower_[col] <= 0);
          REQUIRE(lp.col_upper_[col] >= 0);
        }
        for (HighsInt row = 0; row < lp.num_row_; ++row) {
          REQUIRE(lp.row_lower_[row] <= 0);
          REQUIRE(lp.row_upper_[row] >= 0);
        }
        REQUIRE(highs.passModel(lp) == HighsStatus::kOk);
        REQUIRE(highs.run() == HighsStatus::kOk);
        REQUIRE(highs.getModelStatus() == HighsModelStatus::kOptimal);
        REQUIRE(highs.getInfo().primal_solution_status ==
                kSolutionStatusFeasible);
        const auto& x = highs.getSolution().col_value;
        std::vector<double> activity;
        lp.a_matrix_.productQuad(activity, x);
        for (HighsInt col = 0; col < lp.num_col_; ++col) {
          REQUIRE(std::max(lp.col_lower_[col] - x[col],
                           x[col] - lp.col_upper_[col]) <= tolerance);
        }
        for (HighsInt row = 0; row < lp.num_row_; ++row) {
          REQUIRE(std::max(lp.row_lower_[row] - activity[row],
                           activity[row] - lp.row_upper_[row]) <= tolerance);
        }
        REQUIRE(std::abs(x[2] - std::round(x[2])) <= tolerance);
      }
    }
  }
}

TEST_CASE("backport-mip-residual-agrees-with-final-kkt",
          "[optagent_backport]") {
  ResetScheduler reset;
  HighsOptions options;
  options.output_flag = false;
  options.mip_feasibility_tolerance = 1e-6;
  for (double sign : {-1.0, 1.0}) {
    HighsLp lp = narrowBand(false);
    lp.row_lower_[3] = sign < 0 ? -20 : -kHighsInf;
    lp.row_upper_[3] = sign > 0 ? 20 : kHighsInf;
    lp.a_matrix_.value_[1] = sign;
    lp.col_lower_[0] = -kHighsInf;
    lp.col_upper_[0] = kHighsInf;
    Highs owner;
    HighsCallback callback(&owner);
    HighsSolution empty;
    HighsMipSolver mip(callback, options, lp, empty);
    std::vector<double> x = {20.000001, -1e-6, 0, -1e-6, 7.8e-7};
    double bounds, rows, integers;
    HighsCDouble objective;
    REQUIRE_FALSE(mip.solutionFeasible(&lp, x, nullptr, bounds, rows, integers,
                                       objective));
    REQUIRE(rows > options.mip_feasibility_tolerance);
    // A within-tolerance residual must still be reported accurately.
    x[0] = 20.0000005;
    mip.solutionFeasible(&lp, x, nullptr, bounds, rows, integers, objective);
    REQUIRE(rows > 0);
    REQUIRE(rows < options.mip_feasibility_tolerance);
  }
}

TEST_CASE("backport-mip-column-residual-agrees-with-final-kkt",
          "[optagent_backport]") {
  ResetScheduler reset;
  HighsOptions options;
  options.output_flag = false;
  options.mip_feasibility_tolerance = 1e-6;
  for (double sign : {-1.0, 1.0}) {
    HighsLp lp = narrowBand(false);
    lp.row_lower_.assign(lp.num_row_, -kHighsInf);
    lp.row_upper_.assign(lp.num_row_, kHighsInf);
    lp.col_lower_[0] = sign < 0 ? -20 : -kHighsInf;
    lp.col_upper_[0] = sign > 0 ? 20 : kHighsInf;
    Highs owner;
    HighsCallback callback(&owner);
    HighsMipSolver mip(callback, options, lp, HighsSolution{});
    std::vector<double> x(5, 0);
    x[0] = sign * 20.000001;
    double bounds, rows, integers;
    HighsCDouble objective;
    REQUIRE_FALSE(mip.solutionFeasible(&lp, x, nullptr, bounds, rows, integers,
                                       objective));
    REQUIRE(bounds > options.mip_feasibility_tolerance);
    x[0] = sign * 20.0000005;
    REQUIRE(mip.solutionFeasible(&lp, x, nullptr, bounds, rows, integers,
                                 objective));
    REQUIRE(bounds > 0);
    REQUIRE(bounds < options.mip_feasibility_tolerance);
  }
}

TEST_CASE("mip-repair-refreshes-and-refines-actual-primal-values",
          "[optagent_backport]") {
  HighsLp lp;
  lp.num_col_ = 2;
  lp.num_row_ = 1;
  lp.col_cost_ = {1, 0};
  lp.col_lower_ = {0, 0};
  lp.col_upper_ = {50000, 1};
  lp.row_lower_ = {0};
  lp.row_upper_ = {0};
  lp.integrality_ = {HighsVarType::kContinuous, HighsVarType::kInteger};
  lp.a_matrix_.start_ = {0, 1, 2};
  lp.a_matrix_.index_ = {0, 0};
  lp.a_matrix_.value_ = {165638, -1096705300.8404374};
  lp.setMatrixDimensions();
  HighsSolution solution;
  solution.value_valid = true;
  solution.col_value = {6621.097217066368, 1};
  solution.row_value = {0};
  const auto original = solution.col_value;
  calculateRowValuesQuad(lp, solution);
  REQUIRE(std::abs(solution.row_value[0]) > 1e-6);
  // The repaired simplex response can contain a zero row activity even though
  // the returned column values fail the original large cancellation row.
  solution.row_value = {0};
  REQUIRE(refineMipPrimalSolution(lp, 1e-6, solution));
  REQUIRE(solution.col_value[1] == original[1]);
  REQUIRE(std::abs(solution.col_value[0] - original[0]) < 1e-10);
  std::vector<double> activity;
  calculateRowValuesQuad(lp, solution.col_value, activity);
  REQUIRE(std::abs(activity[0]) <= 1e-6);
  lp.a_matrix_.productQuad(activity, solution.col_value);
  REQUIRE(std::abs(activity[0]) <= 1e-6);
  REQUIRE(solution.row_value == activity);

  SECTION("fixed-continuous-column-cannot-be-moved") {
    lp.col_lower_[0] = lp.col_upper_[0] = original[0];
    solution.col_value = original;
    solution.row_value = {0};
    REQUIRE_FALSE(refineMipPrimalSolution(lp, 1e-6, solution));
    REQUIRE(solution.col_value == original);
    REQUIRE(std::abs(solution.row_value[0]) > 1e-6);
  }
  SECTION("integer-column-cannot-be-rounded-or-moved") {
    lp.integrality_[0] = HighsVarType::kInteger;
    solution.col_value = original;
    solution.row_value = {0};
    REQUIRE_FALSE(refineMipPrimalSolution(lp, 1e-6, solution));
    REQUIRE(solution.col_value == original);
  }
  SECTION("large-infeasibility-is-not-a-numerical-correction") {
    lp.a_matrix_.value_[1] -= 1;
    solution.col_value = original;
    solution.row_value = {0};
    REQUIRE_FALSE(refineMipPrimalSolution(lp, 1e-6, solution));
    REQUIRE(solution.col_value == original);
  }
  SECTION("correction-cannot-break-another-original-row") {
    lp.num_row_ = 2;
    lp.row_lower_ = {0, 0};
    lp.row_upper_ = {0, 0};
    lp.a_matrix_.start_ = {0, 2, 4};
    lp.a_matrix_.index_ = {0, 1, 0, 1};
    lp.a_matrix_.value_ = {165638, 165638, -1096705300.84043,
                           -165638 * original[0]};
    lp.setMatrixDimensions();
    solution.col_value = original;
    solution.row_value = {0, 0};
    REQUIRE_FALSE(refineMipPrimalSolution(lp, 1e-6, solution));
    REQUIRE(solution.col_value == original);
  }
}

TEST_CASE("failed-mip-refinement-preserves-original-violations",
          "[optagent_backport]") {
  Highs::resetGlobalScheduler(true);
  highs::parallel::initialize_scheduler(1);
  {
    HighsLp lp;
    lp.num_col_ = 3;
    lp.num_row_ = 1;
    lp.col_cost_ = {0, 0, 0};
    lp.col_lower_ = {6000000.1, 600000010000.0, 1};
    lp.col_upper_ = lp.col_lower_;
    lp.row_lower_ = {0};
    lp.row_upper_ = {0};
    lp.integrality_ = {HighsVarType::kContinuous, HighsVarType::kContinuous,
                       HighsVarType::kInteger};
    lp.a_matrix_.start_ = {0, 1, 2, 2};
    lp.a_matrix_.index_ = {0, 0};
    lp.a_matrix_.value_ = {100000, -1};
    lp.setMatrixDimensions();
    HighsOptions options;
    options.output_flag = false;
    options.mip_root_presolve_only = true;
    options.time_limit = 10;
    Highs owner;
    HighsCallback callback(&owner);
    HighsMipSolver solver(callback, options, lp, HighsSolution{});
    solver.analysis_.timer_ = &solver.timer_;
    solver.analysis_.sub_solver_call_time_ = &solver.sub_solver_call_time_;
    solver.analysis_.setup(lp, options);
    solver.timer_.start();
    solver.mipdata_.reset(new HighsMipSolverData(solver));
    auto& data = *solver.mipdata_;
    data.feastol = options.mip_feasibility_tolerance;
    data.postSolveStack.initializeIndexMaps(lp.num_row_, lp.num_col_);
    REQUIRE(data.transformNewIntegerFeasibleSolution(lp.col_lower_, true) ==
            kHighsInf);
    // Products rounded before summation give zero here, but a full-precision
    // product exposes an unrepairable residual. Do not store the rejected LP
    // response with zero violation and later treat it as an incumbent.
    REQUIRE(solver.row_violation_ > options.mip_feasibility_tolerance);
  }
  Highs::resetGlobalScheduler(true);
}

TEST_CASE("analytic-center-at-bound-is-not-a-global-fixing",
          "[optagent_backport]") {
  Highs::resetGlobalScheduler(true);
  highs::parallel::initialize_scheduler(1);
  {
    HighsLp lp;
    lp.num_col_ = 2;
    lp.num_row_ = 0;
    lp.col_cost_ = {1, 0};
    lp.col_lower_ = {0, 0};
    lp.col_upper_ = {1, 1};
    lp.integrality_ = {HighsVarType::kContinuous, HighsVarType::kInteger};
    lp.a_matrix_.start_ = {0, 0, 0};
    lp.setMatrixDimensions();
    HighsOptions options;
    options.output_flag = false;
    options.mip_feasibility_tolerance = 1e-10;
    options.mip_strict_numerics = true;
    Highs callback_owner;
    HighsCallback callback(&callback_owner);
    HighsMipSolver solver(callback, options, lp, HighsSolution{});
    solver.analysis_.timer_ = &solver.timer_;
    solver.analysis_.sub_solver_call_time_ = &solver.sub_solver_call_time_;
    solver.analysis_.setup(lp, options);
    solver.timer_.start();
    solver.mipdata_.reset(new HighsMipSolverData(solver));
    auto& data = *solver.mipdata_;
    data.feastol = options.mip_feasibility_tolerance;
    // Even an "Optimal" numerical centring result can sit on a bound.
    // It is only a hint; both endpoints remain feasible in this model.
    for (const double center : {0.0, 1.0}) {
      data.analyticCenterStatus = HighsModelStatus::kOptimal;
      data.analyticCenter = {center, center};
      highs::parallel::TaskGroup tasks;
      tasks.spawn([] {});
      data.finishAnalyticCenterComputation(tasks);
      REQUIRE(data.analyticCenterComputed);
      REQUIRE(data.domain.col_lower_ == lp.col_lower_);
      REQUIRE(data.domain.col_upper_ == lp.col_upper_);
      REQUIRE_FALSE(data.domain.infeasible());
    }
    REQUIRE(data.lp.getLpSolver().getOptions().dual_feasibility_tolerance ==
            1e-10);
  }
  Highs::resetGlobalScheduler(true);
}

TEST_CASE("cg-rounding-preserves-large-complemented-integer-domain",
          "[optagent_backport]") {
  Highs::resetGlobalScheduler(true);
  const bool reflected = GENERATE(false, true);
  const double tolerance = GENERATE(1e-10, 1e-6);
  // (b,c,z)=(1,0,1) is feasible and has objective 30001. Complementing z
  // around its large upper bound amplifies the binary64 error in 0.001.
  // Rounding ceil(0.001*1000 - tiny) to 1 used to strengthen the RHS by
  // one whole unit and discard every solution with objective 30001.
  HighsLp lp;
  lp.num_col_ = 3;
  lp.num_row_ = 1;
  lp.col_cost_ = {-30000, -30000, -1};
  lp.col_lower_ = {0, 0, 0};
  lp.col_upper_ = {1, 1, 50000000};
  lp.integrality_.assign(3, HighsVarType::kInteger);
  lp.row_lower_ = {-kHighsInf};
  lp.row_upper_ = {26.201};
  lp.a_matrix_.format_ = MatrixFormat::kRowwise;
  lp.a_matrix_.start_ = {0, 3};
  lp.a_matrix_.index_ = {0, 1, 2};
  lp.a_matrix_.value_ = {26.199999999999996, 26.199999999999996, 0.001};
  if (reflected) {
    lp.row_lower_[0] = -lp.row_upper_[0];
    lp.row_upper_[0] = kHighsInf;
    for (double& value : lp.a_matrix_.value_) value = -value;
  }
  Highs highs;
  REQUIRE(highs.setOptionValue("output_flag", false) == HighsStatus::kOk);
  REQUIRE(highs.setOptionValue("threads", 1) == HighsStatus::kOk);
  REQUIRE(highs.setOptionValue("mip_strict_numerics", true) ==
          HighsStatus::kOk);
  REQUIRE(highs.setOptionValue("mip_feasibility_tolerance", tolerance) ==
          HighsStatus::kOk);
  REQUIRE(highs.passModel(lp) == HighsStatus::kOk);
  REQUIRE(highs.run() == HighsStatus::kOk);
  REQUIRE(highs.getModelStatus() == HighsModelStatus::kOptimal);
  REQUIRE(highs.getObjectiveValue() == Approx(-30001).margin(1e-6));
  REQUIRE(highs.getSolution().col_value[2] == Approx(1).margin(1e-6));
  Highs::resetGlobalScheduler(true);
}
