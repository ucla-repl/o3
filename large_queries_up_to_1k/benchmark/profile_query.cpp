#include "duckdb.hpp"
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>

// Set in predicate_transfer_optimizer.cpp by instrumented variants (RPT+, ESP).
// Vanilla DuckDB has no Build() phase and doesn't provide it, so declare a weak
// reference and treat an unresolved symbol (address 0) as "0 us".
extern long long g_last_build_us __attribute__((weak));
static inline void reset_build_us()     { if (&g_last_build_us) g_last_build_us = 0; }
static inline long long read_build_us() { return &g_last_build_us ? g_last_build_us : 0; }

using namespace duckdb;
namespace fs = std::filesystem;

static std::string read_file(const fs::path &p) {
    std::ifstream f(p);
    if (!f.is_open()) {
        std::cerr << "Cannot open: " << p << "\n";
        std::exit(1);
    }
    std::ostringstream ss;
    ss << f.rdbuf();
    return ss.str();
}

int main(int argc, char *argv[]) {
    if (argc < 4) {
        std::cerr << "Usage: " << argv[0]
                  << " <db_path> <query.sql> <output_profile.json> [--explain]\n";
        return 1;
    }

    fs::path db_path      = argv[1];
    fs::path query_path   = argv[2];
    fs::path out_path     = argv[3];

    bool explain_mode = false;
    for (int i = 4; i < argc; ++i)
        if (std::string(argv[i]) == "--explain") explain_mode = true;

    if (!fs::exists(db_path)) {
        std::cerr << "DB not found: " << db_path << "\n";
        return 1;
    }
    if (!fs::exists(query_path)) {
        std::cerr << "Query file not found: " << query_path << "\n";
        return 1;
    }

    std::string query = read_file(query_path);
    // Note: use EXPLAIN (not EXPLAIN ANALYZE) to time planning only.
    // Full execution of large queries can take hours.
    if (explain_mode) query = "EXPLAIN " + query;

    // Temp file for DuckDB to write the raw profile JSON into.
    // DuckDB requires an absolute path for profiling_output.
    fs::path tmp_profile = fs::absolute(out_path);
    tmp_profile += ".tmp";

    DuckDB db(db_path.string().c_str());
    Connection con(db);

    con.Query("SET threads = 1;");
    con.Query("SET max_expression_depth TO 100000;");

    // Enable JSON profiling with all planning-phase metrics.
    con.Query("SET enable_profiling = 'json';");
    con.Query("PRAGMA profiling_mode = detailed;");
    con.Query("SET profiling_output = '" + tmp_profile.string() + "';");

    reset_build_us();
    auto t0     = std::chrono::high_resolution_clock::now();
    auto result = con.Query(query);
    double ms   = std::chrono::duration<double, std::milli>(
                      std::chrono::high_resolution_clock::now() - t0).count();
    long long build_us = read_build_us();

    if (result->HasError()) {
        std::cerr << "Query error: " << result->GetError() << "\n";
        return 1;
    }

    std::cout << "wall_ms    : " << ms        << " ms\n";
    std::cout << "build_us   : " << build_us  << " us\n";
    std::cout << "profile    : " << out_path  << "\n";

    // Read the raw profile DuckDB wrote, inject build_us at the top level,
    // and write the augmented JSON to the final output path.
    if (!fs::exists(tmp_profile)) {
        std::cerr << "Warning: DuckDB did not write profile to " << tmp_profile << "\n";
        return 0;
    }

    std::string raw = read_file(tmp_profile);
    fs::remove(tmp_profile);

    // Inject "build_us" right after the opening '{'.
    // Simple string injection — avoids pulling in a JSON library.
    auto pos = raw.find('{');
    if (pos != std::string::npos) {
        raw.insert(pos + 1,
            "\n    \"build_us\": " + std::to_string(build_us) + ",");
    }

    std::ofstream out(out_path);
    if (!out.is_open()) {
        std::cerr << "Cannot write: " << out_path << "\n";
        return 1;
    }
    out << raw;
    out.close();

    return 0;
}
