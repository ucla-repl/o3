#include "duckdb.hpp"
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <numeric>
#include <sstream>
#include <string>
#include <vector>

// Set in predicate_transfer_optimizer.cpp to microseconds spent in Build() for
// the most recent con.Query() call. Instrumented variants (RPT+, ESP) define it;
// vanilla DuckDB has no predicate-transfer optimizer and doesn't provide it, so
// declare a weak reference and treat an unresolved symbol (address 0) as "0 us".
extern long long g_last_build_us __attribute__((weak));
static inline bool      have_build_symbol() { return &g_last_build_us != nullptr; }
static inline void      reset_build_us()     { if (&g_last_build_us) g_last_build_us = 0; }
static inline long long read_build_us()      { return &g_last_build_us ? g_last_build_us : 0; }

using namespace duckdb;
namespace fs = std::filesystem;

// Sentinel error thrown by PreOptimize when PT_ABORT_AFTER_BUILD is set; lets the
// build-timing runs measure Build() and skip the rest of planning/execution.
static const char* BUILD_ABORT_SENTINEL = "predicate_transfer_build_only_abort";

static std::string read_file(const fs::path& p) {
    std::ifstream f(p);
    if (!f.is_open()) {
        std::cerr << "Cannot open: " << p << "\n";
        std::exit(1);
    }
    std::ostringstream ss;
    ss << f.rdbuf();
    return ss.str();
}

static void usage(const char* prog) {
    std::cerr << "Usage: " << prog
              << " <db_path> <query.sql> [--phase both|build|explain|exec]"
                 " [--repeats N] [--disable-optimizers <list>] [--out <results.txt>]\n";
}

int main(int argc, char* argv[]) {
    if (argc < 3) { usage(argv[0]); return 1; }

    fs::path db_path    = argv[1];
    fs::path query_path = argv[2];

    std::string phase = "both";       // both | build | explain | exec
    int repeats = 4;
    std::string disable_optimizers;   // e.g. "join_order"
    fs::path out_path;                // empty => stdout only
    for (int i = 3; i < argc; ++i) {
        std::string a = argv[i];
        if (a == "--phase" && i + 1 < argc) {
            phase = argv[++i];
        } else if (a == "--repeats" && i + 1 < argc) {
            repeats = std::atoi(argv[++i]);
        } else if (a == "--disable-optimizers" && i + 1 < argc) {
            disable_optimizers = argv[++i];
        } else if (a == "--out" && i + 1 < argc) {
            out_path = argv[++i];
        } else {
            std::cerr << "Unknown/!incomplete arg: " << a << "\n";
            usage(argv[0]);
            return 1;
        }
    }
    if (repeats < 1) repeats = 1;
    if (phase != "both" && phase != "build" && phase != "explain" && phase != "exec") {
        std::cerr << "Invalid --phase: " << phase << "\n"; return 1;
    }

    if (!fs::exists(db_path))    { std::cerr << "DB not found: " << db_path << "\n"; return 1; }
    if (!fs::exists(query_path)) { std::cerr << "Query file not found: " << query_path << "\n"; return 1; }

    const std::string raw_query = read_file(query_path);
    // Use query's parent dir (e.g. n010_00) as label so queries sharing a DB
    // are still distinguishable. Fall back to DB stem if no parent dir.
    std::string label = query_path.parent_path().filename().string();
    if (label.empty()) label = db_path.stem().string();

    DuckDB db(db_path.string().c_str());
    Connection con(db);
    const char* threads_env = std::getenv("THREADS");
    con.Query(std::string("SET threads = ") + (threads_env ? threads_env : "1") + ";");
    con.Query("SET max_expression_depth TO 100000;");
    if (!disable_optimizers.empty())
        con.Query("SET disabled_optimizers='" + disable_optimizers + "';");

    std::cout << "query: " << label << "  phase: " << phase << "  repeats: " << repeats << "\n";

    // ---- Build-timing runs: abort right after Build(), record g_last_build_us ----
    // Only meaningful when the predicate-transfer symbol is present (skipped for
    // vanilla). Runs EXPLAIN with PT_ABORT_AFTER_BUILD; the sentinel error is the
    // expected outcome — any other error is a real failure.
    std::vector<long long> build_us;
    bool did_build_phase = (phase == "both" || phase == "build") && have_build_symbol();
    if (did_build_phase) {
        setenv("PT_ABORT_AFTER_BUILD", "1", 1);
        const std::string q = "EXPLAIN " + raw_query;
        for (int i = 0; i < repeats; ++i) {
            reset_build_us();
            auto result = con.Query(q);
            if (result->HasError()) {
                const std::string err = result->GetError();
                if (err.find(BUILD_ABORT_SENTINEL) == std::string::npos) {
                    std::cerr << "Build-phase query error: " << err << "\n";
                    unsetenv("PT_ABORT_AFTER_BUILD");
                    return 1;
                }
            }
            long long b = read_build_us();
            build_us.push_back(b);
            std::cout << "  build run " << (i + 1) << ": " << b << " us\n";
        }
        unsetenv("PT_ABORT_AFTER_BUILD");
    }

    // ---- Timing runs: EXPLAIN wall (plan only) or full execution wall ----
    std::vector<double> times;
    bool do_timing = (phase == "both" || phase == "explain" || phase == "exec");
    if (do_timing) {
        const bool as_explain = (phase == "both" || phase == "explain");
        const std::string q = as_explain ? ("EXPLAIN " + raw_query) : raw_query;
        for (int i = 0; i < repeats; ++i) {
            auto t0     = std::chrono::high_resolution_clock::now();
            auto result = con.Query(q);
            double ms   = std::chrono::duration<double, std::milli>(
                              std::chrono::high_resolution_clock::now() - t0).count();
            if (result->HasError()) {
                std::cerr << "Query error: " << result->GetError() << "\n";
                return 1;
            }
            times.push_back(ms);
            std::cout << "  " << (as_explain ? "explain" : "exec") << " run "
                      << (i + 1) << ": " << ms << " ms\n";
        }
    }

    auto mean_d = [](const std::vector<double>& v) {
        return v.empty() ? 0.0 : std::accumulate(v.begin(), v.end(), 0.0) / v.size();
    };
    auto mean_l = [](const std::vector<long long>& v) {
        return v.empty() ? 0.0 : std::accumulate(v.begin(), v.end(), 0LL) / (double)v.size();
    };

    // The metric label distinguishes Build()-only (build), plan-time (explain), and
    // full execution (exec).
    const std::string metric = (phase == "exec")  ? "exec"
                             : (phase == "build") ? "build"
                                                  : "explain";

    if (out_path.empty()) return 0;
    FILE* fp = fopen(out_path.string().c_str(), "a");
    if (!fp) return 0;

    // One line per query. `label` keeps the size+seed (e.g. n010_00). The timing phase
    // (both/explain/exec) writes avg/runs; a build phase (both/build) appends
    // build_avg/build_runs. A pure `--phase build` line therefore carries only the
    // build_* fields; `metric` says which measurement the line is for.
    fprintf(fp, "%-16s  metric=%-7s", label.c_str(), metric.c_str());
    if (do_timing) {
        fprintf(fp, "  avg=%10.2f ms  runs=[", mean_d(times));
        for (size_t i = 0; i < times.size(); ++i) fprintf(fp, "%s%.2f", i ? ", " : "", times[i]);
        fprintf(fp, "]");
    }
    if (did_build_phase) {
        fprintf(fp, "  build_avg=%10.1f us  build_runs=[", mean_l(build_us));
        for (size_t i = 0; i < build_us.size(); ++i) fprintf(fp, "%s%lld", i ? ", " : "", build_us[i]);
        fprintf(fp, "]");
    }
    fprintf(fp, "\n");
    fclose(fp);
    return 0;
}
